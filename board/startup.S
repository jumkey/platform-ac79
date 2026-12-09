.section .text.entry, "ax"
.globl _start

.extern __ssp_top
.extern __sp_top
.extern c_main

/*
 * Bank 2 XIP entry point called by boot24k_new.bin:
 *   r0 = struct boot_device_info * (at BOOT_INFO_RAM = 0x01c7fe08)
 */
_start:
    cli
    r4 = r0
    r0 = __ssp_top
    ssp = r0
    r0 = __sp_top
    sp = r0
    r0 = r4
    goto c_main
