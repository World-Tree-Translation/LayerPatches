// SPDX-License-Identifier: MIT
#include "ips.h"

#include <string.h>

#define MAGIC_LEN 5
#define EOF_LEN 3
/* A record at this offset would read as the "EOF" that ends the patch. */
#define EOF_OFFSET 0x454F46u
#define MAX_OFFSET 0xFFFFFFu
#define MAX_RECORD 0xFFFFu
/* Cheaper to store a few equal bytes than to open a new record. */
#define RECORD_COST 5

struct record {
	u32 off, len;
	const u8 *data;
	bool repeat; /* `len` times data[0] */
};

static u32 be(const u8 *p, int n)
{
	u32 v = 0;

	while (n--)
		v = v << 8 | *p++;
	return v;
}

/* False at the end of the patch. `pos` starts at 0. */
static bool next_record(const struct buf *ips, size_t *pos, struct record *r,
			const char *what)
{
	const u8 *p;
	size_t left;

	if (!*pos) {
		if (ips->len < MAGIC_LEN + EOF_LEN ||
		    memcmp(ips->data, "PATCH", MAGIC_LEN))
			die("%s is not an IPS patch", what);
		*pos = MAGIC_LEN;
	}
	p = ips->data + *pos;
	left = ips->len - *pos;
	if (left == EOF_LEN && !memcmp(p, "EOF", EOF_LEN))
		return false;
	if (left < 5)
		die("%s: damaged IPS patch", what);
	r->off = be(p, 3);
	r->len = be(p + 3, 2);
	r->repeat = !r->len;
	r->data = p + 5;
	if (r->repeat) {
		if (left < 8)
			die("%s: damaged IPS patch", what);
		r->len = be(p + 5, 2);
		r->data = p + 7;
	}
	if (!r->repeat && r->len > left - 5)
		die("%s: damaged IPS patch", what);
	*pos += r->repeat ? 8 : 5 + r->len;
	return true;
}

void ips_each(const struct buf *ips, const char *what, ips_range_fn fn,
	      void *ctx)
{
	struct record r;
	size_t pos = 0;

	while (next_record(ips, &pos, &r, what))
		fn(ctx, r.off, r.len);
}

static void track_end(void *ctx, u32 off, u32 len)
{
	size_t *end = ctx;

	if ((size_t)off + len > *end)
		*end = (size_t)off + len;
}

size_t ips_result_len(const struct buf *ips, const char *what, size_t len)
{
	ips_each(ips, what, track_end, &len);
	return len;
}

struct buf ips_apply(const struct buf *src, const struct buf *ips,
		     const char *what)
{
	struct buf out;
	struct record r;
	size_t pos = 0;

	out.len = ips_result_len(ips, what, src->len);
	out.data = xmalloc(out.len);
	memcpy(out.data, src->data, src->len);
	memset(out.data + src->len, 0, out.len - src->len);
	while (next_record(ips, &pos, &r, what)) {
		if (r.repeat)
			memset(out.data + r.off, *r.data, r.len);
		else
			memcpy(out.data + r.off, r.data, r.len);
	}
	return out;
}

static void append(struct buf *b, const void *p, size_t n)
{
	b->data = xrealloc(b->data, b->len + n);
	memcpy(b->data + b->len, p, n);
	b->len += n;
}

static bool differs(const struct buf *src, const struct buf *dst, size_t i)
{
	return i >= src->len || src->data[i] != dst->data[i];
}

/* End of the record that starts at `i`: stops at a long run of equal bytes. */
static size_t record_end(const struct buf *src, const struct buf *dst, size_t i)
{
	size_t end = i + 1;

	for (size_t k = end; k < dst->len && k - i < MAX_RECORD; k++) {
		if (differs(src, dst, k))
			end = k + 1;
		else if (k - end >= RECORD_COST)
			break;
	}
	return end;
}

struct buf ips_diff(const struct buf *src, const struct buf *dst)
{
	struct buf out = { 0 };
	size_t i = 0;

	if (dst->len < src->len)
		die("the new code is shorter than the original one (%zu bytes instead of %zu)",
		    dst->len, src->len);
	if (dst->len > MAX_OFFSET)
		die("the new code is too large for code.ips");
	append(&out, "PATCH", MAGIC_LEN);
	while (i < dst->len) {
		size_t start = i, n;
		u8 h[5];

		if (!differs(src, dst, i)) {
			i++;
			continue;
		}
		if (start == EOF_OFFSET)
			start--;
		n = record_end(src, dst, i) - start;
		if (n > MAX_RECORD)
			n = MAX_RECORD;
		h[0] = (u8)(start >> 16);
		h[1] = (u8)(start >> 8);
		h[2] = (u8)start;
		h[3] = (u8)(n >> 8);
		h[4] = (u8)n;
		append(&out, h, sizeof(h));
		append(&out, dst->data + start, n);
		i = start + n;
	}
	append(&out, "EOF", EOF_LEN);
	return out;
}
