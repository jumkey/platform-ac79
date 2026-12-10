#ifndef WL82_REGS_H
#define WL82_REGS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bootloader / maskrom fixed SRAM handoff regions (must stay untouched by app RAM sections). */
#define UPDATA_BEG              0x01c7fd80UL
#define ISR_VECTOR_BASE         0x01c7fe00UL
#define BOOT_INFO_RAM           0x01c7fe08UL
#define UPDATA_STAY_MAGIC       "USB_UPDATE_CUSTOM"

/* Peripheral register structures matching AC7911N (WL82) memory map. */
typedef struct {
    volatile uint32_t CON;
} JL_POWER_TypeDef;

typedef struct {
    volatile uint32_t RST_SRC;
} JL_SYSTEM_TypeDef;

typedef struct {
    volatile uint32_t CHIP_ID;
} JL_INTEST_TypeDef;

typedef struct {
    volatile uint16_t CON0;
    uint16_t _rsv0;
    volatile uint16_t CON1;
    uint16_t _rsv1;
    volatile uint16_t BAUD;
    uint16_t _rsv2;
    volatile uint8_t  BUF;
    uint8_t  _rsv3[3];
    volatile uint32_t OTCNT;
    volatile uint32_t TXADR;
    volatile uint16_t TXCNT;
    uint16_t _rsv4;
    volatile uint32_t RXSADR;
    volatile uint32_t RXEADR;
    volatile uint32_t RXCNT;
    volatile uint16_t HRXCNT;
    uint16_t _rsv5;
} JL_UART_TypeDef;

typedef struct {
    volatile uint32_t CON0;
    volatile uint32_t CON1;
    volatile uint32_t EP0_CNT;
    volatile uint32_t EP1_CNT;
    volatile uint32_t EP2_CNT;
    volatile uint32_t EP3_CNT;
    volatile uint32_t EP0_ADR;
    volatile uint32_t EP1_TADR;
    volatile uint32_t EP1_RADR;
    volatile uint32_t EP2_TADR;
    volatile uint32_t EP2_RADR;
    volatile uint32_t EP3_TADR;
    volatile uint32_t EP3_RADR;
    volatile uint32_t EP4_CNT;
    volatile uint32_t EP4_TADR;
    volatile uint32_t EP4_RADR;
} JL_USB_TypeDef;

typedef struct {
    volatile uint32_t CON0;
    volatile uint32_t CON1;
    volatile uint32_t CON2;
} JL_USB_IO_TypeDef;

typedef struct {
    volatile uint32_t CON0;
    volatile uint32_t CON1;
    volatile uint32_t CON2;
    volatile uint32_t CON3;
    volatile uint32_t CON4;
    volatile uint32_t CON5;
    volatile uint32_t CON6;
    volatile uint32_t CON7;
    volatile uint32_t CON8;
} JL_IOMAP_TypeDef;

typedef struct {
    volatile uint32_t PMU_CON;
    volatile uint32_t RTC_CON;
    volatile uint32_t SPI_CON;
    volatile uint32_t SPI_DAT;
} JL_P33_TypeDef;

typedef struct {
    volatile uint32_t OUT;
    volatile uint32_t IN;
    volatile uint32_t DIR;
    volatile uint32_t DIE;
    volatile uint32_t PU;
    volatile uint32_t PD;
    volatile uint32_t HD0;
    volatile uint32_t HD;
    volatile uint32_t DIEH;
} JL_PORT_TypeDef;

typedef struct {
    volatile uint32_t CON;
    volatile uint32_t BAUD;
    volatile uint32_t CODE;
    volatile uint32_t BASE_ADR;
} JL_SFC_TypeDef;

typedef struct {
    volatile uint32_t CON;
    volatile uint32_t RES;
} JL_ADC_TypeDef;

typedef struct {
    volatile uint32_t DAA_CON0;
    volatile uint32_t DAA_CON1;
    volatile uint32_t DAA_CON2;
    volatile uint32_t DAA_CON3;
    uint32_t _rsv_ana[3];
    volatile uint32_t DAA_CON7;
    volatile uint32_t ADA_CON0;
    volatile uint32_t ADA_CON1;
    volatile uint32_t ADA_CON2;
} JL_ANA_AUDIO_TypeDef;

typedef struct {
    volatile uint32_t DAC_CON;
    volatile uint32_t DAC_ADR;
    volatile uint16_t DAC_LEN;
    uint16_t _rsv_len;
    volatile uint16_t DAC_PNS;
    uint16_t _rsv_pns;
    volatile uint16_t DAC_HRP;
    uint16_t _rsv_hrp;
    volatile uint16_t DAC_SWP;
    uint16_t _rsv_swp;
    volatile uint16_t DAC_SWN;
    uint16_t _rsv_swn;
    volatile uint32_t RESERVED7;
    volatile uint32_t DAC_VL0;
    volatile uint32_t DAC_VL1;
    volatile uint32_t DAC_TM0;
    volatile uint32_t DAC_TM1;
    volatile uint16_t DAC_DTV;
    uint16_t _rsv_dtv;
    volatile uint16_t DAC_DTB;
    uint16_t _rsv_dtb;
    volatile uint32_t RESERVEDe;
    volatile uint16_t DAC_COP;
    uint16_t _rsv_cop;
    volatile uint32_t ADC_CON;
    volatile uint32_t ADC_ADR;
    volatile uint16_t ADC_LEN;
    uint16_t _rsv_alen;
    volatile uint16_t ADC_PNS;
    uint16_t _rsv_apns;
    volatile uint16_t ADC_HWP;
    uint16_t _rsv_ahwp;
    volatile uint16_t ADC_SRP;
    uint16_t _rsv_asrp;
    volatile uint16_t ADC_SRN;
    uint16_t _rsv_asrn;
} JL_AUDIO_TypeDef;

#define JL_PWR_CON              (*(volatile uint32_t *)0x00010000UL)
#define JL_CLK_CON1             (*(volatile uint32_t *)0x00010010UL)
#define JL_SYSTEM               ((JL_SYSTEM_TypeDef *)0x000100c0UL)
#define JL_CHIP_ID              (*(volatile uint32_t *)0x00010200UL)
#define JL_USB                  ((JL_USB_TypeDef *)0x00011800UL)
#define JL_WLA_CON0             (*(volatile uint32_t *)0x00011900UL)
#define JL_ANA_AUDIO            ((JL_ANA_AUDIO_TypeDef *)0x000119c0UL)
#define JL_UART1                ((JL_UART_TypeDef *)0x00012100UL)
#define JL_UART1_BUF_WORD       (*(volatile uint32_t *)0x0001210cUL)
#define JL_UART2                ((JL_UART_TypeDef *)0x00012200UL)
#define JL_UART2_BUF_WORD       (*(volatile uint32_t *)0x0001220cUL)
#define JL_AUDIO                ((JL_AUDIO_TypeDef *)0x00012f00UL)
#define JL_ADC                  ((JL_ADC_TypeDef *)0x00013100UL)
#define JL_P33                  ((JL_P33_TypeDef *)0x00013e00UL)
#define JL_SFC                  ((JL_SFC_TypeDef *)0x00040200UL)
#define JL_PORTA                ((JL_PORT_TypeDef *)0x00050000UL)
#define JL_PORTB                ((JL_PORT_TypeDef *)0x00050040UL)
#define JL_PORTC                ((JL_PORT_TypeDef *)0x00050080UL)
#define JL_PORTD                ((JL_PORT_TypeDef *)0x000500c0UL)
#define JL_PORTH                ((JL_PORT_TypeDef *)0x000501c0UL)
#define JL_USB_IO               ((JL_USB_IO_TypeDef *)0x00051000UL)
#define JL_IOMAP                ((JL_IOMAP_TypeDef *)0x0005101cUL)

/* Boot handoff ABI passed in r0 by boot24k_new.bin sfc_mode_boot(). */
struct flash_head {
    uint16_t crc;
    uint16_t size4burner;
    uint8_t  vid[4];
    uint32_t FlashSize;
    uint8_t  FsVersion;
    uint8_t  align;
    uint8_t  res;
    uint8_t  SpecialOptFlag;
    uint8_t  pid[16];
};

struct sfc_info {
    uint32_t sfc_base_addr;
    uint32_t app_addr;
};

struct boot_device_info {
    struct flash_head *fs_info;
    struct sfc_info    sfc;
    uint16_t           chip_id;
    uint16_t           trim_value;
    uint8_t            bt_mac_addr[8];
};

#ifdef __cplusplus
}
#endif

#endif /* WL82_REGS_H */
