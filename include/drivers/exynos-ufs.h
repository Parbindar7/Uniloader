/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _DRIVERS_EXYNOS_UFS_H
#define _DRIVERS_EXYNOS_UFS_H

#include <stdint.h>

#define EXYNOS9611_UFS_HCI_BASE		0x13520000UL
#define EXYNOS9611_UFS_SECTOR_SIZE	4096U

/* Cache-partition split-boot layout matching s5e8535-common sizes */
#define M31_SPLIT_INIT_BOOT_OFFSET	(0ULL)
#define M31_SPLIT_INIT_BOOT_MAX_SIZE	(16ULL * 1024ULL * 1024ULL)
#define M31_SPLIT_VENDOR_BOOT_OFFSET	(16ULL * 1024ULL * 1024ULL)
#define M31_SPLIT_VENDOR_BOOT_MAX_SIZE	(32ULL * 1024ULL * 1024ULL)

struct exynos_ufs_dev {
	uintptr_t hci_base;
	uint32_t sector_size;
	uint8_t lun;
};

int exynos_ufs_init(struct exynos_ufs_dev *dev, uintptr_t hci_base, uint8_t lun);
int exynos_ufs_read(void *ctx, uint64_t lba, uint32_t count, void *buf);

#endif
