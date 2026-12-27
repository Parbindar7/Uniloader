// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal strictly read-only UFSHCI driver for Exynos 9610/9611.
 * Reuses S-Boot's already-initialized UFS link and only issues SCSI READ(10).
 */

#include <drivers/exynos-ufs.h>
#include <lib/debug.h>
#include <string.h>

#define EXYNOS9611_UFS_VS_HCI_BASE	0x13521100UL
#define HCI_UTRL_NEXUS_TYPE		0x40

/* Standard UFSHCI registers */
#define REG_INTERRUPT_STATUS		0x20
#define REG_CONTROLLER_STATUS		0x30
#define REG_CONTROLLER_ENABLE		0x34
#define REG_UTP_TRANSFER_REQ_LIST_BASE_L 0x50
#define REG_UTP_TRANSFER_REQ_LIST_BASE_H 0x54
#define REG_UTP_TRANSFER_REQ_DOOR_BELL	0x58
#define REG_UTP_TRANSFER_REQ_LIST_CLEAR	0x5c
#define REG_UTP_TRANSFER_REQ_LIST_RUN_STOP 0x60

#define CONTROLLER_ENABLE		(1U << 0)
#define DEVICE_PRESENT			(1U << 0)
#define UTP_TRANSFER_REQ_LIST_READY	(1U << 1)
#define UTP_TRANSFER_REQ_LIST_RUN	(1U << 0)

/* UPIU constants */
#define UPIU_TX_COMMAND			0x01
#define UPIU_CMD_FLAGS_READ		0x40
#define UPIU_DATA_DIR_FROM_DEVICE	(2U << 25)
#define UPIU_CMD_TYPE_UFS_STORAGE	(1U << 28)

/* SCSI READ(10) + read-only wake-up commands — zero write commands exist */
#define SCSI_TEST_UNIT_READY		0x00
#define SCSI_START_STOP_UNIT		0x1b
#define SCSI_READ_10			0x28

#define UFS_MAX_PRDT_ENTRIES		16
#define UFS_MAX_CHUNK_BYTES		4096U /* Exynos HCI_RXPRDT_ENTRY_SIZE = 4K */
#define UFS_POLL_TIMEOUT		2000000U

struct ufshcd_sg_entry {
	uint32_t base_addr;
	uint32_t upper_addr;
	uint32_t reserved;
	uint32_t size; /* bytes - 1 */
} __attribute__((packed));

struct utp_upiu_header {
	uint8_t dword_0;
	uint8_t dword_1;
	uint8_t dword_2;
	uint8_t dword_3;
	uint32_t dword_4;
	uint32_t dword_5;
} __attribute__((packed));

struct utp_cmd_req_upiu {
	struct utp_upiu_header header;
	uint32_t exp_data_transfer_len; /* big-endian */
	uint8_t cdb[16];
} __attribute__((packed));

struct utp_cmd_rsp_upiu {
	struct utp_upiu_header header;
	uint32_t residual_transfer_count;
	uint32_t reserved[4];
	uint16_t sense_data_len;
	uint8_t sense_data[18];
} __attribute__((packed));

struct utp_ucd {
	struct utp_cmd_req_upiu cmd;
	uint8_t pad_cmd[128 - sizeof(struct utp_cmd_req_upiu)];
	struct utp_cmd_rsp_upiu rsp;
	uint8_t pad_rsp[128 - sizeof(struct utp_cmd_rsp_upiu)];
	struct ufshcd_sg_entry prdt[UFS_MAX_PRDT_ENTRIES];
} __attribute__((packed));

struct utp_utrd {
	uint32_t dw0;
	uint32_t dw1;
	uint32_t dw2; /* OCS */
	uint32_t dw3;
	uint32_t ucd_ba;
	uint32_t ucd_bau;
	uint16_t rsp_len; /* in dwords */
	uint16_t rsp_off; /* in dwords */
	uint16_t prdt_len; /* number of entries */
	uint16_t prdt_off; /* in dwords */
} __attribute__((packed));

static struct utp_utrd g_utrd __attribute__((aligned(1024)));
static struct utp_ucd g_ucd __attribute__((aligned(128)));

static inline uint32_t ufs_readl(uintptr_t base, uint32_t off)
{
	return *(volatile uint32_t *)(base + off);
}

static inline void ufs_writel(uintptr_t base, uint32_t off, uint32_t val)
{
	*(volatile uint32_t *)(base + off) = val;
}

static inline uint32_t cpu_to_be32(uint32_t v)
{
	return ((v & 0x000000ffU) << 24) |
	       ((v & 0x0000ff00U) << 8) |
	       ((v & 0x00ff0000U) >> 8) |
	       ((v & 0xff000000U) >> 24);
}

#ifdef __aarch64__
static void dcache_clean_range(const void *addr, uint64_t size)
{
	uint64_t start = (uint64_t)addr & ~63ULL;
	uint64_t end = ((uint64_t)addr + size + 63ULL) & ~63ULL;

	for (; start < end; start += 64)
		__asm__ volatile("dc cvac, %0" : : "r"(start) : "memory");
	__asm__ volatile("dsb sy" : : : "memory");
}

static void dcache_inval_range(const void *addr, uint64_t size)
{
	uint64_t start = (uint64_t)addr & ~63ULL;
	uint64_t end = ((uint64_t)addr + size + 63ULL) & ~63ULL;

	for (; start < end; start += 64)
		__asm__ volatile("dc civac, %0" : : "r"(start) : "memory");
	__asm__ volatile("dsb sy" : : : "memory");
}
#else
static void dcache_clean_range(const void *addr, uint64_t size) { (void)addr; (void)size; }
static void dcache_inval_range(const void *addr, uint64_t size) { (void)addr; (void)size; }
#endif

static void ufs_wake_lun(struct exynos_ufs_dev *dev);

int exynos_ufs_init(struct exynos_ufs_dev *dev, uintptr_t hci_base, uint8_t lun)
{
	uint32_t hce, hcs;
	uint64_t utrl_addr;

	if (!dev)
		return -1;

	dev->hci_base = hci_base ? hci_base : EXYNOS9611_UFS_HCI_BASE;
	dev->sector_size = EXYNOS9611_UFS_SECTOR_SIZE;
	dev->lun = lun;

	hce = ufs_readl(dev->hci_base, REG_CONTROLLER_ENABLE);
	hcs = ufs_readl(dev->hci_base, REG_CONTROLLER_STATUS);
	if (!(hce & CONTROLLER_ENABLE) || !(hcs & DEVICE_PRESENT) ||
	    !(hcs & UTP_TRANSFER_REQ_LIST_READY)) {
		printk(KERN_ERR, "exynos-ufs: HCI not enabled/ready by S-Boot (hce=0x%x hcs=0x%x)\n",
		       hce, hcs);
		return -2;
	}

	/* Stop list briefly while pointing UTRL base to our single slot-0 UTRD */
	ufs_writel(dev->hci_base, REG_UTP_TRANSFER_REQ_LIST_RUN_STOP, 0);
	utrl_addr = (uint64_t)(uintptr_t)&g_utrd;
	ufs_writel(dev->hci_base, REG_UTP_TRANSFER_REQ_LIST_BASE_L, (uint32_t)(utrl_addr & 0xffffffffULL));
	ufs_writel(dev->hci_base, REG_UTP_TRANSFER_REQ_LIST_BASE_H, (uint32_t)(utrl_addr >> 32));
	ufs_writel(dev->hci_base, REG_UTP_TRANSFER_REQ_LIST_RUN_STOP, UTP_TRANSFER_REQ_LIST_RUN);

	printk(KERN_INFO, "exynos-ufs: read-only HCI ready at 0x%lx (lun=%u, lba=%u)\n",
	       (unsigned long)dev->hci_base, dev->lun, dev->sector_size);
	ufs_wake_lun(dev);
	return 0;
}

static int ufs_read_chunk(struct exynos_ufs_dev *dev, uint32_t lba, uint16_t blocks, void *buf)
{
	uint32_t bytes = (uint32_t)blocks * dev->sector_size;
	uint64_t ucd_addr = (uint64_t)(uintptr_t)&g_ucd;
	uint64_t buf_addr = (uint64_t)(uintptr_t)buf;
	uint32_t timeout = UFS_POLL_TIMEOUT;
	uint32_t ocs;
	uint8_t scsi_rsp, scsi_status;

	if (bytes == 0 || bytes > UFS_MAX_CHUNK_BYTES)
		return -1;

	memset(&g_utrd, 0, sizeof(g_utrd));
	memset(&g_ucd, 0, sizeof(g_ucd));

	/* UTRD slot 0 */
	g_utrd.dw0 = UPIU_CMD_TYPE_UFS_STORAGE | UPIU_DATA_DIR_FROM_DEVICE;
	g_utrd.dw2 = 0x0f; /* Invalid OCS sentinel until controller writes back */
	g_utrd.ucd_ba = (uint32_t)(ucd_addr & 0xffffffffULL);
	g_utrd.ucd_bau = (uint32_t)(ucd_addr >> 32);
	/* Exynos UFSHCI quirk: UFSHCD_QUIRK_PRDT_BYTE_GRAN (all offsets/lengths in bytes) */
	g_utrd.rsp_len = 128U;
	g_utrd.rsp_off = 128U;
	g_utrd.prdt_len = (uint16_t)sizeof(struct ufshcd_sg_entry);
	g_utrd.prdt_off = 256U;

	/* Command UPIU: READ(10) */
	g_ucd.cmd.header.dword_0 = UPIU_TX_COMMAND;
	g_ucd.cmd.header.dword_1 = UPIU_CMD_FLAGS_READ;
	g_ucd.cmd.header.dword_2 = dev->lun;
	g_ucd.cmd.header.dword_3 = 0x01; /* task tag */
	g_ucd.cmd.exp_data_transfer_len = cpu_to_be32(bytes);

	g_ucd.cmd.cdb[0] = SCSI_READ_10;
	g_ucd.cmd.cdb[2] = (uint8_t)(lba >> 24);
	g_ucd.cmd.cdb[3] = (uint8_t)(lba >> 16);
	g_ucd.cmd.cdb[4] = (uint8_t)(lba >> 8);
	g_ucd.cmd.cdb[5] = (uint8_t)(lba);
	g_ucd.cmd.cdb[7] = (uint8_t)(blocks >> 8);
	g_ucd.cmd.cdb[8] = (uint8_t)(blocks);

	/* Single contiguous PRDT entry (<= 256 KiB) */
	g_ucd.prdt[0].base_addr = (uint32_t)(buf_addr & 0xffffffffULL);
	g_ucd.prdt[0].upper_addr = (uint32_t)(buf_addr >> 32);
	g_ucd.prdt[0].size = bytes - 1U;

	dcache_clean_range(&g_utrd, sizeof(g_utrd));
	dcache_clean_range(&g_ucd, sizeof(g_ucd));
	dcache_inval_range(buf, bytes);

	{
		uint32_t nt = ufs_readl(EXYNOS9611_UFS_VS_HCI_BASE, HCI_UTRL_NEXUS_TYPE);
		ufs_writel(EXYNOS9611_UFS_VS_HCI_BASE, HCI_UTRL_NEXUS_TYPE, nt | 1U);
	}
	ufs_writel(dev->hci_base, REG_INTERRUPT_STATUS, 0xffffffffU);
	ufs_writel(dev->hci_base, REG_UTP_TRANSFER_REQ_DOOR_BELL, 1U);

	while ((ufs_readl(dev->hci_base, REG_UTP_TRANSFER_REQ_DOOR_BELL) & 1U) && --timeout)
		;

	if (!timeout) {
		printk(KERN_ERR, "exynos-ufs: READ(10) timeout at lba=%u blocks=%u\n", lba, blocks);
		return -2;
	}

	dcache_inval_range(&g_utrd, sizeof(g_utrd));
	dcache_inval_range(&g_ucd, sizeof(g_ucd));
	dcache_inval_range(buf, bytes);

	ocs = g_utrd.dw2 & 0xffU;
	scsi_rsp = (uint8_t)((g_ucd.rsp.header.dword_4 >> 16) & 0xffU);
	scsi_status = (uint8_t)((g_ucd.rsp.header.dword_4 >> 24) & 0xffU);
	if (ocs != 0 || scsi_rsp != 0 || scsi_status != 0) {
		printk(KERN_ERR, "exynos-ufs: READ(10) ocs=0x%x t=%x d4=%x d5=%x sd=%x/%x/%x/%x\n",
		       ocs, g_ucd.rsp.header.dword_0, g_ucd.rsp.header.dword_4,
		       g_ucd.rsp.header.dword_5, g_ucd.rsp.sense_data[0],
		       g_ucd.rsp.sense_data[2], g_ucd.rsp.sense_data[12],
		       g_ucd.rsp.sense_data[13]);
		printk(KERN_ERR, "exynos-ufs: IS=0x%x UECPA=0x%x UECDL=0x%x db=0x%x\n",
		       ufs_readl(dev->hci_base, REG_INTERRUPT_STATUS),
		       ufs_readl(dev->hci_base, 0x38),
		       ufs_readl(dev->hci_base, 0x3c),
		       ufs_readl(dev->hci_base, REG_UTP_TRANSFER_REQ_DOOR_BELL));
		return -3;
	}
	return 0;
}

static int ufs_send_nodata(struct exynos_ufs_dev *dev, const uint8_t cdb[16], uint8_t lun)
{
	uint64_t ucd_addr = (uint64_t)(uintptr_t)&g_ucd;
	uint32_t timeout = UFS_POLL_TIMEOUT;

	memset(&g_utrd, 0, sizeof(g_utrd));
	memset(&g_ucd, 0, sizeof(g_ucd));

	g_utrd.dw0 = UPIU_CMD_TYPE_UFS_STORAGE;
	g_utrd.dw2 = 0x0f;
	g_utrd.ucd_ba = (uint32_t)(ucd_addr & 0xffffffffULL);
	g_utrd.ucd_bau = (uint32_t)(ucd_addr >> 32);
	g_utrd.rsp_len = 128U;
	g_utrd.rsp_off = 128U;
	g_utrd.prdt_len = 0;
	g_utrd.prdt_off = 256U;

	g_ucd.cmd.header.dword_0 = UPIU_TX_COMMAND;
	g_ucd.cmd.header.dword_1 = 0x00;
	g_ucd.cmd.header.dword_2 = lun;
	g_ucd.cmd.header.dword_3 = 0x01;
	g_ucd.cmd.exp_data_transfer_len = 0;
	memcpy(g_ucd.cmd.cdb, cdb, 16);

	dcache_clean_range(&g_utrd, sizeof(g_utrd));
	dcache_clean_range(&g_ucd, sizeof(g_ucd));

	{
		uint32_t nt = ufs_readl(EXYNOS9611_UFS_VS_HCI_BASE, HCI_UTRL_NEXUS_TYPE);
		ufs_writel(EXYNOS9611_UFS_VS_HCI_BASE, HCI_UTRL_NEXUS_TYPE, nt | 1U);
	}
	ufs_writel(dev->hci_base, REG_INTERRUPT_STATUS, 0xffffffffU);
	ufs_writel(dev->hci_base, REG_UTP_TRANSFER_REQ_DOOR_BELL, 1U);

	while ((ufs_readl(dev->hci_base, REG_UTP_TRANSFER_REQ_DOOR_BELL) & 1U) && --timeout)
		;

	if (!timeout)
		return -2;

	dcache_inval_range(&g_utrd, sizeof(g_utrd));
	dcache_inval_range(&g_ucd, sizeof(g_ucd));
	return (int)((g_ucd.rsp.header.dword_4 >> 24) & 0xffU);
}

static int ufs_query_read(struct exynos_ufs_dev *dev, uint8_t opcode, uint8_t idn, uint32_t *out_val)
{
	uint64_t ucd_addr = (uint64_t)(uintptr_t)&g_ucd;
	uint32_t timeout = UFS_POLL_TIMEOUT;
	uint8_t *cmd_bytes = (uint8_t *)&g_ucd.cmd;
	uint8_t *rsp_bytes = (uint8_t *)&g_ucd.rsp;

	memset(&g_utrd, 0, sizeof(g_utrd));
	memset(&g_ucd, 0, sizeof(g_ucd));

	g_utrd.dw0 = 0x20000000U; /* UTP_DEVICE_MANAGEMENT_FUNCTION */
	g_utrd.dw2 = 0x0f;
	g_utrd.ucd_ba = (uint32_t)(ucd_addr & 0xffffffffULL);
	g_utrd.ucd_bau = (uint32_t)(ucd_addr >> 32);
	g_utrd.rsp_len = 128U;
	g_utrd.rsp_off = 128U;
	g_utrd.prdt_len = 0;
	g_utrd.prdt_off = 256U;

	/* Query Request UPIU (0x16), Standard Read Request (0x01) */
	cmd_bytes[0] = 0x16;
	cmd_bytes[3] = 0x01; /* task tag */
	cmd_bytes[5] = 0x01; /* QUERY_FUNC_STD_READ_REQUEST */
	cmd_bytes[12] = opcode;
	cmd_bytes[13] = idn;

	dcache_clean_range(&g_utrd, sizeof(g_utrd));
	dcache_clean_range(&g_ucd, sizeof(g_ucd));

	{
		uint32_t nt = ufs_readl(EXYNOS9611_UFS_VS_HCI_BASE, HCI_UTRL_NEXUS_TYPE);
		ufs_writel(EXYNOS9611_UFS_VS_HCI_BASE, HCI_UTRL_NEXUS_TYPE, nt & ~1U);
	}
	ufs_writel(dev->hci_base, REG_INTERRUPT_STATUS, 0xffffffffU);
	ufs_writel(dev->hci_base, REG_UTP_TRANSFER_REQ_DOOR_BELL, 1U);

	while ((ufs_readl(dev->hci_base, REG_UTP_TRANSFER_REQ_DOOR_BELL) & 1U) && --timeout)
		;

	if (!timeout)
		return -2;

	dcache_inval_range(&g_utrd, sizeof(g_utrd));
	dcache_inval_range(&g_ucd, sizeof(g_ucd));

	if (out_val) {
		if (opcode == 0x05) /* READ_FLAG */
			*out_val = rsp_bytes[23];
		else /* READ_ATTR */
			*out_val = ((uint32_t)rsp_bytes[20] << 24) |
				   ((uint32_t)rsp_bytes[21] << 16) |
				   ((uint32_t)rsp_bytes[22] << 8) |
				   (uint32_t)rsp_bytes[23];
	}
	return (int)rsp_bytes[6]; /* response code */
}

static void ufs_wake_lun(struct exynos_ufs_dev *dev)
{
	uint8_t ssu_cdb[16] __attribute__((aligned(16))) = { SCSI_START_STOP_UNIT, 0, 0, 0, 0x10, 0 };
	uint32_t val = 0;
	int r;

	r = ufs_query_read(dev, 0x03 /* READ_ATTR */, 0x02 /* bCurrentPowerMode */, &val);
	if (r == 0 && val != 0x11)
		(void)ufs_send_nodata(dev, ssu_cdb, 0xd0);
}

int exynos_ufs_read(void *ctx, uint64_t lba, uint32_t count, void *buf)
{
	struct exynos_ufs_dev *dev = ctx;
	uint8_t *dst = buf;
	uint32_t max_blocks = UFS_MAX_CHUNK_BYTES / EXYNOS9611_UFS_SECTOR_SIZE;

	if (!dev || !buf)
		return -1;

	while (count > 0) {
		uint16_t chunk = (count > max_blocks) ? (uint16_t)max_blocks : (uint16_t)count;
		int ret = ufs_read_chunk(dev, (uint32_t)lba, chunk, dst);
		if (ret != 0)
			return ret;

		lba += chunk;
		count -= chunk;
		dst += (uint32_t)chunk * dev->sector_size;
	}
	return 0;
}
