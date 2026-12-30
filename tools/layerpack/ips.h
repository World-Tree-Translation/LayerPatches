/* SPDX-License-Identifier: MIT */
/* IPS patches (code.ips): what Luma3DS applies on top of code.bps. */
#pragma once

#include "util.h"

/* Called for each range of bytes that a patch writes. */
typedef void (*ips_range_fn)(void *ctx, u32 off, u32 len);

/* Dies if the patch is damaged; `what` names it in the message. */
void ips_each(const struct buf *ips, const char *what, ips_range_fn fn,
	      void *ctx);
/* Size of the result for a source of `len` bytes. */
size_t ips_result_len(const struct buf *ips, const char *what, size_t len);
struct buf ips_apply(const struct buf *src, const struct buf *ips,
		     const char *what);
struct buf ips_diff(const struct buf *src, const struct buf *dst);
