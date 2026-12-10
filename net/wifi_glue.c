#include "osal.h"
#include "irq.h"
#include "wl82_regs.h"
#include "board.h"
#include "board_xiaodu.h"
#include "norflash_nvs.h"
#include "mbedtls_port.h"
#include "mbedtls/sha256.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/*---------------------------------------------------------------------------
 * Open-source platform glue replacing cpu.a, common_lib.a, and SDK board
 * configuration globals required by wl_rf_common.a, wl_wifi_sta.a, and
 * wpasupplicant.a.
 *---------------------------------------------------------------------------*/

/* Assert & debug hooks */
const int config_asser = 1;

void cpu_assert_debug(void)
{
    __asm__ volatile ("cli" ::: "memory");
    board_puts("[WIFI ASSERT] cpu_assert_debug\n");
    board_panic_loop();
}

/*------------------- Hardware / CPU Driver Replacements -------------------*/

u16 CRC16(const void *ptr, u32 len)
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

u32 OSGetTime(void)
{
    return jiffies;
}

void P33_SYSTEM_RESET(void)
{
    board_puts("[SYS] P33_SYSTEM_RESET\n");
    board_panic_loop();
}

int clk_get(const char *name)
{
    if (name == NULL) {
        return 80000000;
    }
    if (strcmp(name, "sys") == 0) {
        return 320000000;
    }
    if (strcmp(name, "hsb") == 0) {
        return 160000000;
    }
    if (strcmp(name, "timer") == 0 || strcmp(name, "sd") == 0 || strcmp(name, "spi") == 0) {
        return 53333333;
    }
    if (strcmp(name, "osc") == 0) {
        uint32_t pll_con0 = *(volatile uint32_t *)0x119a0UL;
        return ((pll_con0 & 0x0c000000UL) == 0x08000000UL) ? 40000000 : 24000000;
    }
    return 80000000;
}

void delay_us(u32 us)
{
    udelay(us);
}

int gpio_direction_input(u32 gpio)
{
    (void)gpio;
    return 0;
}

void host_set_timing(void *host, u32 timing)
{
    (void)host;
    (void)timing;
}

int sdio_host_send_command(void *host, u32 cmd, u32 arg, void *resp)
{
    (void)host;
    (void)cmd;
    (void)arg;
    (void)resp;
    return 0;
}

int wlc_main(void)
{
    return 0;
}

/* Low-power stubs (keep Wi-Fi awake in Phase 3B) */
int check_low_power_hw_if_locked(void) { return 0; }
int low_power_check_bt_exist(void) { return 0; }
void low_power_exit_request(void) {}
u8 low_power_get(u8 mode, u32 timeout_ms) { (void)mode; (void)timeout_ms; return 0U; }
void *low_power_get_config(void) { return NULL; }
void low_power_hw_unsleep_lock(void) {}
void low_power_hw_unsleep_unlock(void) {}
void low_power_put(u8 handle) { (void)handle; }
void low_power_request(const char *name) { (void)name; }

/* SAR-ADC wrapper matching cpu.a adc_api.h */
u32 adc_add_sample_ch(u32 ch)
{
    return ch;
}

u32 adc_get_value(u32 ch)
{
    return (u32)sar_adc_read((uint8_t)ch);
}

/*------------------- common_lib Replacements -------------------*/

long simple_strtol(const char *cp, char **endp, unsigned int base)
{
    return strtol(cp, endp, (int)base);
}

char *strdup(const char *s)
{
    if (s == NULL) {
        return NULL;
    }
    size_t len = strlen(s) + 1U;
    char *copy = (char *)malloc(len);
    if (copy != NULL) {
        memcpy(copy, s, len);
    }
    return copy;
}

unsigned int if_nametoindex(const char *ifname)
{
    (void)ifname;
    return 1U;
}

char *if_indextoname(unsigned int ifindex, char *ifname)
{
    (void)ifindex;
    if (ifname != NULL) {
        strcpy(ifname, "wl0");
    }
    return ifname;
}

/*------------------- Wi-Fi Tuning Globals & INI -------------------*/

const u8 RTDebugLevel = 2U;
const char WL_TX_DEBUG = 0;
const char WL_RX_DEBUG = 0;
const char WL_TX_ERR_RATIO_DEBUG_SEC = 0;
const char WL_RX_ERR_RATIO_DEBUG_SEC = 0;
const u16 WL_RX_BACK_GROUND_ERR_CNT_PER_SECOND = 10U;
const u8 WL_TX_PEND_DEBUG_SEC = 2U;
const char WL_RX_PEND_DEBUG_SEC = 2;
const char WL_RX_OVERFLOW_DEBUG = 0;
const char WIFI_PA_ENABLE = 0;

const u8 RxReorderEnable = 1U;
const u32 MAX_REORDERING_MPDU_NUM = 64U;
const u16 MAX_CHANNEL_TIME_BSS_INFRA = 120U;
const char WIFI_CHANNEL_QUALITY_INDICATION_BAD = 5;
const char wifi_temperature_drift_trim_on = 0;

const u16 MAX_PACKETS_IN_QUEUE = 64U;
const u16 MAX_PACKETS_IN_MCAST_PS_QUEUE = 8U;
const u16 MAX_PACKETS_IN_PS_QUEUE = 16U;

const u8 RFIinitUseTrimValue = 0U;
const u8 CONFIG_SDIO_SLAVE_MODE = 0U;
const u8 WIFI_TX_FULL_WAIT_MODE = 1U;
const u8 WIFI_COLD_START_FAST_CONNECTION = 0U;
const u8 MAX_LEN_OF_BSS_TABLE = 8U;
const u8 CONFIG_WIFI_USE_TLSF_MEM = 1U;

u8 *wifi_mem_pool(u32 *size)
{
    const u32 pool_sz = 256U * 1024U;
    if (size == NULL) {
        return NULL;
    }
    u8 *buf = (u8 *)malloc(pool_sz);
    if (buf == NULL) {
        *size = 0U;
        return NULL;
    }
    *size = pool_sz;
    return buf;
}
const u8 wifi_recv_poll = 0U;
u8 wifi_lowpower_mode = 0U;
u8 wifi_psmode_transfer_statistics_enable = 0U;
const u8 wifi_ampdu_disable = 0U;

const u32 STF_END_CNT_THR_VAL = 190U;
const u32 STF_DET_CNT_THR_VAL = 12U;
const u32 DS_DET_CNT_THR0_VAL = 4U;
const u32 STF_DET_THR1_VAL = 190U;
const u32 STF_DET_THR2_VAL = 150U;
const u32 STF_DET_THR3_VAL = 140U;
const u32 DSSS_XCDET_THR1_VAL = 80U;
const u32 DSSS_XCDET_THR2_VAL = 100U;
const u32 DS_VLD_CNT_THR_VAL = 80U;
const u32 DS_DET_CNT_THR1_VAL = 4U;

/* Hardware RF frequency/AGC/APC LUT referenced by wl_rf_common.a */
const unsigned long wl_rfd_ram_lut[256][2] = {
    /* 0 */  { 0x06405555UL, 0x8A1B01A0UL },
    /* 1 */  { 0x06410000UL, 0x8A3B01A0UL },
    /* 2 */  { 0x0641AAABUL, 0x8A5B01A0UL },
    /* 3 */  { 0x06425555UL, 0x8A7B01A0UL },
    /* 4 */  { 0x06430000UL, 0x8A9B01A0UL },
    /* 5 */  { 0x0643AAABUL, 0x8ABB01A0UL },
    /* 6 */  { 0x06445555UL, 0x8ADB01A0UL },
    /* 7 */  { 0x06450000UL, 0x8AFB01A0UL },
    /* 8 */  { 0x0645AAABUL, 0x8B1B01A0UL },
    /* 9 */  { 0x06465555UL, 0x8B3B01A0UL },
    /* 10 */ { 0x06470000UL, 0x8B5B01A0UL },
    /* 11 */ { 0x0647AAABUL, 0x8B7B01A0UL },
    /* 12 */ { 0x06485555UL, 0x8B9B01A0UL },
    /* 13 */ { 0x06490000UL, 0x8BBB01A0UL },
    /* 14 */ { 0x0649AAABUL, 0x8BDB01A0UL },
    /* 15 */ { 0x064A5555UL, 0x8BFB01A0UL },
    /* 16 */ { 0x064B0000UL, 0x8C1B01A0UL },
    /* 17 */ { 0x064BAAABUL, 0x8C3B01A0UL },
    /* 18 */ { 0x064C5555UL, 0x8C5B01A0UL },
    /* 19 */ { 0x064D0000UL, 0x8C7B01A0UL },
    /* 20 */ { 0x064DAAABUL, 0x8C9B01A0UL },
    /* 21 */ { 0x064E5555UL, 0x8CBB01A0UL },
    /* 22 */ { 0x064F0000UL, 0x8CDB01A0UL },
    /* 23 */ { 0x064FAAABUL, 0x8CFB01A0UL },
    /* 24 */ { 0x06505555UL, 0x8D1B01A0UL },
    /* 25 */ { 0x06510000UL, 0x8D3B01A0UL },
    /* 26 */ { 0x0651AAABUL, 0x8D5B01A0UL },
    /* 27 */ { 0x06525555UL, 0x8D7B01A0UL },
    /* 28 */ { 0x06530000UL, 0x8D9B01A0UL },
    /* 29 */ { 0x0653AAABUL, 0x8DBB01A0UL },
    /* 30 */ { 0x06545555UL, 0x8DDB01A0UL },
    /* 31 */ { 0x06550000UL, 0x8DFB01A0UL },
    /* 32 */ { 0x0655AAABUL, 0x8E1B01A0UL },
    /* 33 */ { 0x06565555UL, 0x8E3B01A0UL },
    /* 34 */ { 0x06570000UL, 0x8E5B01A0UL },
    /* 35 */ { 0x0657AAABUL, 0x8E7B01A0UL },
    /* 36 */ { 0x06585555UL, 0x8E9B01A0UL },
    /* 37 */ { 0x06590000UL, 0x8EBB01A0UL },
    /* 38 */ { 0x0659AAABUL, 0x8EDB01A0UL },
    /* 39 */ { 0x065A5555UL, 0x8EFB01A0UL },
    /* 40 */ { 0x065B0000UL, 0x8F1B01A0UL },
    /* 41 */ { 0x065BAAABUL, 0x8F3B01A0UL },
    /* 42 */ { 0x065C5555UL, 0x8F5B01A0UL },
    /* 43 */ { 0x065D0000UL, 0x8F7B01A0UL },
    /* 44 */ { 0x065DAAABUL, 0x8F9B01A0UL },
    /* 45 */ { 0x065E5555UL, 0x8FBB01A0UL },
    /* 46 */ { 0x065F0000UL, 0x8FDB01A0UL },
    /* 47 */ { 0x065FAAABUL, 0x8FFB01A0UL },
    /* 48 */ { 0x06605555UL, 0x901B01A0UL },
    /* 49 */ { 0x06610000UL, 0x903B01A0UL },
    /* 50 */ { 0x0661AAABUL, 0x905B01A0UL },
    /* 51 */ { 0x06625555UL, 0x907B01A0UL },
    /* 52 */ { 0x06630000UL, 0x909B01A0UL },
    /* 53 */ { 0x0663AAABUL, 0x90BB01A0UL },
    /* 54 */ { 0x06645555UL, 0x90DB01A0UL },
    /* 55 */ { 0x06650000UL, 0x90FB01A0UL },
    /* 56 */ { 0x0665AAABUL, 0x911B01A0UL },
    /* 57 */ { 0x06665555UL, 0x913B01A0UL },
    /* 58 */ { 0x06670000UL, 0x915B01A0UL },
    /* 59 */ { 0x0667AAABUL, 0x917B01A0UL },
    /* 60 */ { 0x06685555UL, 0x919B01A0UL },
    /* 61 */ { 0x06690000UL, 0x91BB01A0UL },
    /* 62 */ { 0x0669AAABUL, 0x91DB01A0UL },
    /* 63 */ { 0x066A5555UL, 0x91FB01A0UL },
    /* 64 */ { 0x066B0000UL, 0x921B01A0UL },
    /* 65 */ { 0x066BAAABUL, 0x923B01A0UL },
    /* 66 */ { 0x066C5555UL, 0x925B01A0UL },
    /* 67 */ { 0x066D0000UL, 0x927B01A0UL },
    /* 68 */ { 0x066DAAABUL, 0x929B01A0UL },
    /* 69 */ { 0x066E5555UL, 0x92BB01A0UL },
    /* 70 */ { 0x066F0000UL, 0x92DB01A0UL },
    /* 71 */ { 0x066FAAABUL, 0x92FB01A0UL },
    /* 72 */ { 0x06705555UL, 0x931B01A0UL },
    /* 73 */ { 0x06710000UL, 0x933B01A0UL },
    /* 74 */ { 0x0671AAABUL, 0x935B01A0UL },
    /* 75 */ { 0x06725555UL, 0x937B01A0UL },
    /* 76 */ { 0x06730000UL, 0x939B01A0UL },
    /* 77 */ { 0x0673AAABUL, 0x93BB01A0UL },
    /* 78 */ { 0x06745555UL, 0x93DB01A0UL },
    /* 79 */ { 0x06750000UL, 0x93FB01A0UL },
    /* 80 */ { 0x0675AAABUL, 0x941B01A0UL },
    /* 81 */ { 0x06765555UL, 0x943B01A0UL },
    /* 82 */ { 0x06770000UL, 0x945B01A0UL },
    /* 83 */ { 0x0677AAABUL, 0x947B01A0UL },
    /* 84 */ { 0x06785555UL, 0x949B01A0UL },
    /* 85 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 86 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 87 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 88 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 89 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 90 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 91 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 92 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 93 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 94 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 95 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 96 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 97 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 98 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 99 */ { 0x06790000UL, 0x94BB01A0UL },
    /* 100 */ { 0x06415555UL, 0x8A3B01A0UL },
    /* 101 */ { 0x0644AAABUL, 0x8ADB01A0UL },
    /* 102 */ { 0x06480000UL, 0x8B7B01A0UL },
    /* 103 */ { 0x064B5555UL, 0x8C1B01A0UL },
    /* 104 */ { 0x064EAAABUL, 0x8CBB01A0UL },
    /* 105 */ { 0x06520000UL, 0x8D5B01A0UL },
    /* 106 */ { 0x06555555UL, 0x8DFB01A0UL },
    /* 107 */ { 0x0658AAABUL, 0x8E9B01A0UL },
    /* 108 */ { 0x065C0000UL, 0x8F3B01A0UL },
    /* 109 */ { 0x065F5555UL, 0x8FDB01A0UL },
    /* 110 */ { 0x0662AAABUL, 0x907B01A0UL },
    /* 111 */ { 0x06660000UL, 0x911B01A0UL },
    /* 112 */ { 0x06695555UL, 0x91BB01A0UL },
    /* 113 */ { 0x066CAAABUL, 0x925B01A0UL },
    /* 114 */ { 0x06700000UL, 0x92FB01A0UL },
    /* 115 */ { 0x06780000UL, 0x947B01A0UL },
    /* 116 */ { 0x0676AAABUL, 0x943B01A0UL },
    /* 117 */ { 0x067A0000UL, 0x94DB01A0UL },
    /* 118 */ { 0x067A0000UL, 0x94DB01A0UL },
    /* 119 */ { 0x067A0000UL, 0x94DB01A0UL },
    /* 120 */ { 0x067A0000UL, 0x94DB01A0UL },
    /* 121 */ { 0x067A0000UL, 0x94DB01A0UL },
    /* 122 */ { 0x067A0000UL, 0x94DB01A0UL },
    /* 123 */ { 0x067A0000UL, 0x94DB01A0UL },
    /* 124 */ { 0x067A0000UL, 0x94DB01A0UL },
    /* 125 */ { 0x067A0000UL, 0x94DB01A0UL },
    /* 126 */ { 0x067A0000UL, 0x94DB01A0UL },
    /* 127 */ { 0x067A0000UL, 0x94DB01A0UL },
    /* 128 */ { 0x0000007AUL, 0x008087F0UL },
    /* 129 */ { 0x0000007AUL, 0x048087F0UL },
    /* 130 */ { 0x0000007AUL, 0x088087F0UL },
    /* 131 */ { 0x0000007AUL, 0x0C8087F0UL },
    /* 132 */ { 0x0000007AUL, 0x108087F0UL },
    /* 133 */ { 0x0000007AUL, 0x008087F4UL },
    /* 134 */ { 0x0000007AUL, 0x048087F4UL },
    /* 135 */ { 0x0000007AUL, 0x088087F4UL },
    /* 136 */ { 0x0000000AUL, 0x008087F4UL },
    /* 137 */ { 0x0000000AUL, 0x048087F4UL },
    /* 138 */ { 0x0000000AUL, 0x088087F4UL },
    /* 139 */ { 0x0000000AUL, 0x0C8087F4UL },
    /* 140 */ { 0x0000000AUL, 0x108087F4UL },
    /* 141 */ { 0x0000000AUL, 0x148087F4UL },
    /* 142 */ { 0x0000000AUL, 0x008087F5UL },
    /* 143 */ { 0x0000000AUL, 0x048087F5UL },
    /* 144 */ { 0x0000000AUL, 0x088087F5UL },
    /* 145 */ { 0x0000000AUL, 0x0C8087F5UL },
    /* 146 */ { 0x0000000AUL, 0x108087F5UL },
    /* 147 */ { 0x0000000AUL, 0x008087F6UL },
    /* 148 */ { 0x0000000AUL, 0x048087F6UL },
    /* 149 */ { 0x0000000AUL, 0x088087F6UL },
    /* 150 */ { 0x0000000AUL, 0x0C8087F6UL },
    /* 151 */ { 0x0000000AUL, 0x108087F6UL },
    /* 152 */ { 0x0000000AUL, 0x148087F6UL },
    /* 153 */ { 0x0000000AUL, 0x011087F6UL },
    /* 154 */ { 0x0000000AUL, 0x051087F6UL },
    /* 155 */ { 0x0000000AUL, 0x091087F6UL },
    /* 156 */ { 0x0000000AUL, 0x0D1087F6UL },
    /* 157 */ { 0x0000000AUL, 0x111087F6UL },
    /* 158 */ { 0x0000000AUL, 0x151087F6UL },
    /* 159 */ { 0x0000000AUL, 0x012487F6UL },
    /* 160 */ { 0x0000000AUL, 0x052487F6UL },
    /* 161 */ { 0x0000000AUL, 0x092487F6UL },
    /* 162 */ { 0x0000000AUL, 0x0D2487F6UL },
    /* 163 */ { 0x0000000AUL, 0x008087F7UL },
    /* 164 */ { 0x0000000AUL, 0x048087F7UL },
    /* 165 */ { 0x0000000AUL, 0x088087F7UL },
    /* 166 */ { 0x0000000AUL, 0x0C8087F7UL },
    /* 167 */ { 0x0000000AUL, 0x108087F7UL },
    /* 168 */ { 0x0000000AUL, 0x148087F7UL },
    /* 169 */ { 0x0000000AUL, 0x011087F7UL },
    /* 170 */ { 0x0000000AUL, 0x051087F7UL },
    /* 171 */ { 0x0000000AUL, 0x091087F7UL },
    /* 172 */ { 0x0000000AUL, 0x0D1087F7UL },
    /* 173 */ { 0x0000000AUL, 0x111087F7UL },
    /* 174 */ { 0x0000000AUL, 0x151087F7UL },
    /* 175 */ { 0x0000000AUL, 0x012487F7UL },
    /* 176 */ { 0x0000000AUL, 0x052487F7UL },
    /* 177 */ { 0x0000000AUL, 0x092487F7UL },
    /* 178 */ { 0x0000000AUL, 0x0D2487F7UL },
    /* 179 */ { 0x0000000AUL, 0x112487F7UL },
    /* 180 */ { 0x0000000AUL, 0x0D248F17UL },
    /* 181 */ { 0x0000000AUL, 0x11248F17UL },
    /* 182 */ { 0x0000000AUL, 0x15248F17UL },
    /* 183 */ { 0x0000000AUL, 0x01350F17UL },
    /* 184 */ { 0x0000000AUL, 0x05350F17UL },
    /* 185 */ { 0x0000000AUL, 0x09350F17UL },
    /* 186 */ { 0x0000000AUL, 0x15249C57UL },
    /* 187 */ { 0x0000000AUL, 0x01351C57UL },
    /* 188 */ { 0x0000000AUL, 0x05351C57UL },
    /* 189 */ { 0x0000000AUL, 0x09351C57UL },
    /* 190 */ { 0x0000000AUL, 0x1524AAB7UL },
    /* 191 */ { 0x0000000AUL, 0x01352AB7UL },
    /* 192 */ { 0x0000000AUL, 0x05352AB7UL },
    /* 193 */ { 0x0000000AUL, 0x09352AB7UL },
    /* 194 */ { 0x0000000AUL, 0x0D352AB7UL },
    /* 195 */ { 0x0000000AUL, 0x11352AB7UL },
    /* 196 */ { 0x0000000AUL, 0x11353217UL },
    /* 197 */ { 0x0000000AUL, 0x15353217UL },
    /* 198 */ { 0x0000000AUL, 0x02453217UL },
    /* 199 */ { 0x0000000AUL, 0x06453217UL },
    /* 200 */ { 0x0000000AUL, 0x0A453217UL },
    /* 201 */ { 0x0000000AUL, 0x0E453217UL },
    /* 202 */ { 0x0000000AUL, 0x12453217UL },
    /* 203 */ { 0x0000000AUL, 0x16453217UL },
    /* 204 */ { 0x0000000AUL, 0x0E453997UL },
    /* 205 */ { 0x0000000AUL, 0x12453997UL },
    /* 206 */ { 0x0000000AUL, 0x16453997UL },
    /* 207 */ { 0x0000000AUL, 0x02593997UL },
    /* 208 */ { 0x0000000AUL, 0x02594137UL },
    /* 209 */ { 0x0000000AUL, 0x06594137UL },
    /* 210 */ { 0x0000000AUL, 0x0A594137UL },
    /* 211 */ { 0x0000000AUL, 0x0E594137UL },
    /* 212 */ { 0x0000000AUL, 0x12594137UL },
    /* 213 */ { 0x0000000AUL, 0x0E594137UL },
    /* 214 */ { 0x0000000AUL, 0x125948F7UL },
    /* 215 */ { 0x0000000AUL, 0x165948F7UL },
    /* 216 */ { 0x0000000AUL, 0x026A48F7UL },
    /* 217 */ { 0x0000000AUL, 0x066A48F7UL },
    /* 218 */ { 0x0000000AUL, 0x0A6A48F7UL },
    /* 219 */ { 0x0000000AUL, 0x0E6A48F7UL },
    /* 220 */ { 0x0000000AUL, 0x126A48F7UL },
    /* 221 */ { 0x0000000AUL, 0x166A48F7UL },
    /* 222 */ { 0x0000000AUL, 0x166A48F7UL },
    /* 223 */ { 0x0000000AUL, 0x166A48F7UL },
    /* 224 */ { 0x00000078UL, 0x17836876UL },
    /* 225 */ { 0x00000078UL, 0x17A36876UL },
    /* 226 */ { 0x00000078UL, 0x17C36876UL },
    /* 227 */ { 0x00000078UL, 0x17E36876UL },
    /* 228 */ { 0x00000078UL, 0x57E36876UL },
    /* 229 */ { 0x00000078UL, 0x97E36876UL },
    /* 230 */ { 0x00000078UL, 0xD7E36876UL },
    /* 231 */ { 0x00000078UL, 0xD7E36876UL },
    /* 232 */ { 0x00000078UL, 0xD7E36876UL },
    /* 233 */ { 0x00000078UL, 0xD7E36876UL },
    /* 234 */ { 0x00000078UL, 0xD7E36876UL },
    /* 235 */ { 0x00000078UL, 0xD7E36876UL },
    /* 236 */ { 0x00000078UL, 0xD7E36876UL },
    /* 237 */ { 0x00000078UL, 0xD7E36876UL },
    /* 238 */ { 0x00000078UL, 0xD7E36876UL },
    /* 239 */ { 0x00000078UL, 0xD7E36876UL },
    /* 240 */ { 0x00000078UL, 0x17830871UL },
    /* 241 */ { 0x00000078UL, 0x17831871UL },
    /* 242 */ { 0x00000078UL, 0x17832871UL },
    /* 243 */ { 0x00000078UL, 0x17834871UL },
    /* 244 */ { 0x00000078UL, 0x17836871UL },
    /* 245 */ { 0x00000078UL, 0x17A36871UL },
    /* 246 */ { 0x00000078UL, 0x17E36871UL },
    /* 247 */ { 0x00000078UL, 0x57E36871UL },
    /* 248 */ { 0x00000078UL, 0x97E36871UL },
    /* 249 */ { 0x00000078UL, 0xD7E36875UL },
    /* 250 */ { 0x00000078UL, 0xD7E36876UL },
    /* 251 */ { 0x00000078UL, 0xD7E3687aUL },
    /* 252 */ { 0x00000078UL, 0xD7E3687aUL },
    /* 253 */ { 0x00000078UL, 0xD7E3687aUL },
    /* 254 */ { 0x00000078UL, 0xD7E3687aUL },
    /* 255 */ { 0x00000078UL, 0xD7E3687aUL },
};

/*------------------- Unique Device MAC Resolution -------------------*/

/*
 * Official SDK factory MAC location in the last 4 KiB reserved Flash sector:
 *   8 MiB - 256 + 0x40 = 0x7FFF40 -> offset 0x1F40 inside NORFLASH_RESERVED_BASE (0x7FE000).
 * Layout: 6-byte MAC + 2-byte CRC16.
 */
#define FACTORY_MAC_RESERVED_OFFSET 0x00001F40UL

/*
 * Dedicated NVS sector for Tier-3 random MAC fallback (emulator / blank Flash UID).
 * Preferences uses sectors 0..1 (0x0000..0x1FFF); the last NVS sector (0xD000) is unused.
 */
#define NVS_MAC_SECTOR_OFFSET       (NORFLASH_NVS_SIZE - NORFLASH_NVS_SECTOR_SIZE)
#define NVS_MAC_MAGIC               0x3143414DUL /* "MAC1" */

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint8_t  mac[6];
    uint16_t crc16;
    uint32_t reserved;
} nvs_mac_record_t;

static uint8_t s_device_mac[6];
static int s_device_mac_ready = 0;
static const char *s_device_mac_source = "none";

static int mac_is_valid_unicast(const uint8_t mac[6])
{
    if ((mac[0] & 0x01U) != 0U) {
        return 0;
    }
    uint8_t all_or = 0U;
    uint8_t all_and = 0xFFU;
    for (int i = 0; i < 6; i++) {
        all_or |= mac[i];
        all_and &= mac[i];
    }
    return (all_or != 0U && all_and != 0xFFU) ? 1 : 0;
}

static int uid_is_valid(const uint8_t uid[16])
{
    for (int i = 1; i < 16; i++) {
        if (uid[i] != uid[0]) {
            return 1;
        }
    }
    return 0;
}

static void resolve_device_mac_once(void)
{
    if (s_device_mac_ready) {
        return;
    }

    /* Tier 1: Factory-programmed MAC + CRC16 in Flash reserved region (0x7FFF40). */
    uint8_t raw[8];
    if (norflash_read_reserved(FACTORY_MAC_RESERVED_OFFSET, raw, sizeof(raw)) == 0 &&
        mac_is_valid_unicast(raw)) {
        uint16_t calc = CRC16(raw, 6U);
        uint16_t crc_be = (uint16_t)(((uint16_t)raw[6] << 8) | raw[7]);
        uint16_t crc_le = (uint16_t)(((uint16_t)raw[7] << 8) | raw[6]);
        if (calc == crc_be || calc == crc_le) {
            memcpy(s_device_mac, raw, 6U);
            s_device_mac_source = "factory_flash";
            s_device_mac_ready = 1;
            goto done;
        }
    }

    /* Tier 2: Deterministic locally-administered MAC from SPI NOR 16-byte hardware UID. */
    uint8_t uid[16];
    if (norflash_read_uid(uid) == 0 && uid_is_valid(uid)) {
        static const uint8_t kDomain[12] = {
            'A', 'C', '7', '9', '-', 'M', 'A', 'C', '-', 'V', '1', ':'
        };
        uint8_t msg[sizeof(kDomain) + sizeof(uid)];
        uint8_t digest[32];
        memcpy(msg, kDomain, sizeof(kDomain));
        memcpy(msg + sizeof(kDomain), uid, sizeof(uid));
        if (mbedtls_sha256_ret(msg, sizeof(msg), digest, 0) == 0) {
            memcpy(s_device_mac, digest, 6U);
            s_device_mac[0] = (uint8_t)((s_device_mac[0] & 0xFEU) | 0x02U);
            if (mac_is_valid_unicast(s_device_mac)) {
                s_device_mac_source = "flash_uid";
                s_device_mac_ready = 1;
                goto done;
            }
        }
    }

    /* Tier 3: NVS-persisted random MAC fallback (e.g. emulator or Flash without 0x4B UID). */
    nvs_mac_record_t rec;
    if (norflash_nvs_read(NVS_MAC_SECTOR_OFFSET, &rec, sizeof(rec)) == 0 &&
        rec.magic == NVS_MAC_MAGIC &&
        mac_is_valid_unicast(rec.mac) &&
        rec.crc16 == CRC16(rec.mac, 6U)) {
        memcpy(s_device_mac, rec.mac, 6U);
        s_device_mac_source = "nvs_cached";
        s_device_mac_ready = 1;
        goto done;
    }

    do {
        ac79_random_bytes(s_device_mac, 6U);
        s_device_mac[0] = (uint8_t)((s_device_mac[0] & 0xFEU) | 0x02U);
    } while (!mac_is_valid_unicast(s_device_mac));

    rec.magic = NVS_MAC_MAGIC;
    memcpy(rec.mac, s_device_mac, 6U);
    rec.crc16 = CRC16(rec.mac, 6U);
    rec.reserved = 0U;
    if (norflash_nvs_erase_sector(NVS_MAC_SECTOR_OFFSET) == 0) {
        (void)norflash_nvs_write(NVS_MAC_SECTOR_OFFSET, &rec, sizeof(rec));
    }
    s_device_mac_source = "nvs_rand";
    s_device_mac_ready = 1;

done:
    board_printf("[MAC] %02X:%02X:%02X:%02X:%02X:%02X (src=%s)\n",
                 s_device_mac[0], s_device_mac[1], s_device_mac[2],
                 s_device_mac[3], s_device_mac[4], s_device_mac[5],
                 s_device_mac_source);
}

void ac79_get_device_mac(uint8_t out_mac[6])
{
    resolve_device_mac_once();
    if (out_mac != NULL) {
        memcpy(out_mac, s_device_mac, 6U);
    }
}

const char *ac79_get_device_mac_source(void)
{
    resolve_device_mac_once();
    return s_device_mac_source;
}

static char s_wl_sta_ini[1536];

static void format_wl_sta_ini(void)
{
    uint8_t mac[6];
    ac79_get_device_mac(mac);
    snprintf(s_wl_sta_ini, sizeof(s_wl_sta_ini),
             "Default\n"
             "MacAddress=%02x:%02x:%02x:%02x:%02x:%02x\n"
             "CountryRegion=1\n"
             "CountryRegionABand=0\n"
             "CountryCode=CN\n"
             "ChannelGeography=1\n"
             "SSID=DEFAULT_CONNECT_SSID\n"
             "NetworkType=Infra\n"
             "WirelessMode=9\n"
             "Channel=1\n"
             "BeaconPeriod=100\n"
             "TxPower=100\n"
             "BGProtection=0\n"
             "TxPreamble=1\n"
             "RTSThreshold=2347\n"
             "FragThreshold=2346\n"
             "TxBurst=0\n"
             "PktAggregate=0\n"
             "WmmCapable=1\n"
             "AckPolicy=0;0;0;0\n"
             "AuthMode=OPEN\n"
             "EncrypType=NONE\n"
             "WPAPSK=\n"
             "DefaultKeyID=1\n"
             "PSMode=CAM\n"
             "AutoRoaming=0\n"
             "RoamThreshold=70\n"
             "APSDCapable=1\n"
             "APSDAC=0;0;0;0\n"
             "HT_RDG=1\n"
             "HT_EXTCHA=0\n"
             "HT_OpMode=0\n"
             "HT_MpduDensity=4\n"
             "HT_BW=0\n"
             "HT_BADecline=0\n"
             "HT_AutoBA=1\n"
             "HT_AMSDU=0\n"
             "HT_BAWinSize=64\n"
             "HT_GI=0\n"
             "HT_MCS=33\n"
             "HT_MIMOPSMode=3\n"
             "HT_DisallowTKIP=1\n"
             "HT_STBC=0\n"
             "BeaconLostTime=16\n"
             "FtSupport=0\n"
             "RadioOn=1\n"
             "PMFMFPC=0\n"
             "PMFMFPR=0\n"
             "PMFSHA256=0\n",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

const char *GET_WL_STA_DAT(void)
{
    if (s_wl_sta_ini[0] == '\0') {
        format_wl_sta_ini();
    }
    return s_wl_sta_ini;
}

int GET_WL_STA_DAT_LEN(void)
{
    return (int)strlen(GET_WL_STA_DAT());
}

static char s_wl_ap_ini[2048];
static int s_wl_ap_channel = 6;

static void format_wl_ap_ini(const char *ssid, const char *auth_mode,
                             const char *encryp_type, const char *psk)
{
    uint8_t mac[6];
    ac79_get_device_mac(mac);
    snprintf(s_wl_ap_ini, sizeof(s_wl_ap_ini),
             "Default\n"
             "MacAddress=%02x:%02x:%02x:%02x:%02x:%02x\n"
             "CountryRegion=1\n"
             "CountryRegionABand=0\n"
             "CountryCode=CN\n"
             "BssidNum=1\n"
             "MaxStaNum=4\n"
             "IdleTimeout=300\n"
             "SSID=%s\n"
             "WirelessMode=9\n"
             "TxRate=0\n"
             "Channel=%d\n"
             "BasicRate=15\n"
             "BeaconPeriod=100\n"
             "DtimPeriod=1\n"
             "TxPower=50\n"
             "DisableOLBC=0\n"
             "BGProtection=0\n"
             "TxAntenna=\n"
             "RxAntenna=\n"
             "TxPreamble=1\n"
             "RTSThreshold=2347\n"
             "FragThreshold=2346\n"
             "TxBurst=0\n"
             "PktAggregate=0\n"
             "TurboRate=0\n"
             "WmmCapable=1\n"
             "APSDCapable=0\n"
             "DLSCapable=0\n"
             "APAifsn=3;7;1;1\n"
             "APCwmin=4;4;3;2\n"
             "APCwmax=6;10;4;3\n"
             "APTxop=0;0;94;47\n"
             "APACM=0;0;0;0\n"
             "BSSAifsn=3;7;2;2\n"
             "BSSCwmin=4;4;3;2\n"
             "BSSCwmax=10;10;4;3\n"
             "BSSTxop=0;0;94;47\n"
             "BSSACM=0;0;0;0\n"
             "AckPolicy=0;0;0;0\n"
             "NoForwarding=0\n"
             "NoForwardingBTNBSSID=0\n"
             "HideSSID=0\n"
             "StationKeepAlive=0\n"
             "ShortSlot=1\n"
             "AutoChannelSelect=0\n"
             "IEEE8021X=0\n"
             "IEEE80211H=0\n"
             "CSPeriod=10\n"
             "WirelessEvent=0\n"
             "PreAuth=0\n"
             "AuthMode=%s\n"
             "EncrypType=%s\n"
             "RekeyInterval=0\n"
             "RekeyMethod=DISABLE\n"
             "PMKCachePeriod=10\n"
             "WPAPSK=%s\n"
             "DefaultKeyID=1\n"
             "own_ip_addr=192.168.1.1\n"
             "HT_HTC=0\n"
             "HT_RDG=1\n"
             "HT_EXTCHA=0\n"
             "HT_LinkAdapt=0\n"
             "HT_OpMode=0\n"
             "HT_MpduDensity=4\n"
             "HT_BW=0\n"
             "HT_BADecline=0\n"
             "HT_AutoBA=1\n"
             "HT_AMSDU=0\n"
             "HT_BAWinSize=64\n"
             "HT_GI=0\n"
             "HT_MCS=33\n"
             "RadioOn=1\n"
             "PMFMFPC=0\n"
             "PMFMFPR=0\n"
             "PMFSHA256=0\n",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
             ssid, s_wl_ap_channel, auth_mode, encryp_type, psk);
}

const char *GET_WL_AP_DAT(void)
{
    if (s_wl_ap_ini[0] == '\0') {
        format_wl_ap_ini("AC79-Setup", "OPEN", "NONE", "");
    }
    return s_wl_ap_ini;
}

int GET_WL_AP_DAT_LEN(void)
{
    return (int)strlen(GET_WL_AP_DAT());
}

int wl_set_wifi_channel(int channel)
{
    if (channel < 1 || channel > 13) {
        return -1;
    }
    s_wl_ap_channel = channel;
    return 0;
}

int wl_ap_init(const char *ssid, const char *passphrase)
{
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) > 32U) {
        return -1;
    }
    if (passphrase == NULL || passphrase[0] == '\0') {
        format_wl_ap_ini(ssid, "OPEN", "NONE", "");
        return 0;
    }
    size_t plen = strlen(passphrase);
    if (plen < 8U || plen > 63U) {
        return -1;
    }
    format_wl_ap_ini(ssid, "WPA2PSK", "AES", passphrase);
    return 0;
}

/*------------------- Wi-Fi Callbacks, Calibration & VM Stubs -------------------*/

int syscfg_read(u16 item_id, void *buf, u16 len)
{
    (void)item_id;
    (void)buf;
    (void)len;
    return -1;
}

int syscfg_write(u16 item_id, void *buf, u16 len)
{
    (void)item_id;
    (void)buf;
    return (int)len;
}

int wifi_get_rf_trim_data(void *info, int size)
{
    (void)info;
    (void)size;
    return -1;
}

int wifi_set_rf_trim_data(void *info, int size)
{
    (void)info;
    (void)size;
    return 0;
}

void wifi_get_xosc(u8 *xosc)
{
    if (xosc != NULL) {
        xosc[0] = 0x0bU;
        xosc[1] = 0x0bU;
    }
}

void wifi_get_mcs_dgain(u8 *mcs_dgain)
{
    static const u8 s_mcs_dgain[20] = {
        45, 45, 45, 42,
        60, 60, 75, 70, 62, 52, 50, 38,
        62, 80, 70, 62, 50, 48, 40, 36
    };
    if (mcs_dgain != NULL) {
        memcpy(mcs_dgain, s_mcs_dgain, sizeof(s_mcs_dgain));
    }
}

int wifi_get_pa_trim_data(u8 *pa_data)
{
    static const u8 s_pa_trim[7] = { 1, 7, 4, 7, 11, 1, 7 };
    if (pa_data != NULL) {
        memset(pa_data, 0, 16);
        memcpy(pa_data, s_pa_trim, sizeof(s_pa_trim));
    }
    return 1;
}

void set_bss_table_record(char *data, u32 len)
{
    (void)data;
    (void)len;
}

int get_bss_table_record(char *data, u32 len)
{
    (void)data;
    (void)len;
    return 0;
}

void set_scan_result_record(char *data, u32 len)
{
    (void)data;
    (void)len;
}

int get_stored_scan_record(char *data, u32 len)
{
    (void)data;
    (void)len;
    return 0;
}

const char wifi_ap_scan_support = 0;

void AsicRxAntEvalTimeout(void *sys_specific, void *fun_arg1, void *rv, void *fun_arg2)
{
    (void)sys_specific;
    (void)fun_arg1;
    (void)rv;
    (void)fun_arg2;
}
