// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, FelcoX <parbindarsingh@outlook.com>
 */

#include <board.h>
#include <util.h>
#include <drivers/exynos-ufs.h>
#include <drivers/framework.h>
#include <drivers/ramdisk-handler.h>
#include <lib/android_boot.h>
#include <lib/debug.h>
#include <lib/gpt.h>
#include <lib/simplefb.h>
#include <main/main.h>
#include <string.h>

#define M31_INIT_BOOT_BUF_ADDR		0x94000000UL
#define M31_VENDOR_BOOT_BUF_ADDR	0x95000000UL

static struct video_info m31_fb = {
	.format = FB_FORMAT_ARGB8888,
	.width = 1080,
	.height = 2340,
	.stride = 4,
	.address = (void *)0xca000000
};

static const struct device m31_devices[] = {
	{ "simplefb", &m31_fb, "fb" },
};

static int m31_early_init(void)
{
	return 0;
}

#ifdef CONFIG_EXYNOS_UFS
static inline uint32_t align_up_4k(uint32_t val)
{
	return (val + (EXYNOS9611_UFS_SECTOR_SIZE - 1U)) &
	       ~(EXYNOS9611_UFS_SECTOR_SIZE - 1U);
}

static int m31_load_split_boot(void)
{
	struct exynos_ufs_dev ufs;
	struct gpt_partition init_part, vboot_part;
	struct android_split_boot split;
	uint8_t *init_buf = (uint8_t *)M31_INIT_BOOT_BUF_ADDR;
	uint8_t *vboot_buf = (uint8_t *)M31_VENDOR_BOOT_BUF_ADDR;
	uint64_t init_lba, vboot_lba;
	uint64_t init_max_bytes, vboot_max_bytes;
	const struct boot_img_hdr_v3 *ihdr;
	const struct vendor_boot_img_hdr_v4 *vhdr;
	uint32_t init_bytes, vboot_bytes, vps;
	size_t total_rd;

	memset(&split, 0, sizeof(split));

	if (exynos_ufs_init(&ufs, EXYNOS9611_UFS_HCI_BASE, 0) != 0) {
		printk(KERN_ERR, "m31: UFS init failed\n");
		return 1;
	}

	if (gpt_find_partition(exynos_ufs_read, &ufs, ufs.sector_size,
			       "init_boot", &init_part) != 0 ||
	    gpt_find_partition(exynos_ufs_read, &ufs, ufs.sector_size,
			       "vendor_boot", &vboot_part) != 0) {
		printk(KERN_ERR, "m31: GPT init_boot/vendor_boot not found\n");
		return 1;
	}

	init_lba = init_part.first_lba;
	vboot_lba = vboot_part.first_lba;
	init_max_bytes = (init_part.last_lba - init_part.first_lba + 1ULL) * ufs.sector_size;
	vboot_max_bytes = (vboot_part.last_lba - vboot_part.first_lba + 1ULL) * ufs.sector_size;

	if (init_max_bytes > M31_SPLIT_INIT_BOOT_MAX_SIZE)
		init_max_bytes = M31_SPLIT_INIT_BOOT_MAX_SIZE;
	if (vboot_max_bytes > M31_SPLIT_VENDOR_BOOT_MAX_SIZE)
		vboot_max_bytes = M31_SPLIT_VENDOR_BOOT_MAX_SIZE;

	if (exynos_ufs_read(&ufs, init_lba, 1, init_buf) != 0 ||
	    exynos_ufs_read(&ufs, vboot_lba, 1, vboot_buf) != 0) {
		printk(KERN_ERR, "m31: failed reading init_boot/vendor_boot headers\n");
		return 1;
	}

	ihdr = (const struct boot_img_hdr_v3 *)init_buf;
	vhdr = (const struct vendor_boot_img_hdr_v4 *)vboot_buf;
	if (memcmp(ihdr->magic, BOOT_MAGIC, BOOT_MAGIC_SIZE) != 0 ||
	    memcmp(vhdr->magic, VENDOR_BOOT_MAGIC, VENDOR_BOOT_MAGIC_SIZE) != 0) {
		printk(KERN_ERR, "m31: bad magic in init_boot/vendor_boot\n");
		return 1;
	}

	vps = vhdr->page_size ? vhdr->page_size : BOOT_V3_PAGE_SIZE;
	init_bytes = BOOT_V3_PAGE_SIZE + align_up_4k(ihdr->ramdisk_size);
	vboot_bytes = align_up_4k(vhdr->header_size) +
		      align_up_4k(vhdr->vendor_ramdisk_size) +
		      align_up_4k(vhdr->dtb_size) +
		      ((vhdr->header_version >= 4) ?
		       (align_up_4k(vhdr->vendor_ramdisk_table_size) +
			align_up_4k(vhdr->bootconfig_size)) : 0U);
	(void)vps;

	if (init_bytes > init_max_bytes || vboot_bytes > vboot_max_bytes) {
		printk(KERN_ERR, "m31: init_boot/vendor_boot image exceeds partition limits\n");
		return 1;
	}

	if (exynos_ufs_read(&ufs, init_lba, init_bytes / ufs.sector_size, init_buf) != 0 ||
	    exynos_ufs_read(&ufs, vboot_lba, vboot_bytes / ufs.sector_size, vboot_buf) != 0) {
		printk(KERN_ERR, "m31: failed reading init_boot/vendor_boot payloads\n");
		return 1;
	}

	if (android_parse_init_boot_v4(init_buf, &split) != 0 ||
	    android_parse_vendor_boot_v34(vboot_buf, &split) != 0) {
		printk(KERN_ERR, "m31: failed parsing split-boot headers\n");
		return 1;
	}

	total_rd = android_concat_ramdisks(&split, (void *)CONFIG_RAMDISK_ENTRY,
					   M31_SPLIT_INIT_BOOT_MAX_SIZE + M31_SPLIT_VENDOR_BOOT_MAX_SIZE);
	if (total_rd == 0) {
		printk(KERN_ERR, "m31: failed concatenating split ramdisks\n");
		return 1;
	}

	ramdisk_handler_set_override((uint64_t)CONFIG_RAMDISK_ENTRY, (uint64_t)total_rd);
	{
		uint64_t start = (uint64_t)CONFIG_RAMDISK_ENTRY & ~63ULL;
		uint64_t end = ((uint64_t)CONFIG_RAMDISK_ENTRY + total_rd + 63ULL) & ~63ULL;
		for (; start < end; start += 64)
			__asm__ volatile("dc cvac, %0" : : "r"(start) : "memory");
		__asm__ volatile("dsb sy" : : : "memory");
	}
	*(volatile uint32_t *)(EXYNOS9611_UFS_HCI_BASE + 0x60) = 0;
	printk(KERN_INFO, "m31: loaded real GPT init_boot+vendor_boot (%lu bytes)\n",
	       (unsigned long)total_rd);
	return 0;
}
#endif

struct board_data board_ops = {
	.name = "samsung-m31",
	.devices = m31_devices,
	.num_devices = ARRAY_SIZE(m31_devices),
	.ops = {
		.early_init = m31_early_init,
#ifdef CONFIG_EXYNOS_UFS
		.late_init = m31_load_split_boot,
#endif
	},
	.quirks = 0
};
