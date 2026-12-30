// SPDX-License-Identifier: MIT
#include "game.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* Offsets from 3dbrew.org: CIA, NCSD, NCCH, ExeFS, RomFS. */
#define MEDIA_UNIT 0x200u
#define CIA_HEADER_LEN 0x2020u
#define NCSD_MAGIC 0x4453434Eu
#define NCCH_MAGIC 0x4843434Eu
#define IVFC_MAGIC 0x43465649u
#define NCCH_LEN 0x200
#define NCCH_NO_CRYPTO 0x04
#define EXEFS_FILES 10
#define NONE 0xFFFFFFFFu
#define DIR_META_LEN 0x18
#define FILE_META_LEN 0x20
#define MAX_META (64u * 1024 * 1024)

struct game {
	char path[PATH_LEN];
	bool folder;
	char romfs[PATH_LEN]; /* folder */
	FILE *f; /* image */
	u64 title_id;
	u64 exefs, level3, data; /* absolute offsets; 0: absent */
	struct buf dirs, files; /* RomFS metadata tables */
	struct buf code;
};

/* -------------------------------------------------------------- folder */

static void open_folder(struct game *g)
{
	path_fmt(g->romfs, "%s/romfs", g->path);
	if (!is_folder(g->romfs))
		die("%s has no romfs folder: give the folder that contains romfs and exefs",
		    g->path);
	g->folder = true;
}

static struct buf folder_code(const struct game *g)
{
	static const char *const names[] = { "code.bin", "exefs/code.bin",
					     "exefs/.code", ".code" };
	char path[PATH_LEN];

	for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
		path_fmt(path, "%s/%s", g->path, names[i]);
		if (is_file(path))
			return read_file(path);
	}
	die("no code.bin in %s, nor in its exefs folder", g->path);
}

/* --------------------------------------------------------------- image */

static u32 align64(u32 n)
{
	return (n + 63) & ~63u;
}

/* Offset of the game itself (first NCCH) in a .cia, .3ds or .cxi. */
static u64 find_ncch(const struct game *g)
{
	u8 h[NCCH_LEN];

	read_at(g->f, 0, h, sizeof(h), g->path);
	if (le32(h + 0x100) == NCCH_MAGIC)
		return 0;
	if (le32(h + 0x100) == NCSD_MAGIC)
		return (u64)le32(h + 0x120) * MEDIA_UNIT;
	if (le32(h) == CIA_HEADER_LEN)
		return (u64)align64(CIA_HEADER_LEN) + align64(le32(h + 0x08)) +
		       align64(le32(h + 0x0C)) + align64(le32(h + 0x10));
	die("%s is not a .cia, .3ds or .cxi file", g->path);
}

static struct buf read_table(struct game *g, const u8 *h)
{
	struct buf b = { NULL, le32(h + 4) };

	if (b.len > MAX_META)
		die("%s: damaged RomFS", g->path);
	b.data = xmalloc(b.len);
	read_at(g->f, g->level3 + le32(h), b.data, b.len, g->path);
	return b;
}

static void open_romfs(struct game *g, u64 romfs)
{
	u8 h[0x60];
	u64 block;

	read_at(g->f, romfs, h, sizeof(h), g->path);
	if (le32(h) != IVFC_MAGIC || le32(h + 0x4C) > 24)
		die("%s: RomFS not found; the game must be decrypted", g->path);
	/* the file tree follows the header and the master hash */
	block = 1ull << le32(h + 0x4C);
	g->level3 =
		romfs + ((0x60 + le32(h + 0x08) + block - 1) & ~(block - 1));
	read_at(g->f, g->level3, h, 0x28, g->path);
	g->dirs = read_table(g, h + 0x0C);
	g->files = read_table(g, h + 0x1C);
	g->data = g->level3 + le32(h + 0x24);
}

static void open_image(struct game *g)
{
	u8 h[NCCH_LEN];
	u64 ncch;

	g->f = fopen(g->path, "rb");
	if (!g->f)
		die("cannot open %s: %s", g->path, strerror(errno));
	ncch = find_ncch(g);
	read_at(g->f, ncch, h, sizeof(h), g->path);
	if (le32(h + 0x100) != NCCH_MAGIC || !(h[0x18F] & NCCH_NO_CRYPTO))
		die("%s is encrypted: decrypt it first (GodMode9 does it on the console)",
		    g->path);
	g->title_id = le64(h + 0x118);
	g->exefs = ncch + (u64)le32(h + 0x1A0) * MEDIA_UNIT;
	if (!le32(h + 0x1B4))
		die("%s has no RomFS", g->path);
	open_romfs(g, ncch + (u64)le32(h + 0x1B0) * MEDIA_UNIT);
}

static struct buf image_code(const struct game *g)
{
	u8 h[EXEFS_FILES * 16];

	read_at(g->f, g->exefs, h, sizeof(h), g->path);
	for (int i = 0; i < EXEFS_FILES; i++) {
		const u8 *e = h + 16 * i;
		struct buf b;

		if (memcmp(e, ".code\0\0", 8))
			continue;
		b.len = le32(e + 12);
		b.data = xmalloc(b.len);
		read_at(g->f, g->exefs + MEDIA_UNIT + le32(e + 8), b.data,
			b.len, g->path);
		return b;
	}
	die("%s has no code", g->path);
}

/* Compares a UTF-16 name of the RomFS with one component of a path. */
static bool same_name(const u8 *name, u32 bytes, const char *s, size_t n)
{
	if (bytes != 2 * n)
		return false;
	for (size_t i = 0; i < n; i++)
		if (le16(name + 2 * i) != (unsigned char)s[i])
			return false;
	return true;
}

/*
 * Walks a list of siblings in a metadata table. `head` is the length of a
 * record without its name; the length of the name is just before it.
 */
static const u8 *find_sibling(const struct game *g, const struct buf *t,
			      u32 off, u32 head, const char *s, size_t n)
{
	for (size_t steps = 0; off != NONE; steps++) {
		const u8 *r = t->data + off;
		u32 bytes;

		if ((u64)off + head > t->len || steps > t->len / head)
			die("%s: damaged RomFS", g->path);
		bytes = le32(r + head - 4);
		if (bytes > t->len - off - head)
			die("%s: damaged RomFS", g->path);
		if (same_name(r + head, bytes, s, n))
			return r;
		off = le32(r + 4);
	}
	return NULL;
}

static bool image_file(struct game *g, const char *path, struct buf *out)
{
	const u8 *dir = g->dirs.data, *file;
	const char *slash;

	if (g->dirs.len < DIR_META_LEN)
		die("%s: damaged RomFS", g->path);
	while ((slash = strchr(path, '/'))) {
		dir = find_sibling(g, &g->dirs, le32(dir + 8), DIR_META_LEN,
				   path, (size_t)(slash - path));
		if (!dir)
			return false;
		path = slash + 1;
	}
	file = find_sibling(g, &g->files, le32(dir + 12), FILE_META_LEN, path,
			    strlen(path));
	if (!file)
		return false;
	if (le64(file + 16) > MAX_TOTAL_SIZE)
		die("%s: damaged RomFS", g->path);
	out->len = (size_t)le64(file + 16);
	out->data = xmalloc(out->len);
	read_at(g->f, g->data + le64(file + 8), out->data, out->len, g->path);
	return true;
}

/* -------------------------------------------------------------- common */

struct game *game_open(const char *path)
{
	struct game *g = xmalloc(sizeof(*g));

	memset(g, 0, sizeof(*g));
	path_fmt(g->path, "%s", path);
	if (is_folder(path))
		open_folder(g);
	else
		open_image(g);
	return g;
}

void game_close(struct game *g)
{
	if (!g)
		return;
	if (g->f)
		fclose(g->f);
	buf_free(&g->dirs);
	buf_free(&g->files);
	buf_free(&g->code);
	free(g);
}

u64 game_title_id(const struct game *g)
{
	return g->title_id;
}

bool game_file(struct game *g, const char *path, struct buf *out)
{
	char full[PATH_LEN];

	if (!g->folder)
		return image_file(g, path, out);
	path_fmt(full, "%s/%s", g->romfs, path);
	if (!is_file(full))
		return false;
	*out = read_file(full);
	return true;
}

const struct buf *game_code(struct game *g)
{
	size_t len;

	if (g->code.data)
		return &g->code;
	g->code = g->folder ? folder_code(g) : image_code(g);
	switch (code_decompress_buf(&g->code.data, g->code.len, &len)) {
	case CD_OK:
		g->code.len = len;
		break;
	case CD_NOT_BLZ: /* already decompressed */
		break;
	case CD_MEMORY:
		die("out of memory (code of the game)");
	}
	return &g->code;
}
