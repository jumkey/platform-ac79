#include "wifi_netif.h"
#include "board.h"
#include "FreeRTOS.h"
#include "task.h"

#include "lwip/sockets.h"
#include "lwip/inet.h"

#include <stdint.h>
#include <string.h>

/*
 * Lightweight RFC 2131 DHCPv4 server for SoftAP provisioning (192.168.1.100..115).
 * Written cleanly against standard lwIP BSD sockets.
 */

#define DHCPS_SERVER_PORT       67U
#define DHCPS_CLIENT_PORT       68U
#define DHCPS_POOL_BASE_HOST    ((192UL << 24) | (168UL << 16) | (1UL << 8) | 100UL)
#define DHCPS_SERVER_IP_HOST    ((192UL << 24) | (168UL << 16) | (1UL << 8) | 1UL)
#define DHCPS_NETMASK_HOST      ((255UL << 24) | (255UL << 16) | (255UL << 8) | 0UL)
#define DHCPS_POOL_SIZE         16U
#define DHCPS_LEASE_SEC         3600UL
#define DHCPS_MIN_LEN           240U
#define DHCPS_MAX_LEN           576U

#define DHCP_MSG_DISCOVER       1U
#define DHCP_MSG_OFFER          2U
#define DHCP_MSG_REQUEST        3U
#define DHCP_MSG_ACK            5U

#define DHCP_OPT_SUBNET_MASK    1U
#define DHCP_OPT_ROUTER         3U
#define DHCP_OPT_DNS            6U
#define DHCP_OPT_REQ_IP         50U
#define DHCP_OPT_LEASE_TIME     51U
#define DHCP_OPT_MSG_TYPE       53U
#define DHCP_OPT_SERVER_ID      54U
#define DHCP_OPT_END            255U

typedef struct {
    uint8_t mac[6];
    uint8_t in_use;
    uint32_t ip_be;
    uint32_t last_seen_tick;
} dhcps_lease_t;

static dhcps_lease_t s_leases[DHCPS_POOL_SIZE];
static volatile uint8_t s_dhcps_running = 0U;
static volatile uint8_t s_dhcps_stop = 0U;
static TaskHandle_t s_dhcps_task = NULL;

static uint32_t find_or_alloc_ip(const uint8_t mac[6], uint32_t req_ip_be)
{
    TickType_t now = xTaskGetTickCount();

    for (uint32_t i = 0U; i < DHCPS_POOL_SIZE; i++) {
        if (s_leases[i].in_use && memcmp(s_leases[i].mac, mac, 6U) == 0) {
            s_leases[i].last_seen_tick = (uint32_t)now;
            return s_leases[i].ip_be;
        }
    }

    if (req_ip_be != 0U) {
        uint32_t host_ip = lwip_ntohl(req_ip_be);
        if (host_ip >= DHCPS_POOL_BASE_HOST && host_ip < DHCPS_POOL_BASE_HOST + DHCPS_POOL_SIZE) {
            uint32_t idx = host_ip - DHCPS_POOL_BASE_HOST;
            if (!s_leases[idx].in_use) {
                memcpy(s_leases[idx].mac, mac, 6U);
                s_leases[idx].in_use = 1U;
                s_leases[idx].ip_be = lwip_htonl(DHCPS_POOL_BASE_HOST + idx);
                s_leases[idx].last_seen_tick = (uint32_t)now;
                return s_leases[idx].ip_be;
            }
        }
    }

    uint32_t oldest_idx = 0U;
    for (uint32_t i = 0U; i < DHCPS_POOL_SIZE; i++) {
        if (!s_leases[i].in_use) {
            memcpy(s_leases[i].mac, mac, 6U);
            s_leases[i].in_use = 1U;
            s_leases[i].ip_be = lwip_htonl(DHCPS_POOL_BASE_HOST + i);
            s_leases[i].last_seen_tick = (uint32_t)now;
            return s_leases[i].ip_be;
        }
        if ((int32_t)(s_leases[i].last_seen_tick - s_leases[oldest_idx].last_seen_tick) < 0) {
            oldest_idx = i;
        }
    }

    memcpy(s_leases[oldest_idx].mac, mac, 6U);
    s_leases[oldest_idx].in_use = 1U;
    s_leases[oldest_idx].ip_be = lwip_htonl(DHCPS_POOL_BASE_HOST + oldest_idx);
    s_leases[oldest_idx].last_seen_tick = (uint32_t)now;
    return s_leases[oldest_idx].ip_be;
}

static uint8_t parse_dhcp_options(const uint8_t *opts, size_t opt_len, uint32_t *req_ip_be)
{
    uint8_t msg_type = 0U;
    size_t pos = 0U;
    while (pos < opt_len) {
        uint8_t code = opts[pos++];
        if (code == 0U) {
            continue;
        }
        if (code == DHCP_OPT_END) {
            break;
        }
        if (pos >= opt_len) {
            break;
        }
        uint8_t len = opts[pos++];
        if (pos + len > opt_len) {
            break;
        }
        if (code == DHCP_OPT_MSG_TYPE && len == 1U) {
            msg_type = opts[pos];
        } else if (code == DHCP_OPT_REQ_IP && len == 4U && req_ip_be != NULL) {
            memcpy(req_ip_be, &opts[pos], 4U);
        }
        pos += len;
    }
    return msg_type;
}

static size_t append_opt(uint8_t *buf, size_t pos, uint8_t code, uint8_t len, const void *val)
{
    buf[pos++] = code;
    buf[pos++] = len;
    if (len > 0U && val != NULL) {
        memcpy(buf + pos, val, len);
        pos += len;
    }
    return pos;
}

static void dhcps_handle_packet(int sock, const uint8_t *rx, int rx_len)
{
    if (rx_len < (int)DHCPS_MIN_LEN) {
        return;
    }
    if (rx[0] != 1U || rx[1] != 1U || rx[2] != 6U) {
        return;
    }
    if (rx[236] != 0x63U || rx[237] != 0x82U || rx[238] != 0x53U || rx[239] != 0x63U) {
        return;
    }

    uint32_t req_ip_be = 0U;
    uint8_t msg_type = parse_dhcp_options(rx + 240, (size_t)(rx_len - 240), &req_ip_be);
    if (msg_type != DHCP_MSG_DISCOVER && msg_type != DHCP_MSG_REQUEST) {
        return;
    }

    const uint8_t *mac = rx + 28;
    uint32_t offer_ip_be = find_or_alloc_ip(mac, req_ip_be);
    uint8_t reply_type = (msg_type == DHCP_MSG_DISCOVER) ? DHCP_MSG_OFFER : DHCP_MSG_ACK;

    uint8_t tx[320];
    memset(tx, 0, sizeof(tx));
    tx[0] = 2U; /* BOOTREPLY */
    tx[1] = 1U; /* Ethernet */
    tx[2] = 6U; /* MAC len */
    tx[3] = 0U;
    memcpy(tx + 4, rx + 4, 4U);    /* xid */
    tx[10] = 0x80U;                /* broadcast flag */
    tx[11] = 0x00U;
    memcpy(tx + 16, &offer_ip_be, 4U); /* yiaddr */
    uint32_t srv_ip_be = lwip_htonl(DHCPS_SERVER_IP_HOST);
    memcpy(tx + 20, &srv_ip_be, 4U);   /* siaddr */
    memcpy(tx + 28, mac, 6U);          /* chaddr */
    tx[236] = 0x63U;
    tx[237] = 0x82U;
    tx[238] = 0x53U;
    tx[239] = 0x63U;

    size_t pos = 240U;
    pos = append_opt(tx, pos, DHCP_OPT_MSG_TYPE, 1U, &reply_type);
    pos = append_opt(tx, pos, DHCP_OPT_SERVER_ID, 4U, &srv_ip_be);
    uint32_t lease_be = lwip_htonl(DHCPS_LEASE_SEC);
    pos = append_opt(tx, pos, DHCP_OPT_LEASE_TIME, 4U, &lease_be);
    uint32_t mask_be = lwip_htonl(DHCPS_NETMASK_HOST);
    pos = append_opt(tx, pos, DHCP_OPT_SUBNET_MASK, 4U, &mask_be);
    pos = append_opt(tx, pos, DHCP_OPT_ROUTER, 4U, &srv_ip_be);
    pos = append_opt(tx, pos, DHCP_OPT_DNS, 4U, &srv_ip_be);
    tx[pos++] = DHCP_OPT_END;

    struct sockaddr_in bcast;
    memset(&bcast, 0, sizeof(bcast));
    bcast.sin_family = AF_INET;
    bcast.sin_port = lwip_htons(DHCPS_CLIENT_PORT);
    bcast.sin_addr.s_addr = 0xFFFFFFFFUL;
    (void)lwip_sendto(sock, tx, pos, 0, (struct sockaddr *)&bcast, sizeof(bcast));

    if (reply_type == DHCP_MSG_ACK) {
        uint32_t ip_h = lwip_ntohl(offer_ip_be);
        board_printf("[DHCPS] ACK %u.%u.%u.%u -> %02x:%02x:%02x:%02x:%02x:%02x\n",
                     (unsigned)((ip_h >> 24) & 0xFFU),
                     (unsigned)((ip_h >> 16) & 0xFFU),
                     (unsigned)((ip_h >> 8) & 0xFFU),
                     (unsigned)(ip_h & 0xFFU),
                     mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
}

static void dhcps_task_fn(void *arg)
{
    (void)arg;
    int sock = lwip_socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        board_printf("[DHCPS] socket() failed\n");
        s_dhcps_task = NULL;
        s_dhcps_running = 0U;
        vTaskDelete(NULL);
        return;
    }

    int opt = 1;
    (void)lwip_setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    (void)lwip_setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &opt, sizeof(opt));

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 200000L;
    (void)lwip_setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = lwip_htons(DHCPS_SERVER_PORT);
    bind_addr.sin_addr.s_addr = 0UL;
    if (lwip_bind(sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) != 0) {
        board_printf("[DHCPS] bind(:67) failed\n");
        lwip_close(sock);
        s_dhcps_task = NULL;
        s_dhcps_running = 0U;
        vTaskDelete(NULL);
        return;
    }

    board_printf("[DHCPS] started (192.168.1.100..115)\n");
    uint8_t rx[DHCPS_MAX_LEN];
    while (!s_dhcps_stop) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int n = lwip_recvfrom(sock, rx, sizeof(rx), 0, (struct sockaddr *)&from, &from_len);
        if (n > 0) {
            dhcps_handle_packet(sock, rx, n);
        }
    }

    lwip_close(sock);
    s_dhcps_task = NULL;
    s_dhcps_running = 0U;
    vTaskDelete(NULL);
}

void dhcps_init(uint8_t lwip_netif)
{
    (void)lwip_netif;
    if (s_dhcps_running) {
        return;
    }
    memset(s_leases, 0, sizeof(s_leases));
    s_dhcps_stop = 0U;
    s_dhcps_running = 1U;
    if (xTaskCreate(dhcps_task_fn, "dhcps_srv", 2048U, NULL, 10U, &s_dhcps_task) != pdPASS) {
        s_dhcps_task = NULL;
        s_dhcps_running = 0U;
        board_printf("[DHCPS] xTaskCreate failed\n");
    }
}

void dhcps_uninit(void)
{
    if (!s_dhcps_running) {
        return;
    }
    s_dhcps_stop = 1U;
    for (int i = 0; i < 25; i++) {
        if (!s_dhcps_running) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20U));
    }
}
