#ifndef PC_TRANSPORTER_REGS_H
#define PC_TRANSPORTER_REGS_H

#define PCT_MMIO_BASE       0x40080000U
#define PCT_REG(index)      (PCT_MMIO_BASE + 4U * (index))
#define PCT_CARD_ID         0x50435435U

#define PCT_STATUS          PCT_REG(1U)
#define PCT_TRANSFER        PCT_REG(2U)
#define PCT_PORT_INDEX      PCT_REG(3U)
#define PCT_PORT_DATA       PCT_REG(4U)
#define PCT_LATE_READS      PCT_REG(5U)
#define PCT_WRITE_DROPS     PCT_REG(6U)
#define PCT_DDR_ERRORS      PCT_REG(7U)
#define PCT_DIAG_CONTROL    PCT_REG(8U)
#define PCT_KEYS            PCT_REG(9U)
#define PCT_ACK_DATA        PCT_REG(10U)
#define PCT_CGA_STATE       PCT_REG(11U)
#define PCT_CGA_CRTC_LOW    PCT_REG(12U)
#define PCT_CGA_CRTC_HIGH   PCT_REG(13U)
#define PCT_VIRTUAL_HOLDS   PCT_REG(14U)
#define PCT_VIRTUAL_HOLD_MAX PCT_REG(15U)
#define PCT_CGA_GEOMETRY    PCT_REG(16U)
#define PCT_CGA_RASTER      PCT_REG(17U)
#define PCT_FIRST_MISS      PCT_REG(18U)
#define PCT_RAM_READS       PCT_REG(19U)
#define PCT_READY_READS     PCT_REG(20U)
#define PCT_BAND_READS      PCT_REG(21U)

#define PCT_CGA_TEXT_80COL   (1U << 0)
#define PCT_CGA_GRAPHICS     (1U << 1)
#define PCT_CGA_VIDEO_ENABLE (1U << 3)
#define PCT_CGA_BLINK        (1U << 5)

#define PCT_ENABLED         (1U << 0)
#define PCT_RESET           (1U << 1)
#define PCT_HALT            (1U << 2)
#define PCT_INT             (1U << 3)
#define PCT_APPLE_IRQ_ENABLED (1U << 4)
#define PCT_PENDING         (1U << 5)
#define PCT_DRAINED         (1U << 6)
#define PCT_FAULT           (1U << 7)
#define PCT_POST            (1U << 31)
#define PCT_CLEAR_COUNTERS  (1U << 0)
#define PCT_CANCEL          (1U << 1)
#define PCT_ACCEPT_INT      (1U << 2)

#endif
