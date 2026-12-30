// SPDX-License-Identifier: MIT
#include "zip.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zlib.h>

#define LOCAL_SIG 0x04034B50u
#define CENTRAL_SIG 0x02014B50u
#define END_SIG 0x06054B50u
#define LOCAL_LEN 30
#define CENTRAL_LEN 46
#define END_LEN 22
#define METHOD_STORE 0
#define METHOD_DEFLATE 8
#define FLAG_ENCRYPTED 1
#define ZIP_VERSION 20
/* 1980-01-01 00:00: the same input gives the same file */
#define DOS_DATE 0x0021
#define MAX_COMMENT 0xFFFF

struct zip_writer {
	char path[PATH_LEN], tmp[PATH_LEN];
	FILE *f;
	u64 pos, total;
	struct zip_entry *e;
	size_t n;
};

/* ------------------------------------------------------------- reading */

static u64 find_end(FILE *f, u64 size, const char *path)
{
	size_t n = size < END_LEN + MAX_COMMENT ? (size_t)size :
						  END_LEN + MAX_COMMENT;
	u8 *tail = xmalloc(n);

	read_at(f, size - n, tail, n, path);
	for (size_t i = n < END_LEN ? 0 : n - END_LEN + 1; i-- > 0;)
		if (le32(tail + i) == END_SIG) {
			free(tail);
			return size - n + i;
		}
	die("%s is not a .zip file", path);
}

static size_t read_central(struct zip_entry *e, const u8 *p, size_t left,
			   const char *path)
{
	size_t name_len, len;

	if (left < CENTRAL_LEN || le32(p) != CENTRAL_SIG)
		die("%s: damaged .zip (central directory)", path);
	name_len = le16(p + 28);
	len = CENTRAL_LEN + name_len + le16(p + 30) + le16(p + 32);
	if (len > left)
		die("%s: damaged .zip (central directory)", path);
	e->name = xmalloc(name_len + 1);
	memcpy(e->name, p + CENTRAL_LEN, name_len);
	e->name[name_len] = 0;
	e->method = le16(p + 10);
	e->crc = le32(p + 16);
	e->packed = le32(p + 20);
	e->size = le32(p + 24);
	e->header = le32(p + 42);
	if (le16(p + 8) & FLAG_ENCRYPTED)
		die("%s: %s is encrypted", path, e->name);
	if (e->method != METHOD_STORE && e->method != METHOD_DEFLATE)
		die("%s: %s uses an unsupported compression", path, e->name);
	return len;
}

struct zip *zip_open(const char *path)
{
	struct zip *z = xmalloc(sizeof(*z));
	u8 end[END_LEN], *dir;
	size_t len, off = 0;
	off_t size;

	memset(z, 0, sizeof(*z));
	path_fmt(z->path, "%s", path);
	z->f = fopen(path, "rb");
	if (!z->f)
		die("cannot open %s: %s", path, strerror(errno));
	if (fseeko(z->f, 0, SEEK_END) || (size = ftello(z->f)) < END_LEN)
		die("%s is not a .zip file", path);
	read_at(z->f, find_end(z->f, (u64)size, path), end, END_LEN, path);
	z->n = le16(end + 10);
	len = le32(end + 12);
	if (len > (u64)size)
		die("%s: damaged .zip (size of the directory)", path);
	dir = xmalloc(len);
	read_at(z->f, le32(end + 16), dir, len, path);
	z->e = xmalloc(z->n * sizeof(*z->e));
	for (size_t i = 0; i < z->n; i++)
		off += read_central(&z->e[i], dir + off, len - off, path);
	free(dir);
	return z;
}

void zip_close(struct zip *z)
{
	if (!z)
		return;
	for (size_t i = 0; i < z->n; i++)
		free(z->e[i].name);
	free(z->e);
	fclose(z->f);
	free(z);
}

long zip_find(const struct zip *z, const char *name)
{
	for (size_t i = 0; i < z->n; i++)
		if (!strcasecmp(z->e[i].name, name))
			return (long)i;
	return -1;
}

static struct buf read_packed(const struct zip *z, const struct zip_entry *e)
{
	struct buf b = { xmalloc(e->packed), e->packed };
	u8 h[LOCAL_LEN];

	read_at(z->f, e->header, h, LOCAL_LEN, z->path);
	if (le32(h) != LOCAL_SIG)
		die("%s: damaged .zip (%s)", z->path, e->name);
	read_at(z->f, (u64)e->header + LOCAL_LEN + le16(h + 26) + le16(h + 28),
		b.data, b.len, z->path);
	return b;
}

static struct buf inflate_buf(const struct buf *in, size_t size)
{
	struct buf out = { xmalloc(size), size };
	z_stream s = { 0 };
	bool ok;

	s.next_in = in->data;
	s.avail_in = (uInt)in->len;
	s.next_out = out.data;
	s.avail_out = (uInt)size;
	if (inflateInit2(&s, -MAX_WBITS) != Z_OK)
		die("zlib: %s", s.msg ? s.msg : "inflateInit2");
	ok = inflate(&s, Z_FINISH) == Z_STREAM_END && s.total_out == size;
	inflateEnd(&s);
	if (!ok)
		buf_free(&out);
	return out;
}

struct buf zip_read(const struct zip *z, size_t i)
{
	const struct zip_entry *e = &z->e[i];
	struct buf b = read_packed(z, e);

	if (e->method == METHOD_DEFLATE) {
		struct buf out = inflate_buf(&b, e->size);

		buf_free(&b);
		b = out;
	}
	if (!b.data || b.len != e->size || buf_crc(&b) != e->crc)
		die("%s: %s is damaged", z->path, e->name);
	return b;
}

/* ------------------------------------------------------------- writing */

static void put16(u8 *p, u32 v)
{
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
}

static void put32(u8 *p, u32 v)
{
	put16(p, v);
	put16(p + 2, v >> 16);
}

static void emit(struct zip_writer *w, const void *p, size_t n)
{
	if (fwrite(p, 1, n, w->f) != n)
		die("cannot write %s: %s", w->tmp, strerror(errno));
	w->pos += n;
}

struct zip_writer *zip_create(const char *path)
{
	struct zip_writer *w = xmalloc(sizeof(*w));

	memset(w, 0, sizeof(*w));
	path_fmt(w->path, "%s", path);
	path_fmt(w->tmp, "%s.tmp", path);
	make_parents(w->path);
	w->f = fopen(w->tmp, "wb");
	if (!w->f)
		die("cannot create %s: %s", w->tmp, strerror(errno));
	set_unfinished(w->f, w->tmp);
	return w;
}

/* The 26 bytes that local and central headers share, from the version on. */
static void put_common(u8 *p, const struct zip_entry *e)
{
	memset(p, 0, 26);
	put16(p, ZIP_VERSION);
	put16(p + 4, e->method);
	put16(p + 8, DOS_DATE);
	put32(p + 10, e->crc);
	put32(p + 14, e->packed);
	put32(p + 18, e->size);
	put16(p + 22, (u32)strlen(e->name));
}

static void add_packed(struct zip_writer *w, struct zip_entry e, const void *p)
{
	u8 h[LOCAL_LEN];

	if (w->pos + e.packed > 0xF0000000ull)
		die("the package would be larger than 4 GB");
	w->total += e.size;
	if (w->total > MAX_TOTAL_SIZE)
		die("the package would be larger than 2 GB once unpacked, which LayerPatches refuses");
	if (w->n + 1 >= MAX_ZIP_ENTRIES)
		die("more than %u files, which LayerPatches refuses",
		    MAX_ZIP_ENTRIES);
	e.name = xstrdup(e.name);
	e.header = (u32)w->pos;
	put32(h, LOCAL_SIG);
	put_common(h + 4, &e);
	emit(w, h, LOCAL_LEN);
	emit(w, e.name, strlen(e.name));
	emit(w, p, e.packed);
	w->e = xrealloc(w->e, (w->n + 1) * sizeof(*w->e));
	w->e[w->n++] = e;
}

void zip_add(struct zip_writer *w, const char *name, const struct buf *b)
{
	struct zip_entry e = { .name = (char *)name, .method = METHOD_STORE };
	z_stream s = { 0 };
	uLong bound;
	u8 *out;

	if (b->len > MAX_TOTAL_SIZE)
		die("%s is too large", name);
	e.crc = buf_crc(b);
	e.size = e.packed = (u32)b->len;
	if (deflateInit2(&s, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
			 Z_DEFAULT_STRATEGY) != Z_OK)
		die("zlib: %s", s.msg ? s.msg : "deflateInit2");
	bound = deflateBound(&s, (uLong)b->len);
	out = xmalloc(bound);
	s.next_in = b->data;
	s.avail_in = (uInt)b->len;
	s.next_out = out;
	s.avail_out = (uInt)bound;
	if (deflate(&s, Z_FINISH) != Z_STREAM_END)
		die("zlib: cannot compress %s", name);
	if (s.total_out < b->len) {
		e.method = METHOD_DEFLATE;
		e.packed = (u32)s.total_out;
	}
	deflateEnd(&s);
	add_packed(w, e, e.method == METHOD_DEFLATE ? out : b->data);
	free(out);
}

void zip_copy(struct zip_writer *w, const struct zip *z, size_t i)
{
	struct buf b = read_packed(z, &z->e[i]);

	add_packed(w, z->e[i], b.data);
	buf_free(&b);
}

void zip_finish(struct zip_writer *w)
{
	u32 start = (u32)w->pos;
	u8 h[CENTRAL_LEN], end[END_LEN] = { 0 };

	for (size_t i = 0; i < w->n; i++) {
		memset(h, 0, sizeof(h));
		put32(h, CENTRAL_SIG);
		put16(h + 4, ZIP_VERSION);
		put_common(h + 6, &w->e[i]);
		put32(h + 42, w->e[i].header);
		emit(w, h, CENTRAL_LEN);
		emit(w, w->e[i].name, strlen(w->e[i].name));
		free(w->e[i].name);
	}
	put32(end, END_SIG);
	put16(end + 8, (u32)w->n);
	put16(end + 10, (u32)w->n);
	put32(end + 12, (u32)w->pos - start);
	put32(end + 16, start);
	emit(w, end, END_LEN);
	set_unfinished(NULL, "");
	if (fclose(w->f))
		die("cannot write %s: %s", w->tmp, strerror(errno));
	remove(w->path); /* rename() does not overwrite on Windows */
	if (rename(w->tmp, w->path))
		die("cannot rename %s: %s", w->tmp, strerror(errno));
	free(w->e);
	free(w);
}
