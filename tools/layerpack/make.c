// SPDX-License-Identifier: MIT
/* layerpack make: a folder of modified files becomes a package. */
#include "commands.h"
#include "ips.h"
#include "package.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* First Luma3DS that loads a code.ips which makes the code larger. */
#define LUMA_LARGER_CODE "13.5"
#define TITLES "luma/titles"

struct maker {
	struct game *game;
	struct package *base; /* NULL: the game itself */
	char dir[PATH_LEN];
	u64 title_id;
	struct zip_writer *zip;
	struct json *manifest;
	size_t patched, whole, same;
	bool code_ips, code_bps, larger_code;
};

/* ----------------------------------------------------- source folder */

static bool is_title_name(const char *s)
{
	size_t n = 0;

	while (isxdigit((unsigned char)s[n]))
		n++;
	return n == 16 && (!s[n] || s[n] == '/');
}

static bool looks_like_title(const char *dir)
{
	static const char *const names[] = { "romfs", "code.ips", "code.bps",
					     "code.bin" };
	char path[PATH_LEN];

	for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
		path_fmt(path, "%s/%s", dir, names[i]);
		if (is_file(path) || is_folder(path))
			return true;
	}
	return false;
}

/*
 * Accepts the title folder itself, or a folder that holds
 * luma/titles/<title id>, which is how such patches are distributed.
 */
static void find_title_folder(struct maker *m, const char *from)
{
	char titles[PATH_LEN], found[PATH_LEN] = "";
	struct file_list l;
	const char *last;

	if (!is_folder(from))
		die("%s is not a folder", from);
	path_fmt(titles, "%s/%s", from, TITLES);
	if (looks_like_title(from)) {
		path_fmt(m->dir, "%s", from);
	} else if (is_folder(titles)) {
		l = list_files(titles);
		for (size_t i = 0; i < l.n; i++) {
			if (!is_title_name(l.path[i]))
				continue;
			if (found[0] && strncasecmp(found, l.path[i], 16))
				die("%s holds several titles: give the folder of one of them",
				    titles);
			path_fmt(found, "%.16s", l.path[i]);
		}
		file_list_free(&l);
		if (!found[0])
			die("%s holds no title", titles);
		path_fmt(m->dir, "%s/%s", titles, found);
	} else {
		die("%s has neither a romfs folder, nor code.ips, nor %s", from,
		    TITLES);
	}
	last = strrchr(m->dir, '/');
	last = last ? last + 1 : m->dir;
	if (!m->title_id && is_title_name(last) && !last[16])
		m->title_id = strtoull(last, NULL, 16);
}

/* --------------------------------------------------------------- romfs */

/*
 * The file as it is without this patch: the one of the base if it has it,
 * otherwise the one of the game. False if there is none.
 */
static bool current_file(struct maker *m, const char *target, struct buf *out,
			 bool *from_base)
{
	*from_base = m->base && package_find(m->base, target) >= 0;
	if (*from_base) {
		*out = package_file(m->base, target, m->game, NULL);
		return true;
	}
	return game_file(m->game, target + strlen("romfs/"), out);
}

/*
 * PACA archives are compared unpacked: comparing compressed data would store
 * most of the file. False if the console could not rebuild `dst` exactly.
 */
static bool unpack_both(struct buf *src, struct buf *dst, struct json *meta,
			const char *target)
{
	struct json *how;
	struct buf s, d;
	long k;

	if (!is_paca(src) || !is_paca(dst))
		return !is_paca(dst);
	s = paca_unpack(src, target);
	d = paca_unpack(dst, target);
	k = -1;
	if (s.len <= PACA_MAX_SIZE && d.len <= PACA_MAX_SIZE)
		k = paca_find_k(d.data, d.len, dst->data, dst->len);
	if (k < 0) {
		buf_free(&s);
		buf_free(&d);
		return false;
	}
	how = json_new(JSON_OBJECT, NULL);
	json_set_u32(how, "paca", (u32)k);
	json_set_str(meta, "src", "paca");
	json_set(meta, "dst", how);
	buf_free(src);
	buf_free(dst);
	*src = s;
	*dst = d;
	return true;
}

/* The differences between both files; no data if storing `dst` is better. */
static struct buf make_patch(const struct maker *m, struct buf *src,
			     const struct buf *dst, bool from_base,
			     const char *target)
{
	struct json *meta = json_new(JSON_OBJECT, NULL);
	struct buf d = { xmalloc(dst->len), dst->len }, patch = { 0 };

	memcpy(d.data, dst->data, dst->len);
	if (from_base)
		json_set_str(meta, "from", m->base->id);
	if (unpack_both(src, &d, meta, target) && src->len <= BPS_MAX_SIZE &&
	    d.len <= BPS_MAX_SIZE) {
		if (meta->child) {
			json_set_u32(meta, "size", (u32)dst->len);
			json_set_u32(meta, "crc", buf_crc(dst));
		}
		patch = bps_make(src, &d, meta->child ? meta : NULL);
		/* nothing in common: the whole file is simpler and as small */
		if (patch.len > dst->len / 10 * 9)
			buf_free(&patch);
	}
	buf_free(&d);
	json_free(meta);
	return patch;
}

static void add_romfs(struct maker *m, const char *target, struct buf *dst)
{
	struct buf src = { 0 }, patch = { 0 };
	char name[PATH_LEN];
	bool from_base;

	if (!lp_path_ok(target))
		die("%s: LayerPatches refuses this file name", target);
	if (strlen(target) > 4 &&
	    !strcasecmp(target + strlen(target) - 4, ".bps"))
		die("%s: files of the game named .bps are not supported",
		    target);
	if (current_file(m, target, &src, &from_base)) {
		if (buf_equal(&src, dst)) {
			m->same++;
			goto out;
		}
		patch = make_patch(m, &src, dst, from_base, target);
	}
	if (patch.data) {
		path_fmt(name, "%s.bps", target);
		zip_add(m->zip, name, &patch);
		m->patched++;
	} else {
		zip_add(m->zip, target, dst);
		m->whole++;
	}
out:
	buf_free(&src);
	buf_free(&patch);
}

/* ---------------------------------------------------------------- code */

static void add_code_ips(struct maker *m, const struct buf *ips)
{
	struct buf code = m->base ? package_code(m->base, m->game) :
				    *game_code(m->game);

	m->larger_code = ips_result_len(ips, "code.ips", code.len) > code.len;
	m->code_ips = true;
	zip_add(m->zip, "code.ips", ips);
	if (m->base)
		buf_free(&code);
}

static void add_code_bps(struct maker *m, const struct buf *bps)
{
	const u8 *meta;
	struct buf out;
	size_t n;

	if (m->base)
		die("code.bps cannot be combined with the one of %s: give code.ips, or the complete modified code as code.bin",
		    m->base->id);
	out = bps_use(game_code(m->game), bps, "code.bps");
	if (bps_metadata(bps->data, bps->len, &meta, &n) != BPS_OK || n)
		die("code.bps has metadata: Luma3DS would refuse it");
	buf_free(&out);
	m->code_bps = true;
	zip_add(m->zip, "code.bps", bps);
}

/* A complete code is the game's: only its differences are stored. */
static void add_code_bin(struct maker *m, const struct buf *bin)
{
	struct buf code, patch;

	if (!m->base) {
		patch = bps_make(game_code(m->game), bin, NULL);
		add_code_bps(m, &patch);
		buf_free(&patch);
		return;
	}
	code = package_code(m->base, m->game);
	if (buf_equal(&code, bin)) {
		m->same++;
	} else {
		patch = ips_diff(&code, bin);
		add_code_ips(m, &patch);
		buf_free(&patch);
	}
	buf_free(&code);
}

/* ------------------------------------------------------------- package */

static void add_file(struct maker *m, const char *rel)
{
	char path[PATH_LEN];
	struct buf b;

	path_fmt(path, "%s/%s", m->dir, rel);
	b = read_file(path);
	if (!strncmp(rel, "romfs/", 6))
		add_romfs(m, rel, &b);
	else if (!strcmp(rel, "code.ips"))
		add_code_ips(m, &b);
	else if (!strcmp(rel, "code.bps"))
		add_code_bps(m, &b);
	else if (!strcmp(rel, "code.bin"))
		add_code_bin(m, &b);
	else if (!strcmp(rel, "exheader.bin") || !strcmp(rel, "locale.txt"))
		zip_add(m->zip, rel, &b);
	else
		warn("%s is left out: Luma3DS does not read it, or this tool does not handle it",
		     rel);
	buf_free(&b);
}

/* Shown by the application, never installed. */
static void add_extras(struct maker *m, const char *from)
{
	static const char *const names[] = { "README.md", "README.txt",
					     "LICENSE", "LICENSE.txt",
					     "logo.png" };
	char path[PATH_LEN];

	if (!strcmp(from, m->dir))
		return;
	for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
		struct buf b;

		path_fmt(path, "%s/%s", from, names[i]);
		if (!is_file(path))
			continue;
		b = read_file(path);
		zip_add(m->zip, names[i], &b);
		buf_free(&b);
	}
}

static struct json *make_requires(struct maker *m)
{
	struct json *req = json_new(JSON_OBJECT, NULL);
	struct json *versions = json_new(JSON_ARRAY, NULL);
	struct json *v = json_new(JSON_OBJECT, NULL);

	if (!m->base->version[0])
		die("%s has no version: an add-on must name the version it needs",
		    m->base->id);
	json_set_str(v, "version", m->base->version);
	if (m->code_ips) {
		struct buf code = package_code(m->base, m->game);

		json_set_u32(v, "code_crc", buf_crc(&code));
		buf_free(&code);
	}
	json_append(versions, v);
	json_set_str(req, "id", m->base->id);
	json_set(req, "versions", versions);
	return req;
}

static void set_optional(struct json *j, const char *key, const char *value)
{
	if (value && *value)
		json_set_str(j, key, value);
}

static void add_manifest(struct maker *m, const struct options *o)
{
	struct json *j = json_new(JSON_OBJECT, NULL);
	bool format2 = m->base || m->larger_code;
	char tid[17];
	struct buf b;

	snprintf(tid, sizeof(tid), "%016llX", (unsigned long long)m->title_id);
	json_set_u32(j, "format", format2 ? FORMAT_ADDON : FORMAT_PLAIN);
	json_set_str(j, "title_id", tid);
	json_set_str(j, "id", o->id);
	json_set_str(j, "name", o->name);
	set_optional(j, "version", o->version);
	set_optional(j, "author", o->author);
	set_optional(j, "description", o->description);
	if (m->base)
		json_set(j, "requires", make_requires(m));
	if (m->larger_code)
		json_set_str(j, "min_luma", LUMA_LARGER_CODE);
	b = json_print(j, 0);
	zip_add(m->zip, MANIFEST, &b);
	buf_free(&b);
	json_free(j);
}

static void check_id(const char *id)
{
	size_t n = strspn(id, "abcdefghijklmnopqrstuvwxyz0123456789._-");

	if (!n || id[n] || n > 63)
		die("the id \"%s\" is not valid: use a-z, 0-9, dot, dash and underscore only",
		    id);
}

static void open_inputs(struct maker *m, const struct options *o)
{
	m->game = game_open(o->game);
	m->title_id = game_title_id(m->game);
	if (o->title_id) {
		if (!is_title_name(o->title_id) || o->title_id[16])
			die("--title-id must have 16 hexadecimal digits");
		m->title_id = strtoull(o->title_id, NULL, 16);
	}
	if (!o->base)
		return;
	m->base = package_open(o->base);
	if (m->base->requires)
		die("%s is itself an add-on: it cannot be a base", m->base->id);
	if (!strcmp(m->base->id, o->id))
		die("the id \"%s\" is the one of the base: choose another one",
		    o->id);
	if (m->title_id && m->title_id != m->base->title_id)
		die("the game and %s are not the same title", m->base->id);
	m->title_id = m->base->title_id;
}

int cmd_make(const struct options *o)
{
	struct maker m = { 0 };
	struct package *result;
	struct file_list l;

	check_id(o->id);
	open_inputs(&m, o);
	find_title_folder(&m, o->from);
	if (!m.title_id)
		die("unknown title: give --title-id");
	l = list_files(m.dir);
	m.zip = zip_create(o->output);
	for (size_t i = 0; i < l.n; i++) {
		if (i && !(i % 500))
			printf("  %zu/%zu files\n", i, l.n);
		add_file(&m, l.path[i]);
	}
	if (m.code_ips + m.code_bps > 1)
		die("the folder has both code.ips and code.bps: keep one");
	if (!m.patched && !m.whole && !m.code_ips && !m.code_bps)
		die("nothing differs from %s",
		    m.base ? m.base->id : "the game");
	add_extras(&m, o->from);
	add_manifest(&m, o);
	zip_finish(m.zip);
	printf("%zu files stored as differences, %zu whole, %zu left out because they are unchanged\n",
	       m.patched, m.whole, m.same);
	result = package_open(o->output);
	package_verify(result, m.game, m.base, m.dir);
	package_close(result);
	printf("Written: %s\n", o->output);
	file_list_free(&l);
	package_close(m.base);
	game_close(m.game);
	return 0;
}

int cmd_check(const struct options *o)
{
	struct package *p = package_open(o->input);
	struct package *base = o->base ? package_open(o->base) : NULL;
	struct game *g = game_open(o->game);

	package_verify(p, g, base, NULL);
	package_close(p);
	package_close(base);
	game_close(g);
	return 0;
}
