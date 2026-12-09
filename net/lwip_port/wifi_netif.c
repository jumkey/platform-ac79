#include "wifi_netif.h"

#include "lwip/opt.h"
#include "lwip/tcpip.h"
#include "lwip/netif.h"
#include "lwip/netifapi.h"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/pbuf.h"
#include "lwip/sys.h"
#include "netif/ethernet.h"

#include <string.h>

/* Wi-Fi driver hooks exported by wl_wifi_sta.a */
extern void netdev_rx_register(void (*fun)(void *, void *, unsigned int), void *priv);
extern void *netdev_alloc_output_buf(unsigned char **buf, unsigned int len);
extern int netdev_send_data(void *priv, void *skb);
extern int wifi_get_mac(unsigned char *mac);

static struct netif s_wifi_netif;
static volatile uint8_t s_tcpip_started = 0U;
static volatile uint8_t s_netif_added = 0U;

static void tcpip_init_done_cb(void *arg)
{
    sys_sem_t *sem = (sys_sem_t *)arg;
    sys_sem_signal(sem);
}

static void ensure_tcpip_started(void)
{
    if (s_tcpip_started) {
        return;
    }
    sys_sem_t init_sem;
    if (sys_sem_new(&init_sem, 0) == ERR_OK) {
        tcpip_init(tcpip_init_done_cb, &init_sem);
        sys_sem_wait(&init_sem);
        sys_sem_free(&init_sem);
    } else {
        tcpip_init(NULL, NULL);
    }
    s_tcpip_started = 1U;
}

static void wifi_netif_rx_cb(void *param, void *data, unsigned int len)
{
    struct netif *netif = (struct netif *)param;
    if (netif == NULL || data == NULL || len == 0U || len > 1600U) {
        return;
    }

    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (p == NULL) {
        return;
    }

    u16_t offset = 0U;
    for (struct pbuf *q = p; q != NULL; q = q->next) {
        memcpy(q->payload, (const uint8_t *)data + offset, q->len);
        offset += q->len;
    }

    if (netif->input(p, netif) != ERR_OK) {
        pbuf_free(p);
    }
}

static err_t wifi_low_level_output(struct netif *netif, struct pbuf *p)
{
    unsigned char *tx_buf = NULL;
    void *skb = netdev_alloc_output_buf(&tx_buf, p->tot_len);
    if (skb == NULL || tx_buf == NULL) {
        return ERR_IF;
    }

    unsigned char *pos = tx_buf;
    for (struct pbuf *q = p; q != NULL; q = q->next) {
        memcpy(pos, q->payload, q->len);
        pos += q->len;
    }

    if (netdev_send_data(netif->state, skb) != 0) {
        return ERR_IF;
    }
    return ERR_OK;
}

static err_t wifi_ethernetif_init(struct netif *netif)
{
    netif->name[0] = 'w';
    netif->name[1] = 'l';
#if LWIP_NETIF_HOSTNAME
    netif->hostname = "ac79-xiaodu";
#endif
    netif->output = etharp_output;
    netif->linkoutput = wifi_low_level_output;
    netif->mtu = 1500U;
    netif->hwaddr_len = ETH_HWADDR_LEN;
    wifi_get_mac(netif->hwaddr);
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;

    netdev_rx_register(wifi_netif_rx_cb, netif);
    return ERR_OK;
}

void Init_LwIP(uint8_t lwip_netif)
{
    (void)lwip_netif;
    ensure_tcpip_started();

    if (!s_netif_added) {
        ip4_addr_t ipaddr, netmask, gw;
        IP4_ADDR(&ipaddr, 0, 0, 0, 0);
        IP4_ADDR(&netmask, 0, 0, 0, 0);
        IP4_ADDR(&gw, 0, 0, 0, 0);

        netifapi_netif_add(&s_wifi_netif, &ipaddr, &netmask, &gw,
                           NULL, wifi_ethernetif_init, tcpip_input);
        netifapi_netif_set_default(&s_wifi_netif);
        s_netif_added = 1U;
    } else {
        wifi_get_mac(s_wifi_netif.hwaddr);
        netdev_rx_register(wifi_netif_rx_cb, &s_wifi_netif);
    }
}

void Unint_LwIP(uint8_t lwip_netif)
{
    (void)lwip_netif;
    dhcps_uninit();
    if (!s_netif_added) {
        return;
    }
    netifapi_dhcp_release_and_stop(&s_wifi_netif);
    wifi_netif_clear_ip();
    netifapi_netif_set_link_down(&s_wifi_netif);
    netifapi_netif_set_down(&s_wifi_netif);
}

void wifi_netif_set_ap_ip(void)
{
    if (!s_netif_added) {
        Init_LwIP(0U);
    }
    netifapi_dhcp_stop(&s_wifi_netif);

    ip4_addr_t ipaddr, netmask, gw;
    IP4_ADDR(&ipaddr, 192, 168, 1, 1);
    IP4_ADDR(&netmask, 255, 255, 255, 0);
    IP4_ADDR(&gw, 192, 168, 1, 1);
    netifapi_netif_set_addr(&s_wifi_netif, &ipaddr, &netmask, &gw);

    wifi_get_mac(s_wifi_netif.hwaddr);
    netifapi_netif_set_up(&s_wifi_netif);
    netifapi_netif_set_link_up(&s_wifi_netif);
}

void wifi_netif_clear_ip(void)
{
    if (!s_netif_added) {
        return;
    }
    netifapi_dhcp_stop(&s_wifi_netif);
    ip4_addr_t zero;
    IP4_ADDR(&zero, 0, 0, 0, 0);
    netifapi_netif_set_addr(&s_wifi_netif, &zero, &zero, &zero);
}

void lwip_netif_set_up(uint8_t lwip_netif)
{
    (void)lwip_netif;
    if (!s_netif_added) {
        Init_LwIP(0U);
    }
    wifi_get_mac(s_wifi_netif.hwaddr);
    netifapi_netif_set_up(&s_wifi_netif);
    netifapi_netif_set_link_up(&s_wifi_netif);
}

void lwip_renew(uint8_t lwip_netif, uint8_t dhcp)
{
    (void)lwip_netif;
    if (!s_netif_added) {
        Init_LwIP(0U);
    }
    if (dhcp == 0U) {
        wifi_netif_set_ap_ip();
        return;
    }
    dhcps_uninit();
    wifi_netif_clear_ip();
    wifi_get_mac(s_wifi_netif.hwaddr);
    netifapi_netif_set_up(&s_wifi_netif);
    netifapi_netif_set_link_up(&s_wifi_netif);
    netifapi_dhcp_start(&s_wifi_netif);
}

void lwip_dhcp_release_and_stop(uint8_t lwip_netif)
{
    (void)lwip_netif;
    dhcps_uninit();
    if (!s_netif_added) {
        return;
    }
    netifapi_dhcp_release_and_stop(&s_wifi_netif);
    wifi_netif_clear_ip();
    netifapi_netif_set_link_down(&s_wifi_netif);
}

int wifi_netif_is_bound(void)
{
    if (!s_netif_added) {
        return 0;
    }
    return ip4_addr_get_u32(netif_ip4_addr(&s_wifi_netif)) != 0U;
}

int wifi_netif_get_ip_info(uint32_t *ip, uint32_t *mask, uint32_t *gw)
{
    if (!s_netif_added) {
        return -1;
    }
    uint32_t addr = ip4_addr_get_u32(netif_ip4_addr(&s_wifi_netif));
    if (addr == 0U) {
        return -1;
    }
    if (ip != NULL) {
        *ip = addr;
    }
    if (mask != NULL) {
        *mask = ip4_addr_get_u32(netif_ip4_netmask(&s_wifi_netif));
    }
    if (gw != NULL) {
        *gw = ip4_addr_get_u32(netif_ip4_gw(&s_wifi_netif));
    }
    return 0;
}
