.text

.globl vPortStartFirstTask
.globl vPortPendSVHandler
.globl irq_stub_table

.extern __ssp_top
.extern pxCurrentTCB
.extern vPortSwitchContext
.extern vPortIrqDispatch

/*
 * Start the highest priority task ready to run.
 * Resets SSP cleanly, arms ICFG bit 8 (0x100) while keeping bit 9 clear,
 * and restores the initial 19-word context frame with sti + rti.
 */
vPortStartFirstTask:
    cli
    r0 = __ssp_top
    ssp = r0
    r1 = 0x100
    icfg = r1
    r2 = pxCurrentTCB
    r1 = [r2]
    r0 = [r1]
    sp = r0
    {psr, rets, reti} = [sp++]
    {r15-r0} = [sp++]
    usp = sp
    sti
    rti

/*
 * Software IRQ 120 handler: preemptive context switch.
 * Context frame (19 words, low -> high address):
 *   reti, rets, psr, r0, r1..r15
 */
vPortPendSVHandler:
    cli
    csync
    csync
    sp = usp
    [--sp] = {r15-r0}
    [--sp] = {psr, rets, reti}

    r2 = pxCurrentTCB
    r1 = [r2]
    r0 = sp
    [r1] = r0
    sp = ssp

    call vPortSwitchContext

    r2 = pxCurrentTCB
    r1 = [r2]
    r0 = [r1]
    sp = r0
    {psr, rets, reti} = [sp++]
    {r15-r0} = [sp++]
    usp = sp
    sp = ssp
    sti
    rti

/*
 * Common hardware IRQ dispatcher on SSP (20 words saved -> 8-byte aligned SSP).
 * Incoming r0 = IRQ index; incoming [sp] = interrupted r0.
 */
irq_common_dispatch:
    [--sp] = {r15-r1}
    [--sp] = {psr, rets, reti}
    sp += -4
    r1 = sp + 4

    call vPortIrqDispatch

    sp += 4
    {psr, rets, reti} = [sp++]
    {r15-r1} = [sp++]
    {r0} = [sp++]
    rti

.macro DEFINE_IRQ_STUB n
irq_stub_\n:
    [--sp] = {r0}
    r0 = \n
    goto irq_common_dispatch
.endm

.macro DEFINE_IRQ_PTR n
    .long irq_stub_\n
.endm

.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127
    DEFINE_IRQ_STUB \n
.endr

.section .rodata.irq_table, "a"
.align 4
irq_stub_table:
.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127
    DEFINE_IRQ_PTR \n
.endr
