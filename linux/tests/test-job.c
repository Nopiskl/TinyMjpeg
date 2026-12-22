// SPDX-License-Identifier: GPL-2.0-only
// Test the actual completion decision used by tmj_wait() without a kernel.
#include <assert.h>
#include <stdio.h>

#include "tinymjpeg.h"

static unsigned int checks;

static void expect(enum tmj_result result, unsigned int events, unsigned int status,
		   unsigned int flags, unsigned int cap, unsigned int size,
		   unsigned int bytes, unsigned int residue)
{
	assert(tmj_result(events, status, flags, cap, size, bytes, residue) == result);
	checks++;
}

int main(void)
{
	unsigned int first, events;
	const unsigned int cap = 4096, size = 861;

	/* Neither the core's frame_done nor a single DMA interrupt is enough. */
	expect(TMJ_WAIT, 0, TMJ_FRAME_DONE, 0, cap, 0, 0, 0);
	for (first = TMJ_TX_DONE; first <= TMJ_RX_DONE; first <<= 1) {
		expect(TMJ_WAIT, first, TMJ_FRAME_DONE, TMJ_DONE, cap, size, size, 0);
		events = first | (TMJ_BOTH ^ first);
		expect(TMJ_SUCCESS, events, 0, TMJ_DONE, cap, size, size, cap - size);
		expect(TMJ_ERROR, first | TMJ_STOP, 0, TMJ_DONE, cap, size, size, 0);
	}
	for (events = 0; events <= TMJ_BOTH; events++) {
		expect(TMJ_ERROR, events, TMJ_PACKET_ERROR, TMJ_DONE, cap, size, size, 0);
		expect(TMJ_ERROR, events, 0, TMJ_OVERFLOW, cap, size, 0, 0);
		expect(TMJ_ERROR, events, 0, TMJ_DONE | TMJ_OVERFLOW, cap, size, size, 0);
		expect(TMJ_ERROR, events, 0, TMJ_KEEP_ERROR, cap, size, 0, 0);
		expect(TMJ_ERROR, events | TMJ_DMA_ERROR, 0, TMJ_DONE, cap, size, size, 0);
		expect(TMJ_ERROR, events | TMJ_STOP, 0, TMJ_DONE, cap, size, size, 0);
	}
	expect(TMJ_SUCCESS, TMJ_BOTH, 0, TMJ_DONE, cap, size, size, 0);
	expect(TMJ_SUCCESS, TMJ_BOTH, 0, TMJ_DONE, size, size, size, 0);
	expect(TMJ_ERROR, TMJ_BOTH, 0, 0, cap, size, size, 0);
	expect(TMJ_ERROR, TMJ_BOTH, 0, TMJ_DONE, cap, 0, 0, 0);
	expect(TMJ_ERROR, TMJ_BOTH, 0, TMJ_DONE, size - 1, size, size, 0);
	expect(TMJ_ERROR, TMJ_BOTH, 0, TMJ_DONE, cap, size + 1, size, 0);
	expect(TMJ_ERROR, TMJ_BOTH, 0, TMJ_DONE, cap, size, size, cap - size + 1);
	printf("PASS: %u driver completion checks\n", checks);
	return 0;
}
