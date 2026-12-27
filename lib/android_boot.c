// SPDX-License-Identifier: GPL-2.0-only
#include <lib/android_boot.h>
#include <string.h>

static inline uint32_t align_up(uint32_t val, uint32_t align)
{
	return (val + align - 1U) & ~(align - 1U);
}

int android_parse_boot_v34(const void *boot_img, struct android_split_boot *out)
{
	const struct boot_img_hdr_v3 *hdr = boot_img;
	const uint8_t *base = boot_img;
	uint32_t k_off;

	if (!hdr || !out)
		return -1;
	if (memcmp(hdr->magic, BOOT_MAGIC, BOOT_MAGIC_SIZE) != 0)
		return -2;
	if (hdr->header_version < 3 || hdr->header_version > 4)
		return -3;

	k_off = BOOT_V3_PAGE_SIZE;
	out->kernel = base + k_off;
	out->kernel_size = hdr->kernel_size;

	if (hdr->ramdisk_size) {
		uint32_t r_off = k_off + align_up(hdr->kernel_size, BOOT_V3_PAGE_SIZE);
		out->init_ramdisk = base + r_off;
		out->init_ramdisk_size = hdr->ramdisk_size;
	}
	return 0;
}

int android_parse_init_boot_v4(const void *init_boot_img, struct android_split_boot *out)
{
	const struct boot_img_hdr_v3 *hdr = init_boot_img;
	const uint8_t *base = init_boot_img;

	if (!hdr || !out)
		return -1;
	if (memcmp(hdr->magic, BOOT_MAGIC, BOOT_MAGIC_SIZE) != 0)
		return -2;
	if (hdr->header_version != 4)
		return -3;

	out->init_ramdisk = base + BOOT_V3_PAGE_SIZE;
	out->init_ramdisk_size = hdr->ramdisk_size;
	return 0;
}

int android_parse_vendor_boot_v34(const void *vendor_boot_img, struct android_split_boot *out)
{
	const struct vendor_boot_img_hdr_v4 *hdr = vendor_boot_img;
	const uint8_t *base = vendor_boot_img;
	uint32_t ps, off;

	if (!hdr || !out)
		return -1;
	if (memcmp(hdr->magic, VENDOR_BOOT_MAGIC, VENDOR_BOOT_MAGIC_SIZE) != 0)
		return -2;
	if (hdr->header_version < 3 || hdr->header_version > 4)
		return -3;

	ps = hdr->page_size ? hdr->page_size : BOOT_V3_PAGE_SIZE;
	off = align_up(hdr->header_size, ps);

	out->vendor_ramdisk = base + off;
	out->vendor_ramdisk_size = hdr->vendor_ramdisk_size;
	off += align_up(hdr->vendor_ramdisk_size, ps);

	out->dtb = base + off;
	out->dtb_size = hdr->dtb_size;
	off += align_up(hdr->dtb_size, ps);

	if (hdr->header_version >= 4) {
		off += align_up(hdr->vendor_ramdisk_table_size, ps);
		out->bootconfig = hdr->bootconfig_size ? (base + off) : NULL;
		out->bootconfig_size = hdr->bootconfig_size;
	} else {
		out->bootconfig = NULL;
		out->bootconfig_size = 0;
	}
	return 0;
}

static void copy_ramdisk(uint8_t *dst, const uint8_t *src, size_t n)
{
	size_t aligned = n & ~15ULL;
	size_t i;

	if (aligned && !(((uintptr_t)dst | (uintptr_t)src) & 15ULL)) {
		uint64_t *d64 = (uint64_t *)dst;
		const uint64_t *s64 = (const uint64_t *)src;
		for (i = 0; i < aligned / 8; i++)
			d64[i] = s64[i];
		for (i = aligned; i < n; i++)
			dst[i] = src[i];
	} else {
		for (i = 0; i < n; i++)
			dst[i] = src[i];
	}
}

/* Android GKI order: vendor_ramdisk first, then init_boot ramdisk, then bootconfig */
size_t android_concat_ramdisks(const struct android_split_boot *in, void *dst, size_t dst_cap)
{
	uint8_t *p = dst;
	size_t total = 0;

	if (!in || !dst)
		return 0;

	if (in->vendor_ramdisk && in->vendor_ramdisk_size) {
		if (total + in->vendor_ramdisk_size > dst_cap)
			return 0;
		copy_ramdisk(p + total, in->vendor_ramdisk, in->vendor_ramdisk_size);
		total += in->vendor_ramdisk_size;
	}
	if (in->init_ramdisk && in->init_ramdisk_size) {
		if (total + in->init_ramdisk_size > dst_cap)
			return 0;
		copy_ramdisk(p + total, in->init_ramdisk, in->init_ramdisk_size);
		total += in->init_ramdisk_size;
	}
	if (in->bootconfig && in->bootconfig_size) {
		if (total + in->bootconfig_size > dst_cap)
			return 0;
		copy_ramdisk(p + total, in->bootconfig, in->bootconfig_size);
		total += in->bootconfig_size;
	}
	return total;
}
