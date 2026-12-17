/*
 * gic_init.c -- See gic_init.h.
 */

#include "gic_init.h"

#include "xparameters.h"
#include "xil_exception.h"

static XScuGic g_gic;
static int     g_gic_ready = 0;

XScuGic *gic_get(void)
{
    return g_gic_ready ? &g_gic : (XScuGic *)0;
}

/* The Cortex-A9 BSP saves only integer registers on IRQ entry. USB setup
 * can use d16-d17 while an interrupted framebuffer fill holds its color
 * there. Save the vector state before any C code runs in the dispatcher.
 * r0 carries the GIC pointer. The extra pair keeps SP 8-byte aligned. */
__attribute__((naked)) static void gic_irq_dispatch(void *context __attribute__((unused)))
{
    __asm__ volatile(
        "vmrs r1, fpscr\n"
        "push {r1, lr}\n"
        "vpush {d0-d15}\n"
        "vpush {d16-d31}\n"
        "bl XScuGic_InterruptHandler\n"
        "vpop {d16-d31}\n"
        "vpop {d0-d15}\n"
        "pop {r1, lr}\n"
        "vmsr fpscr, r1\n"
        "bx lr\n");
}

void gic_register_irq_handler(XScuGic *gic)
{
    Xil_ExceptionRegisterHandler(XIL_EXCEPTION_ID_IRQ_INT, gic_irq_dispatch, gic);
}

int gic_init(void)
{
    XScuGic_Config *cfg;
    int status;

    if (g_gic_ready) {
        return 0;
    }

    cfg = XScuGic_LookupConfig(XPAR_XSCUGIC_0_BASEADDR);
    if (cfg == (XScuGic_Config *)0) {
        return -1;
    }

    status = XScuGic_CfgInitialize(&g_gic, cfg, cfg->CpuBaseAddress);
    if (status != XST_SUCCESS) {
        return status;
    }

    gic_register_irq_handler(&g_gic);

    Xil_ExceptionEnable();

    g_gic_ready = 1;
    return 0;
}
