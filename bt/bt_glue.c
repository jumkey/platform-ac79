#include "bt_glue.h"
#include "osal.h"
#include "irq.h"
#include "wl82_regs.h"
#include "board.h"
#include "mbedtls/aes.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------
 * Open-source platform glue & Virtual HCI (VHCI) bridge for WL82 btctrler.a.
 *
 * Replaces cpu.a, btstack.a, crypto_toolbox_Osize.a, and lib_ccm_aes.a:
 *   - Configures btctrler.a in BT_MODULE_LE + standard HCI mode (LTO strips
 *     unused Classic/TWS/DUT code).
 *   - Bridges AES-128 & CRC to open-source mbedTLS / pure C.
 *   - Exposes a clean VHCI transport so any open-source Host (core/BLE,
 *     Apache NimBLE, or BlueKitchen BTstack) talks standard HCI packets.
 *---------------------------------------------------------------------------*/

/* External symbols from btctrler.a */
extern int btctrler_task_init(const void *transport, const void *config);
extern int btctrler_task_ready(void);
extern int btctrler_task_exit(void);
extern void bt_max_pwr_set(u8 pwr, u8 pg_pwr, u8 iq_pwr, u8 ble_pwr);

/*------------------- btctrler.a LTO Configuration Constants -------------------*/

/* Enable BLE Controller only (BIT(1) = BT_MODULE_LE); Classic/TWS stripped by LTO. */
const int config_btctler_modules = (1 << 1);
int config_btctler_mode = 0x01; /* BT_NORMAL */
int config_btctler_hci_standard = 1;
const int config_bt_function = 0;

/* BLE roles: ADV | SCAN | INIT | SLAVE */
const int config_btctler_le_roles = (1 << 0) | (1 << 1) | (1 << 2) | (1 << 3);
const uint64_t config_btctler_le_features = 0ULL;
const int config_btctler_le_acl_packet_length = 251;
const int config_btctler_le_acl_total_nums = 6;
const int config_btctler_le_rx_nums = 6;
const int config_btctler_le_hw_nums = 1;
const int config_btctler_le_afh_en = 1;
const int config_btctler_le_master_multilink = 0;
const int config_btctler_le_slave_multilink = 0;
const int config_btctler_le_slave_conn_update_winden = 2500;
const int config_btctler_le_tws = 0;
const int config_btctler_single_carrier_en = 0;
const int config_fix_fre_enable = 0;
const int config_force_bt_pwr_tab_using_normal_level = 0;
const int config_vendor_le_bb = 0;

/* Classic / TWS / Test switches (disabled for clean BLE-first open-source base) */
unsigned char config_btctler_bredr_master = 0U;
const int config_btctler_dual_a2dp = 0;
const int config_btctler_role_switch_fail_back_to_slave = 0;
const int config_btctler_role_switch_fail_disconnect = 0;
const int config_bt_security_vulnerability = 0;
const int config_bredr_afh_user = 0;
const int config_multilink_support_esco_enalbe = 0;
const int config_update_mode = 0;
const int CONFIG_A2DP_DATA_CACHE_HI_AAC = 600;
const int CONFIG_A2DP_DATA_CACHE_HI_SBC = 600;
const int CONFIG_A2DP_DATA_CACHE_LOW_AAC = 200;
const int CONFIG_A2DP_DATA_CACHE_LOW_SBC = 200;
const int CONFIG_BREDR_INQUIRY = 0;
const int CONFIG_BTCTLER_FAST_CONNECT_ENABLE = 0;
const int CONFIG_BTCTLER_TWS_ENABLE = 0;
const int CONFIG_ESCO_MUX_RX_BULK_ENABLE = 0;
const int CONFIG_INQUIRY_PAGE_OFFSET_ADJUST = 0;
const int CONFIG_LMP_MASTER_ESCO_ENABLE = 0;
const int CONFIG_LMP_NAME_REQ_ENABLE = 0;
const int CONFIG_LMP_PASSKEY_ENABLE = 0;
const int CONFIG_TEST_DUT_CODE = 0;
const int CONFIG_TEST_DUT_ONLY_BOX_CODE = 0;
const int CONFIG_TEST_FCC_CODE = 0;
const int CONFIG_TWS_AFH_ENABLE = 0;
const int CONFIG_TWS_POWER_BALANCE_ENABLE = 0;
const int CONFIG_TWS_SUPER_TIMEOUT = 4000;
const int CONFIG_WIFI_DETECT_ENABLE = 0;
const int ESCO_FORWARD_ENABLE = 0;
const int a2dp_profile_support = 0;
const int ble_disable_wait_enable = 1;
const int btagc_enalbe = 0;
const int filter_out_sbc_data_en = 0;
const int rx_fre_offset_adjust_enable = 0;
const int sniff_long_interval = 0;
const int sniff_support_reset_anchor_point = 0;
u32 UPDATA_BREDR_BASE_BEG = 0U;

/*------------------- Log Tag Constants (Silent) -------------------*/
const char log_tag_const_c_BL = 0;
const char log_tag_const_c_TWS_LE = 0;
const char log_tag_const_d_BL = 0;
const char log_tag_const_d_H4_USB = 0;
const char log_tag_const_d_HCI_LL = 0;
const char log_tag_const_d_HCI_STD = 0;
const char log_tag_const_d_LE_BB = 0;
const char log_tag_const_d_LL = 0;
const char log_tag_const_d_LL_AFH = 0;
const char log_tag_const_d_LL_BIS = 0;
const char log_tag_const_d_LL_CIS = 0;
const char log_tag_const_d_LL_E = 0;
const char log_tag_const_d_LL_ISO = 0;
const char log_tag_const_d_LMP = 0;
const char log_tag_const_d_TWS = 0;
const char log_tag_const_d_TWS_LMP = 0;
const char log_tag_const_e_BL = 0;
const char log_tag_const_e_H4_USB = 0;
const char log_tag_const_e_HCI_LL5 = 0;
const char log_tag_const_e_HCI_STD = 0;
const char log_tag_const_e_LE5_BB = 0;
const char log_tag_const_e_LE_BB = 0;
const char log_tag_const_e_LL = 0;
const char log_tag_const_e_LL_ADV = 0;
const char log_tag_const_e_LL_AFH = 0;
const char log_tag_const_e_LL_BIS = 0;
const char log_tag_const_e_LL_CIS = 0;
const char log_tag_const_e_LL_E = 0;
const char log_tag_const_e_LL_EXT_ADV = 0;
const char log_tag_const_e_LL_EXT_INIT = 0;
const char log_tag_const_e_LL_EXT_SCAN = 0;
const char log_tag_const_e_LL_INIT = 0;
const char log_tag_const_e_LL_ISO = 0;
const char log_tag_const_e_LL_M = 0;
const char log_tag_const_e_LL_PADV = 0;
const char log_tag_const_e_LL_PHY = 0;
const char log_tag_const_e_LL_RL = 0;
const char log_tag_const_e_LL_S = 0;
const char log_tag_const_e_LL_SCAN = 0;
const char log_tag_const_e_LL_TWS_ADV = 0;
const char log_tag_const_e_LL_TWS_SCAN = 0;
const char log_tag_const_e_LL_WL = 0;
const char log_tag_const_e_LMP = 0;
const char log_tag_const_i_Analog = 0;
const char log_tag_const_i_BL = 0;
const char log_tag_const_i_H4_USB = 0;
const char log_tag_const_i_HCI_LL = 0;
const char log_tag_const_i_HCI_LL5 = 0;
const char log_tag_const_i_HCI_LMP = 0;
const char log_tag_const_i_HCI_STD = 0;
const char log_tag_const_i_LE5_BB = 0;
const char log_tag_const_i_LE_BB = 0;
const char log_tag_const_i_LL = 0;
const char log_tag_const_i_LL_ADV = 0;
const char log_tag_const_i_LL_AFH = 0;
const char log_tag_const_i_LL_BIS = 0;
const char log_tag_const_i_LL_CIS = 0;
const char log_tag_const_i_LL_E = 0;
const char log_tag_const_i_LL_EXT_ADV = 0;
const char log_tag_const_i_LL_EXT_INIT = 0;
const char log_tag_const_i_LL_EXT_SCAN = 0;
const char log_tag_const_i_LL_INIT = 0;
const char log_tag_const_i_LL_ISO = 0;
const char log_tag_const_i_LL_M = 0;
const char log_tag_const_i_LL_PADV = 0;
const char log_tag_const_i_LL_PC = 0;
const char log_tag_const_i_LL_PHY = 0;
const char log_tag_const_i_LL_RL = 0;
const char log_tag_const_i_LL_S = 0;
const char log_tag_const_i_LL_SCAN = 0;
const char log_tag_const_i_LL_TWS_ADV = 0;
const char log_tag_const_i_LL_TWS_SCAN = 0;
const char log_tag_const_i_LL_WL = 0;
const char log_tag_const_i_LMP = 0;
const char log_tag_const_i_RF = 0;
const char log_tag_const_i_TWS = 0;
const char log_tag_const_i_TWS_LE = 0;
const char log_tag_const_i_TWS_LMP = 0;
const char log_tag_const_i_Thread = 0;
const char log_tag_const_v_LMP = 0;
const char log_tag_const_w_LL_AFH = 0;

/*------------------- Open-Source Crypto & CRC Bridges -------------------*/

void aes128_start_enc(const u8 *key, const u8 *plaintext, u8 *ciphertext)
{
    if (key == NULL || plaintext == NULL || ciphertext == NULL) {
        return;
    }
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    if (mbedtls_aes_setkey_enc(&ctx, key, 128U) == 0) {
        (void)mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, plaintext, ciphertext);
    }
    mbedtls_aes_free(&ctx);
}

u16 crc16_sw(const void *ptr, u32 len)
{
    const uint8_t *p = (const uint8_t *)ptr;
    uint16_t crc = 0U;
    while (len--) {
        crc ^= (uint16_t)(*p++) << 8;
        for (int i = 0; i < 8; i++) {
            crc = (crc & 0x8000U) ? (uint16_t)((crc << 1) ^ 0x1021U) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

u16 crc_get_16bit(const void *src, u32 len)
{
    return crc16_sw(src, len);
}

u32 crc_get_32bit(const void *src, u32 len)
{
    const uint8_t *p = (const uint8_t *)src;
    uint32_t crc = 0xFFFFFFFFU;
    for (u32 i = 0U; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

/*------------------- Hardware, Clock & Low-Power Adapters -------------------*/

void hw_udelay(u32 us)
{
    udelay(us);
}

/* JieLi SDK C-linkage cycle busy-wait delay(cnt) used by btctrler RF.c (distinct from C++ Arduino delay(ms)). */
void delay(u32 cnt)
{
    while (cnt--) {
        __asm__ volatile ("nop");
    }
}

u32 get_chip_id(void)
{
    return (u32)JL_CHIP_ID;
}

u32 clk_get_osc_cap(void)
{
    return 0x0b0bU;
}

void bt_sfr_pop(void) {}
void low_power_on(void) {}
u8 low_power_get_default_osc_type(void) { return 0U; }
u8 low_power_get_osc_type(void) { return 0U; }
void low_power_reset_osc_type(u8 type) { (void)type; }
void low_power_trace_drift(u32 drift) { (void)drift; }
int power_is_poweroff_post(void) { return 0; }
void spi_cache_way_switch(u8 way) { (void)way; }
int norflash_ioctl(void *dev, u32 cmd, u32 arg) { (void)dev; (void)cmd; (void)arg; return 0; }
void gpio_set_uart1(int ch) { (void)ch; }
void gpio_close_uart1(void) {}
const char *sdk_version_info_get(void) { return "ac79-oss-bt"; }
void wlc_wreg(u32 addr, u32 val) { (void)addr; (void)val; }
int wfdet_ble_negotiation(void *arg) { (void)arg; return 0; }
void wfdet_ble_process(void *arg) { (void)arg; }
void wifi_det_change_channel_classification(u8 *map) { (void)map; }
void trim(void) {}

void log_print(int level, const char *tag, const char *fmt, ...)
{
    (void)level;
    (void)tag;
    if (fmt == NULL) {
        return;
    }
    char buf[192];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) {
        board_puts(buf);
    }
}

void printf_buf(const u8 *buf, u32 len)
{
    if (buf == NULL) {
        return;
    }
    for (u32 i = 0U; i < len; i++) {
        printf("%02x ", buf[i]);
    }
    printf("\n");
}

/*------------------- Disabled Classic/TWS/OTA/Legacy Crypto Stubs -------------------*/

void __BT_UPDATA_JUMP(void) {}
void bt_event_notify(u32 event, void *arg) { (void)event; (void)arg; }
int btstack_send_msg_to_stack(int msg, void *arg) { (void)msg; (void)arg; return 0; }
void user_send_cmd_prepare(u32 cmd, u16 len, u8 *param) { (void)cmd; (void)len; (void)param; }
void channel_packet_clear(void) {}
void dut_hci_emit_le_meta_event(u8 subevent, const u8 *data, u16 len) { (void)subevent; (void)data; (void)len; }
u8 *get_cur_connect_phone_mac_addr(void) { static u8 zero[6] = {0}; return zero; }
int get_esco_coder_busy_flag(void) { return 0; }
void lmp_ch_update_resume_hdl(void) {}
void bredr_esco_standard_tws_link_open(void) {}
void bredr_esco_standard_tws_link_close(void) {}
int bt_get_tws_device_indicate(u8 *addr) { (void)addr; return 0; }
int cheack_tws_connect_state(void) { return 0; }
void *tws_ble_link = NULL;
void tws_host_timeout_del(int id) { (void)id; }
void tws_host_timeout_del_event(int id) { (void)id; }
int tws_host_timeout_set(void (*cb)(void *), void *arg, u32 ms) { (void)cb; (void)arg; (void)ms; return 0; }
u32 tws_le_get_connect_aa(void) { return 0U; }
u32 tws_le_get_pair_aa(void) { return 0U; }
u32 tws_le_get_search_aa(void) { return 0U; }
void tws_link_ble_slave_start_monitor(void) {}
int aes_cmac(const u8 *key, const u8 *msg, u32 len, u8 *mac) { (void)key; (void)msg; (void)len; (void)mac; return -1; }
int ccm_memory_v2(void *a, void *b, void *c, void *d, void *e, void *f, void *g, void *h) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return -1;
}
void doe(u16 k, void *p, u32 len, u32 addr) { (void)k; (void)p; (void)len; (void)addr; }
void *bi_initialize(void) { return NULL; }
void bi_terminate(void *ctx) { (void)ctx; }
void bi_free(void *ctx, void *bi) { (void)ctx; (void)bi; }
void *bi_read_from_byte(void *ctx, const u8 *buf, int len) { (void)ctx; (void)buf; (void)len; return NULL; }
void bi_wirte_to_byte(void *ctx, void *bi, u8 *buf, int len) { (void)ctx; (void)bi; (void)buf; (void)len; }
void *bi_poly_mul(void *ctx, void *a, void *b) { (void)ctx; (void)a; (void)b; return NULL; }
void *bi_poly_mod2(void *ctx, void *a, void *b) { (void)ctx; (void)a; (void)b; return NULL; }
void f1_function(void) {}
void f2_function(void) {}
void f3_function(void) {}
void g_function(void) {}
const void *uECC_secp192r1(void) { return NULL; }
int uECC_compute_public_key(const u8 *priv, u8 *pub, const void *curve) { (void)priv; (void)pub; (void)curve; return 0; }
int uECC_shared_secret(const u8 *pub, const u8 *priv, u8 *sec, const void *curve) { (void)pub; (void)priv; (void)sec; (void)curve; return 0; }
void hci_add_cmd_handler(void *h) { (void)h; }
void hci_packet_handler(int type, const u8 *pkt, int size) { (void)type; (void)pkt; (void)size; }

/*------------------- Virtual HCI (VHCI) Transport Bridge -------------------*/

typedef struct {
    const char *name;
    void (*init)(const void *transport_config);
    int (*open)(void);
    int (*close)(void);
    void (*register_packet_handler)(void (*handler)(int packet_type, const u8 *packet, int size));
    int (*can_send_packet_now)(uint8_t packet_type);
    int (*send_packet)(int packet_type, const u8 *packet, int size);
    int (*set_baudrate)(uint32_t baudrate);
    void (*reset_link)(void);
    void (*set_sco_config)(uint16_t voice_setting, int num_connections);
} vhci_transport_t;

static void (*s_ctrl_rx_handler)(int packet_type, const u8 *packet, int size) = NULL;
static bt_hci_rx_cb_t s_host_rx_cb = NULL;
static volatile int s_bt_inited = 0;

static void vhci_init(const void *cfg) { (void)cfg; }
static int  vhci_open(void) { return 0; }
static int  vhci_close(void) { return 0; }

static void vhci_register_packet_handler(void (*handler)(int packet_type, const u8 *packet, int size))
{
    /* btctrler.a registers its inbound HCI Command/ACL handler here. */
    s_ctrl_rx_handler = handler;
}

static int vhci_can_send_packet_now(uint8_t packet_type)
{
    (void)packet_type;
    return 1;
}

static int vhci_send_packet(int packet_type, const u8 *packet, int size)
{
    /* btctrler.a emits HCI Events / ACL packets to our open-source Host here. */
    if (s_host_rx_cb != NULL && packet != NULL && size > 0) {
        s_host_rx_cb(packet_type, packet, size);
    }
    return 0;
}

static const vhci_transport_t s_vhci_transport = {
    "ac79-vhci",
    vhci_init,
    vhci_open,
    vhci_close,
    vhci_register_packet_handler,
    vhci_can_send_packet_now,
    vhci_send_packet,
    NULL,
    NULL,
    NULL,
};

int bt_controller_init(void)
{
    if (s_bt_inited) {
        return 0;
    }

    bt_max_pwr_set(5U, 5U, 5U, 5U);

    if (btctrler_task_init(&s_vhci_transport, NULL) != 0) {
        return -1;
    }

    for (int i = 0; i < 100; i++) {
        if (btctrler_task_ready()) {
            s_bt_inited = 1;
            return 0;
        }
        msleep(10U);
    }

    s_bt_inited = 1;
    return 0;
}

void bt_controller_deinit(void)
{
    if (!s_bt_inited) {
        return;
    }
    (void)btctrler_task_exit();
    s_ctrl_rx_handler = NULL;
    s_bt_inited = 0;
}

int bt_controller_is_ready(void)
{
    return s_bt_inited && (s_ctrl_rx_handler != NULL);
}

void bt_hci_set_rx_callback(bt_hci_rx_cb_t cb)
{
    s_host_rx_cb = cb;
}

int bt_hci_send_packet(int packet_type, const uint8_t *packet, int size)
{
    if (!s_bt_inited || s_ctrl_rx_handler == NULL || packet == NULL || size <= 0) {
        return -1;
    }
    s_ctrl_rx_handler(packet_type, packet, size);
    return 0;
}
