/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LIB_ANDROID_BOOT_H
#define _LIB_ANDROID_BOOT_H

#include <stdint.h>
#include <stddef.h>

#define BOOT_MAGIC "ANDROID!"
#define BOOT_MAGIC_SIZE 8
#define BOOT_ARGS_SIZE 512
#define BOOT_EXTRA_ARGS_SIZE 1024

#define VENDOR_BOOT_MAGIC "VNDRBOOT"
#define VENDOR_BOOT_MAGIC_SIZE 8
#define VENDOR_BOOT_ARGS_SIZE 2048
#define VENDOR_BOOT_NAME_SIZE 16

#define BOOT_V3_PAGE_SIZE 4096

/* Android boot image header v3/v4 (common prefix) */
struct boot_img_hdr_v3 {
	uint8_t magic[BOOT_MAGIC_SIZE];
	uint32_t kernel_size;
	uint32_t ramdisk_size;
	uint32_t os_version;
	uint32_t header_size;
	uint32_t reserved[4];
	uint32_t header_version;
	uint8_t cmdline[BOOT_ARGS_SIZE + BOOT_EXTRA_ARGS_SIZE];
} __attribute__((packed));

/* Android vendor_boot image header v3/v4 (common prefix + v4 tail) */
struct vendor_boot_img_hdr_v4 {
	uint8_t magic[VENDOR_BOOT_MAGIC_SIZE];
	uint32_t header_version;
	uint32_t page_size;
	uint32_t kernel_addr;
	uint32_t ramdisk_addr;
	uint32_t vendor_ramdisk_size;
	uint8_t cmdline[VENDOR_BOOT_ARGS_SIZE];
	uint32_t tags_addr;
	uint8_t name[VENDOR_BOOT_NAME_SIZE];
	uint32_t header_size;
	uint32_t dtb_size;
	uint64_t dtb_addr;
	uint32_t vendor_ramdisk_table_size;
	uint32_t vendor_ramdisk_table_entry_num;
	uint32_t vendor_ramdisk_table_entry_size;
	uint32_t bootconfig_size;
} __attribute__((packed));

struct android_split_boot {
	const void *kernel;
	uint32_t kernel_size;
	const void *init_ramdisk;
	uint32_t init_ramdisk_size;
	const void *vendor_ramdisk;
	uint32_t vendor_ramdisk_size;
	const void *dtb;
	uint32_t dtb_size;
	const void *bootconfig;
	uint32_t bootconfig_size;
};

int android_parse_boot_v34(const void *boot_img, struct android_split_boot *out);
int android_parse_init_boot_v4(const void *init_boot_img, struct android_split_boot *out);
int android_parse_vendor_boot_v34(const void *vendor_boot_img, struct android_split_boot *out);
size_t android_concat_ramdisks(const struct android_split_boot *in, void *dst, size_t dst_cap);

#endif
