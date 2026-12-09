#ifndef AC79_BT_GLUE_H
#define AC79_BT_GLUE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Standard Bluetooth HCI packet type indicators (H4). */
#define BT_HCI_TYPE_CMD   0x01
#define BT_HCI_TYPE_ACL   0x02
#define BT_HCI_TYPE_SCO   0x03
#define BT_HCI_TYPE_EVT   0x04

typedef void (*bt_hci_rx_cb_t)(int packet_type, const uint8_t *packet, int size);

/**
 * Initialize WL82 Bluetooth Controller (btctrler.a) in standard HCI mode
 * over an internal open-source Virtual HCI (VHCI) transport.
 * Returns 0 on success.
 */
int bt_controller_init(void);

/** Shut down the Bluetooth controller task and release RF/IRQ resources. */
void bt_controller_deinit(void);

/** Return 1 if the Bluetooth controller task is initialized and ready. */
int bt_controller_is_ready(void);

/** Register callback invoked when the controller emits an HCI Event or ACL packet. */
void bt_hci_set_rx_callback(bt_hci_rx_cb_t cb);

/** Send a standard HCI packet (CMD/ACL) from the open-source Host to btctrler.a. */
int bt_hci_send_packet(int packet_type, const uint8_t *packet, int size);

#ifdef __cplusplus
}
#endif

#endif /* AC79_BT_GLUE_H */
