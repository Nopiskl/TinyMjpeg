/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef TINYMJPEG_H
#define TINYMJPEG_H

#define TMJ_CTRL          0x00
#define TMJ_ENABLE        (1U << 0)
#define TMJ_RESET         (1U << 1)
#define TMJ_STATUS        0x04
#define TMJ_FRAME_DONE    (1U << 1)
#define TMJ_PACKET_ERROR  (1U << 2)
#define TMJ_QUALITY       0x0c
#define TMJ_RESTART       0x10
#define TMJ_FRAME_SIZE    0x14
#define TMJ_FRAME_DIM     0x18
#define TMJ_CAPS          0x1c
#define TMJ_ID            0x20
#define TMJ_ABI_V1        0x544d4a01
#define TMJ_CAPACITY      0x24
#define TMJ_FLAGS         0x28
#define TMJ_DONE          (1U << 0)
#define TMJ_OVERFLOW      (1U << 1)
#define TMJ_KEEP_ERROR    (1U << 2)
#define TMJ_BYTES         0x2c
#define TMJ_BUS_WIDTH     0x30

#define TMJ_TX_DONE       (1U << 0)
#define TMJ_RX_DONE       (1U << 1)
#define TMJ_DMA_ERROR     (1U << 2)
#define TMJ_STOP          (1U << 3)
#define TMJ_BOTH          (TMJ_TX_DONE | TMJ_RX_DONE)

enum tmj_result {
	TMJ_WAIT,
	TMJ_SUCCESS,
	TMJ_ERROR,
};

/* Shared by the driver and host tests. A zero RX residue may mean that
 * the provider cannot report a short transfer. The IP counts valid lanes.
 */
static inline enum tmj_result
tmj_result(unsigned int events, unsigned int status, unsigned int flags,
	   unsigned int capacity, unsigned int frame_size, unsigned int bytes,
	   unsigned int rx_residue)
{
	if ((events & (TMJ_STOP | TMJ_DMA_ERROR)) ||
	    (status & TMJ_PACKET_ERROR) || (flags & (TMJ_OVERFLOW | TMJ_KEEP_ERROR)))
		return TMJ_ERROR;

	if ((events & TMJ_BOTH) != TMJ_BOTH)
		return TMJ_WAIT;

	if (!(flags & TMJ_DONE) || !bytes || bytes > capacity || bytes != frame_size)
		return TMJ_ERROR;
	if (rx_residue && rx_residue != capacity - bytes)
		return TMJ_ERROR;
	return TMJ_SUCCESS;
}

#endif
