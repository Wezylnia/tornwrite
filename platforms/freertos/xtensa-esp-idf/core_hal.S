/* Core routines of the ESP32 FreeRTOS build that the ESP-IDF port and context code call. The build uses the
 * windowed ABI. xthal_window_spill keeps the register frames that its return chain needs and drops the older
 * ones, which no code returns to once the scheduler starts. xthal_window_spill_nw is the spill of a solicited
 * task switch; it is not implemented and stops the run with a message. The extra non-window state is saved and
 * restored with the macros that the core configuration defines in tie-asm.h. */
#include "xtensa/config/core.h"
#include "xtensa/config/tie-asm.h"

    .section .text

    .align  4
    .global xthal_window_spill
    .type   xthal_window_spill, @function
xthal_window_spill:
    entry   sp, 16
    retw
    .size   xthal_window_spill, . - xthal_window_spill

    /* Stops the run: the spill of a solicited task switch is not implemented. Called with call0 from the
     * port's yield path, which has no window of its own to return through. */
    .align  4
    .global xthal_window_spill_nw
    .type   xthal_window_spill_nw, @function
xthal_window_spill_nw:
    call0   window_spill_from_switch_unsupported
    .size   xthal_window_spill_nw, . - xthal_window_spill_nw

    .align  4
    .global xthal_save_extra_nw
    .type   xthal_save_extra_nw, @function
xthal_save_extra_nw:
    xchal_ncp_store a2, a3, a3, a3, a3
    ret
    .size   xthal_save_extra_nw, . - xthal_save_extra_nw

    .align  4
    .global xthal_restore_extra_nw
    .type   xthal_restore_extra_nw, @function
xthal_restore_extra_nw:
    xchal_ncp_load a2, a3, a3, a3, a3
    ret
    .size   xthal_restore_extra_nw, . - xthal_restore_extra_nw

    /* Sets the interrupt level of PS to the low four bits of a2 and returns the level that it replaces. */
    .align  4
    .global _xtos_set_intlevel
    .type   _xtos_set_intlevel, @function
_xtos_set_intlevel:
    entry   sp, 16
    rsr     a3, ps
    extui   a4, a3, 0, 4
    srli    a3, a3, 4
    slli    a3, a3, 4
    extui   a5, a2, 0, 4
    or      a3, a3, a5
    wsr     a3, ps
    rsync
    mov     a2, a4
    retw
    .size   _xtos_set_intlevel, . - _xtos_set_intlevel
