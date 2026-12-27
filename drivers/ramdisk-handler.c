// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2025, Victor Paul <vipollmail@gmail.com>
 */

#include <drivers/ramdisk-handler.h>
#include <lib/debug.h>
#include <lib/libfdt/libfdt.h>

static uint64_t override_start;
static uint64_t override_size;

void ramdisk_handler_set_override(uint64_t start, uint64_t size)
{
	override_start = start;
	override_size = size;
}

int ramdisk_handler_has_override(void)
{
	return override_size > 0;
}

int ramdisk_handler_patch_dtb(const void *fdt, void *buf, int bufsize)
{
	int ret, dtb_chosen_offset;
	uint64_t rd_start, rd_end;

	if (override_size > 0) {
		rd_start = override_start;
		rd_end = override_start + override_size;
	} else {
		rd_start = (uint64_t)CONFIG_RAMDISK_ENTRY;
#ifdef __aarch64__
		rd_end = rd_start + (unsigned long)&ramdisk_size;
#elif __arm__
		rd_end = rd_start + ramdisk_size;
#endif
	}

	printk(KERN_INFO, "trying to open fdt...\n");
	ret = fdt_open_into(fdt, buf, bufsize);
	if (ret < 0) {
		printk(KERN_ERR, "fdt_open_into() failed: %s\n", fdt_strerror(ret));
		return ret;
	}

	dtb_chosen_offset = fdt_path_offset(buf, "/chosen");
	if (dtb_chosen_offset < 0) {
		printk(KERN_ERR, "Could not find /chosen node: %s\n", fdt_strerror(dtb_chosen_offset));
		return dtb_chosen_offset;
	}

	printk(KERN_INFO, "adding linux,initrd-start...\n");
#ifdef __aarch64__
	ret = fdt_setprop_u64(buf, dtb_chosen_offset, "linux,initrd-start", rd_start);
#elif __arm__
	ret = fdt_setprop_u32(buf, dtb_chosen_offset, "linux,initrd-start", (uint32_t)rd_start);
#endif
	if (ret < 0) {
		printk(KERN_ERR, "failed to add linux,initrd-start: %s\n", fdt_strerror(ret));
		return ret;
	}

	printk(KERN_INFO, "adding linux,initrd-end...\n");
#ifdef __aarch64__
	ret = fdt_setprop_u64(buf, dtb_chosen_offset, "linux,initrd-end", rd_end);
#elif __arm__
	ret = fdt_setprop_u32(buf, dtb_chosen_offset, "linux,initrd-end", (uint32_t)rd_end);
#endif
	if (ret < 0) {
		printk(KERN_ERR, "failed to add linux,initrd-end: %s\n", fdt_strerror(ret));
		return ret;
	}

	return 0;
}
