// SPDX-License-Identifier: GPL-2.0-only
#include <lib/gpt.h>
#include <lib/debug.h>
#include <string.h>

struct gpt_header {
	uint64_t signature;
	uint32_t revision;
	uint32_t header_size;
	uint32_t header_crc32;
	uint32_t reserved;
	uint64_t my_lba;
	uint64_t alternate_lba;
	uint64_t first_usable_lba;
	uint64_t last_usable_lba;
	uint8_t disk_guid[16];
	uint64_t entry_lba;
	uint32_t num_entries;
	uint32_t entry_size;
	uint32_t entry_crc32;
} __attribute__((packed));

struct gpt_entry {
	uint8_t type_guid[16];
	uint8_t part_guid[16];
	uint64_t first_lba;
	uint64_t last_lba;
	uint64_t attributes;
	uint16_t name[GPT_ENTRY_NAME_LEN];
} __attribute__((packed));

static void utf16_to_ascii(const uint16_t *src, char *dst, int len)
{
	int i;

	for (i = 0; i < len && src[i]; i++)
		dst[i] = (src[i] < 0x80) ? (char)src[i] : '?';
	dst[i] = '\0';
}

static void byte_copy(void *dst, const void *src, uint32_t n)
{
	uint8_t *d = dst;
	const uint8_t *s = src;
	uint32_t i;

	for (i = 0; i < n; i++)
		d[i] = s[i];
}

int gpt_find_partition(gpt_block_read_fn read_fn, void *ctx, uint32_t lba_size,
		       const char *name, struct gpt_partition *out)
{
	static uint8_t sector[4096] __attribute__((aligned(4096)));
	struct gpt_header hdr __attribute__((aligned(16)));
	uint32_t per_lba, i, e;
	uint64_t cur_lba;

	if (!read_fn || !name || !out || (lba_size != 512 && lba_size != 4096))
		return -1;

	/* Primary GPT header is at LBA 1 */
	if (read_fn(ctx, 1, 1, sector) != 0)
		return -2;

	byte_copy(&hdr, sector, sizeof(hdr));
	if (hdr.signature != GPT_HEADER_SIG || hdr.entry_size < sizeof(struct gpt_entry))
		return -3;

	per_lba = lba_size / hdr.entry_size;
	if (per_lba == 0 || hdr.num_entries > 256)
		return -6;
	cur_lba = hdr.entry_lba;

	for (i = 0; i < hdr.num_entries; cur_lba++) {
		if (read_fn(ctx, cur_lba, 1, sector) != 0)
			return -4;

		for (e = 0; e < per_lba && i < hdr.num_entries; e++, i++) {
			const struct gpt_entry *ent =
				(const struct gpt_entry *)(sector + e * hdr.entry_size);
			char ename[GPT_ENTRY_NAME_LEN + 1];

			if (ent->first_lba == 0 && ent->last_lba == 0)
				continue;

			utf16_to_ascii(ent->name, ename, GPT_ENTRY_NAME_LEN);
			if (strcmp(ename, name) == 0) {
				out->first_lba = ent->first_lba;
				out->last_lba = ent->last_lba;
				byte_copy(out->name, ename, sizeof(ename));
				return 0;
			}
		}
	}
	return -5;
}
