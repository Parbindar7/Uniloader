// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2025, Victor Paul <vipollmail@gmail.com>
 */

#ifndef RAMDISK_HANDLER_H_   /* Include guard */
#define RAMDISK_HANDLER_H_

#include <stdint.h>

extern unsigned long ramdisk_size;

void ramdisk_handler_set_override(uint64_t start, uint64_t size);
int ramdisk_handler_has_override(void);
int ramdisk_handler_patch_dtb(const void *fdt, void *buf, int bufsize);

#endif
