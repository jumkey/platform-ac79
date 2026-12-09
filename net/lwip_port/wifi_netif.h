#ifndef AC79_WIFI_NETIF_H
#define AC79_WIFI_NETIF_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void Init_LwIP(uint8_t lwip_netif);
void Unint_LwIP(uint8_t lwip_netif);
void lwip_netif_set_up(uint8_t lwip_netif);
void lwip_renew(uint8_t lwip_netif, uint8_t dhcp);
void lwip_dhcp_release_and_stop(uint8_t lwip_netif);
void dhcps_init(uint8_t lwip_netif);
void dhcps_uninit(void);
void wifi_netif_set_ap_ip(void);
void wifi_netif_clear_ip(void);

int wifi_netif_is_bound(void);
int wifi_netif_get_ip_info(uint32_t *ip, uint32_t *mask, uint32_t *gw);

#ifdef __cplusplus
}
#endif

#endif /* AC79_WIFI_NETIF_H */
