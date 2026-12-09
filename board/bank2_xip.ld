ENTRY(_start)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x02000120, LENGTH = 0x004B0000
    RAM   (rwx) : ORIGIN = 0x01c00000, LENGTH = 0x0007bd80
    SDRAM (rwx) : ORIGIN = 0x04000000, LENGTH = DEFINED(__AC79_SDRAM_SIZE) ? __AC79_SDRAM_SIZE : 0x00200000
}

/*
 * Reserved top-of-SRAM regions:
 *   0x01c7ed80 .. 0x01c7fd7f : 4 KiB ISR supervisor stack (SSP)
 *   0x01c7fd80 .. 0x01c7fdff : UPDATA_BEG soft-reset/bootloader handoff mailbox
 *   0x01c7fe00 .. 0x01c7ffff : Hardware 128-entry IRQ vector table (+ BOOT_INFO_RAM at entry)
 */
__sp_top  = 0x01c7ed80;
__ssp_top = 0x01c7fd80;

SECTIONS
{
    .text : ALIGN(4)
    {
        KEEP(*(.text.entry))
        *(.text .text.*)
        *(.rf.text*)
        *(.volatile_ram_code .volatile_ram_code.*)
        . = ALIGN(4);
        btctler_code_start = .;
        BTCTLER_CONTROLLER_CODE_START = .;
        *(.bt_rf_const) *(.bt_rf_code)
        *(.vendor_manager_const) *(.vendor_manager_code)
        *(.device_manager_const) *(.device_manager_code)
        *(.hci_controller_const) *(.hci_controller_code)
        *(.hci_interface_const) *(.hci_interface_code)
        BTCTLER_CONTROLLER_CODE_SIZE = ABSOLUTE(. - BTCTLER_CONTROLLER_CODE_START);
        BTCTLER_LE_CONTROLLER_CODE_START = .;
        *(.ble_rf_const) *(.ble_rf_code)
        *(.ble_ll_const) *(.ble_ll_code)
        *(.ble_hci_const) *(.ble_hci_code)
        BTCTLER_LE_CONTROLLER_CODE_SIZE = ABSOLUTE(. - BTCTLER_LE_CONTROLLER_CODE_START);
        BTCTLER_CL_CODE_START = .;
        *(.bredr_irq) *(.bredr_irq_code) *(.bredr_irq_const)
        *(.classic_lmp_*) *(.classic_hci_*) *(.classic_rf_*) *(.classic_bb_*)
        *(.classic_tws_*) *(.tws_media_sync_*) *(.tws_data_forward_*)
        *(.lmp_irq_code) *(.link_bulk_code) *(.frame_irq_code)
        *(.link_task_const) *(.link_task_code)
        *(.classic_irq_const) *(.classic_irq_code) *(.tws_irq_code)
        BTCTLER_CL_CODE_SIZE = ABSOLUTE(. - BTCTLER_CL_CODE_START);
        . = ALIGN(4);
        tws_func_stub_begin = .;
        KEEP(*(.tws_func_stub))
        tws_func_stub_end = .;
        tws_sync_call_begin = .;
        KEEP(*(.tws_sync_call))
        tws_sync_call_end = .;
        tws_sync_channel_begin = .;
        KEEP(*(.tws_sync_channel.*))
        tws_sync_channel_end = .;
        btctler_code_end = .;
        . = ALIGN(4);
    } > FLASH

    .rodata : ALIGN(4)
    {
        *(.rodata .rodata.*)
        . = ALIGN(4);
        __ctors_start = .;
        KEEP(*(SORT(.ctors.*)))
        KEEP(*(.ctors))
        __ctors_end = .;
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
        . = ALIGN(4);
    } > FLASH

    .ram_code : ALIGN(4)
    {
        __ram_code_vma_start = .;
        *(.ram_code .ram_code.*)
        . = ALIGN(4);
        __ram_code_vma_end = .;
    } > RAM AT > FLASH
    __ram_code_lma_start = LOADADDR(.ram_code);

    .data : ALIGN(4)
    {
        __data_vma_start = .;
        *(.data .data.*)
        *(.sram .sram.*)
        . = ALIGN(4);
        btctler_data_start = .;
        BTCTLER_CONTROLLER_DATA_START = .;
        *(.bt_rf_data) *(.vendor_manager_data) *(.device_manager_data)
        *(.hci_controller_data) *(.hci_interface_data)
        BTCTLER_CONTROLLER_DATA_SIZE = ABSOLUTE(. - BTCTLER_CONTROLLER_DATA_START);
        BTCTLER_LE_CONTROLLER_DATA_START = .;
        *(.ble_ll_data) *(.ble_hci_data) *(.classic_hci_data) *(.ble_rf_data)
        BTCTLER_LE_CONTROLLER_DATA_SIZE = ABSOLUTE(. - BTCTLER_LE_CONTROLLER_DATA_START);
        BTCTLER_CL_DATA_START = .;
        *(.classic_lmp_*_data) *(.classic_lmp_data) *(.classic_rf_data) *(.classic_bb_data)
        BTCTLER_CL_DATA_SIZE = ABSOLUTE(. - BTCTLER_CL_DATA_START);
        btctler_data_end = .;
        . = ALIGN(4);
        __data_vma_end = .;
    } > RAM AT > FLASH
    __data_lma_start = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4)
    {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        btctler_bss_start = .;
        BTCTLER_CONTROLLER_BSS_START = .;
        *(.bd_base) *(.bredr_rxtx_bulk)
        acl_tx_pool = .;
        *(.bredr_tx_bulk)
        acl_tx_pool_end = acl_tx_pool + 2048;
        . = acl_tx_pool_end;
        acl_rx_pool = .;
        *(.bredr_rx_bulk)
        acl_rx_pool_end = acl_rx_pool + 2048;
        . = acl_rx_pool_end;
        tws_bulk_pool = .;
        tws_bulk_pool_end = tws_bulk_pool;
        *(.bt_rf_bss) *(.hci_controller_bss) *(.hci_interface_bss)
        *(.device_manager_bss) *(.vendor_manager_bss)
        BTCTLER_CONTROLLER_BSS_SIZE = ABSOLUTE(. - BTCTLER_CONTROLLER_BSS_START);
        BTCTLER_LE_CONTROLLER_BSS_START = .;
        *(.ble_hci_bss) *(.ble_ll_bss) *(.ble_rf_bss)
        BTCTLER_LE_CONTROLLER_BSS_SIZE = ABSOLUTE(. - BTCTLER_LE_CONTROLLER_BSS_START);
        BTCTLER_CL_BSS_START = .;
        *(.classic_rf_bss) *(.classic_lmp_*_bss) *(.classic_lmp_bss)
        *(.classic_bb_bss) *(.classic_hci_bss)
        BTCTLER_CL_BSS_SIZE = ABSOLUTE(. - BTCTLER_CL_BSS_START);
        btctler_bss_end = .;
        . = ALIGN(4);
        __bss_end = .;
    } > RAM

    .sdram_bss (NOLOAD) : ALIGN(8)
    {
        __sdram_bss_start = .;
        *(.sdram_bss .sdram_bss.*)
        . = ALIGN(8);
        __sdram_bss_end = .;
    } > SDRAM

    /DISCARD/ :
    {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
