# SPDX-License-Identifier: GPL-2.0-only
KDIR ?= /lib/modules/$(shell uname -r)/build
OUT := $(abspath ../build/linux)
DRIVER := drivers/media/platform/tinymjpeg
HOSTCC ?= cc

.PHONY: all module tools test
all: module tools

module:
	mkdir -p $(OUT)/module
	cp $(DRIVER)/tinymjpeg.[ch] $(DRIVER)/Makefile $(OUT)/module/
	$(MAKE) -C $(KDIR) M=$(OUT)/module W=1 modules

tools: $(OUT)/tinymjpeg-encode

$(OUT)/tinymjpeg-encode: tools/tinymjpeg-encode.c
	mkdir -p $(OUT)
	$(if $(CROSS_COMPILE),$(CROSS_COMPILE)gcc,$(CC)) -std=gnu11 -O2 -Wall -Wextra $(CFLAGS) $< -o $@

test: $(OUT)/test-job
	$(OUT)/test-job

$(OUT)/test-job: tests/test-job.c $(DRIVER)/tinymjpeg.h
	mkdir -p $(OUT)
	$(HOSTCC) -std=c11 -O2 -Wall -Wextra -Werror -I$(DRIVER) $< -o $@
