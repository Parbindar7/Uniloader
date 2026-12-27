/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LIB_GPT_H
#define _LIB_GPT_H

#include <stdint.h>

#define GPT_HEADER_SIG 0x5452415020494645ULL /* "EFI PART" */
#define GPT_ENTRY_NAME_LEN 36

typedef int (*gpt_block_read_fn)(void *ctx, uint64_t lba, uint32_t count, void *buf);

struct gpt_partition {
	uint64_t first_lba;
	uint64_t last_lba;
	char name[GPT_ENTRY_NAME_LEN + 1];
};

/* Finds a partition by ASCII name using a 4K-sector-capable block_read callback */
int gpt_find_partition(gpt_block_read_fn read_fn, void *ctx, uint32_t lba_size,
		       const char *name, struct gpt_partition *out);

#endif
