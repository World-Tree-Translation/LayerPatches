// SPDX-License-Identifier: MIT
#include "package.h"

#include "lp_tools.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define ROMFS "romfs/"
#define BPS_FOOTER_LEN 12
#define ID_LEN 64

/* ----------------------------------------------------------- BPS, PACA */

struct buf bps_make(const struct buf *src, const struct buf *dst,
		    const struct json *meta)
{
	struct buf m = { 0 }, out;
	struct lp_diff_stats st;
	u8 *both = xmalloc(src->len + dst->len);
	int r;

	if (meta)
		m = json_print(meta, -1);
	/* lp_bps_diff() wants the target first, then the source */
	memcpy(both, dst->data, dst->len);
	memcpy(both + dst->len, src->data, src->len);
	r = lp_bps_diff(both, dst->len, src->len, m.data, m.len, &out.data,
			&out.len, &st);
	if (r)
		die("cannot compare the files: %s",
		    r == 1 ? "too large" : "out of memory");
	free(both);
	buf_free(&m);
	return out;
}

struct buf bps_use(const struct buf *src, const struct buf *patch,
		   const char *what)
{
	struct buf out;

	switch (bps_apply(src->data, src->len, patch->data, patch->len,
			  &out.data, &out.len)) {
	case BPS_OK:
		return out;
	case BPS_WRONG_SOURCE:
		die("%s: made for another version of this file", what);
	case BPS_NO_MEMORY:
		die("%s: out of memory", what);
	default:
		die("%s: damaged BPS patch", what);
	}
}

bool is_paca(const struct buf *b)
{
	return b->len >= 8 && !memcmp(b->data, "PACA", 4);
}

struct buf paca_unpack(const struct buf *b, const char *what)
{
	struct buf out;

	if (!paca_decompress(b->data, b->len, &out.data, &out.len))
		die("%s: damaged PACA archive", what);
	return out;
}

/* ------------------------------------------------------------ manifest */

static u64 parse_title_id(const char *s, const char *path)
{
	char *end;
	u64 v;

	if (!s || strlen(s) != 16)
		die("%s: title_id must have 16 hexadecimal digits", path);
	v = strtoull(s, &end, 16);
	if (*end)
		die("%s: title_id must have 16 hexadecimal digits", path);
	return v;
}

struct package *package_open(const char *path)
{
	struct package *p = xmalloc(sizeof(*p));
	struct json *req;
	struct buf b;
	u32 format;
	long i;

	memset(p, 0, sizeof(*p));
	p->zip = zip_open(path);
	i = zip_find(p->zip, MANIFEST);
	if (i < 0)
		die("%s is not a LayerPatches package (no %s)", path, MANIFEST);
	b = zip_read(p->zip, (size_t)i);
	p->manifest = json_parse((const char *)b.data, b.len);
	buf_free(&b);
	if (!p->manifest || !json_u32(p->manifest, "format", &format))
		die("%s: %s is not valid", path, MANIFEST);
	req = json_get(p->manifest, "requires");
	if (format != (req || json_get(p->manifest, "min_luma") ? FORMAT_ADDON :
								  FORMAT_PLAIN))
		die("%s: unknown format %u", path, format);
	p->requires = json_str(req, "id");
	if (req && !p->requires)
		die("%s: \"requires\" is not valid", path);
	p->id = json_str(p->manifest, "id");
	if (!p->id)
		die("%s: the package has no id", path);
	p->version = json_str(p->manifest, "version");
	if (!p->version)
		p->version = "";
	p->name = json_str(p->manifest, "name");
	if (!p->name)
		p->name = p->id;
	p->title_id = parse_title_id(json_str(p->manifest, "title_id"), path);
	return p;
}

void package_close(struct package *p)
{
	if (!p)
		return;
	zip_close(p->zip);
	json_free(p->manifest);
	free(p);
}

/* --------------------------------------------------------------- files */

static bool ends_with_bps(const char *s)
{
	size_t n = strlen(s);

	return n > 4 && !strcasecmp(s + n - 4, ".bps");
}

bool package_target(const char *entry, char *target)
{
	static const char *const roots[] = { "code.ips",   "code.bps",
					     "code.bin",   "exheader.bin",
					     "locale.txt", "icon.bin",
					     "banner.bin", "manual.bin" };
	bool romfs = !strncmp(entry, ROMFS, strlen(ROMFS));

	path_fmt(target, "%s", entry);
	/* code.bps itself is installed: Luma3DS applies it */
	if (ends_with_bps(entry) && strcmp(entry, "code.bps"))
		target[strlen(target) - 4] = 0;
	if (romfs)
		return target[strlen(ROMFS)];
	for (size_t i = 0; i < sizeof(roots) / sizeof(*roots); i++)
		if (!strcmp(target, roots[i]))
			return true;
	return false;
}

long package_find(const struct package *p, const char *target)
{
	char name[PATH_LEN];
	long i = zip_find(p->zip, target);

	if (i >= 0)
		return i;
	path_fmt(name, "%s.bps", target);
	return zip_find(p->zip, name);
}

/* Metadata of a BPS entry; NULL if there is none. */
static struct json *read_meta(const struct buf *patch, const char *what)
{
	const u8 *text;
	struct json *m;
	size_t n;

	if (bps_metadata(patch->data, patch->len, &text, &n) != BPS_OK)
		die("%s: damaged BPS patch", what);
	if (!n)
		return NULL;
	m = json_parse((const char *)text, n);
	if (!m)
		die("%s: unknown metadata", what);
	return m;
}

void package_source_id(const struct package *p, size_t entry, char *id,
		       size_t n)
{
	const char *name = p->zip->e[entry].name, *from;
	struct json *m;
	struct buf b;

	id[0] = 0;
	if (!ends_with_bps(name) || !strcmp(name, "code.bps"))
		return;
	b = zip_read(p->zip, entry);
	m = read_meta(&b, name);
	from = json_str(m, "from");
	if (from)
		snprintf(id, n, "%s", from);
	json_free(m);
	buf_free(&b);
}

static struct buf bps_source(const struct json *meta, const char *target,
			     struct game *g, const struct package *base)
{
	const char *from = json_str(meta, "from");
	struct buf src;

	if (from) {
		if (!base || strcmp(base->id, from))
			die("%s: the package of %s is needed", target, from);
		if (package_find(base, target) < 0)
			die("%s is not in %s %s", target, base->id,
			    base->version);
		return package_file(base, target, g, NULL);
	}
	if (strncmp(target, ROMFS, strlen(ROMFS)))
		die("%s: this tool does not handle patches of this file",
		    target);
	if (!game_file(g, target + strlen(ROMFS), &src))
		die("%s is not in the original game", target);
	return src;
}

/* Applies an entry x.bps, with what its metadata ask for (docs/FORMAT.md). */
static struct buf rebuild(const struct buf *patch, const char *target,
			  struct game *g, const struct package *base)
{
	struct json *meta = read_meta(patch, target);
	struct buf src = bps_source(meta, target, g, base), out;
	const char *form = json_str(meta, "src");
	u32 k, size, crc;

	if (form) {
		struct buf raw;

		if (strcmp(form, "paca"))
			die("%s: unknown metadata", target);
		raw = paca_unpack(&src, target);
		buf_free(&src);
		src = raw;
	}
	out = bps_use(&src, patch, target);
	buf_free(&src);
	if (json_get(meta, "dst")) {
		struct buf packed;

		if (!json_u32(json_get(meta, "dst"), "paca", &k))
			die("%s: unknown metadata", target);
		if (!paca_compress_k(out.data, out.len, k, &packed.data,
				     &packed.len))
			die("%s: cannot compress the archive", target);
		buf_free(&out);
		out = packed;
	}
	if (meta &&
	    (!json_u32(meta, "size", &size) || !json_u32(meta, "crc", &crc) ||
	     size != out.len || crc != buf_crc(&out)))
		die("%s: the result is not the expected one", target);
	json_free(meta);
	return out;
}

struct buf package_file(const struct package *p, const char *target,
			struct game *g, const struct package *base)
{
	long i = package_find(p, target);
	struct buf b, out;

	if (i < 0)
		die("%s is not in %s", target, p->id);
	b = zip_read(p->zip, (size_t)i);
	if (!strcasecmp(p->zip->e[i].name, target))
		return b;
	out = rebuild(&b, target, g, base);
	buf_free(&b);
	return out;
}

struct buf package_code(const struct package *p, struct game *g)
{
	const struct buf *code = game_code(g);
	struct buf patch, out;

	if (zip_find(p->zip, "code.ips") >= 0)
		die("%s has a code.ips: an add-on needs a base with code.bps",
		    p->id);
	if (zip_find(p->zip, "code.bin") >= 0)
		return package_file(p, "code.bin", g, NULL);
	if (zip_find(p->zip, "code.bps") < 0)
		die("%s does not change the code of the game: an add-on with code cannot use it as its base",
		    p->id);
	patch = package_file(p, "code.bps", g, NULL);
	out = bps_use(code, &patch, "code.bps");
	buf_free(&patch);
	return out;
}

/* -------------------------------------------------------------- verify */

static bool is_ignored(const char *name)
{
	static const char *const names[] = { MANIFEST,	   "logo.png",
					     "README",	   "README.md",
					     "README.txt", "LICENSE",
					     "LICENSE.txt" };

	if (*name && name[strlen(name) - 1] == '/')
		return true;
	for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
		if (!strcasecmp(name, names[i]))
			return true;
	return false;
}

static int compare_nocase(const void *a, const void *b)
{
	return strcasecmp(*(char *const *)a, *(char *const *)b);
}

/* The console refuses two entries for one file, and a file that is a folder. */
static void check_tree(char **t, size_t n)
{
	qsort(t, n, sizeof(*t), compare_nocase);
	for (size_t i = 1; i < n; i++)
		if (!strcasecmp(t[i - 1], t[i]))
			die("%s is in the package twice", t[i]);
	for (size_t i = 0; i < n; i++) {
		char dir[PATH_LEN], *key = dir, *s;

		path_fmt(dir, "%s", t[i]);
		while ((s = strrchr(dir, '/'))) {
			*s = 0;
			if (bsearch(&key, t, n, sizeof(*t), compare_nocase))
				die("%s is both a file and a folder", dir);
		}
	}
}

/* An add-on with code names the exact code it was made for. */
static void check_requires(const struct package *p, const struct package *base,
			   struct game *g)
{
	struct json *v =
		json_get(json_get(p->manifest, "requires"), "versions");
	bool ips = zip_find(p->zip, "code.ips") >= 0;
	struct buf code;
	u32 crc;

	if (!p->requires)
		return;
	if (zip_find(p->zip, "code.bps") >= 0 ||
	    zip_find(p->zip, "code.bin") >= 0)
		die("an add-on can only bring code.ips");
	if (!base || strcmp(base->id, p->requires))
		die("this add-on needs the package of %s", p->requires);
	for (v = v ? v->child : NULL; v; v = v->next)
		if (json_str(v, "version") &&
		    !strcmp(json_str(v, "version"), base->version))
			break;
	if (!v)
		die("this add-on does not accept %s %s yet: \"rebase\" (choice 3) tells whether it can",
		    base->id, base->version);
	if (!ips)
		return;
	code = package_code(base, g);
	if (!json_u32(v, "code_crc", &crc) || crc != buf_crc(&code))
		die("this add-on was made for another code of %s", base->id);
	buf_free(&code);
}

static void compare_with(const char *folder, const char *target,
			 const struct buf *got)
{
	char path[PATH_LEN];
	struct buf want;

	if (strncmp(target, ROMFS, strlen(ROMFS)))
		return;
	path_fmt(path, "%s/%s", folder, target);
	want = read_file(path);
	if (!buf_equal(&want, got))
		die("%s: the package does not give this file back", target);
	buf_free(&want);
}

/* A whole file in place of one of the game may hold data of the game. */
static bool replaces_game_file(const char *target, struct game *g)
{
	struct buf b;

	if (strncmp(target, ROMFS, strlen(ROMFS)) ||
	    !game_file(g, target + strlen(ROMFS), &b))
		return false;
	buf_free(&b);
	return true;
}

void package_verify(const struct package *p, struct game *g,
		    const struct package *base, const char *folder)
{
	const struct zip *z = p->zip;
	char **targets = xmalloc(z->n * sizeof(*targets));
	size_t n = 0, patches = 0, replaced = 0;

	if (game_title_id(g) && game_title_id(g) != p->title_id)
		die("the package is for the title %016llX, the game is %016llX",
		    (unsigned long long)p->title_id,
		    (unsigned long long)game_title_id(g));
	check_requires(p, base, g);
	for (size_t i = 0; i < z->n; i++) {
		char t[PATH_LEN];
		struct buf b;

		if (is_ignored(z->e[i].name))
			continue;
		if (!lp_path_ok(z->e[i].name) ||
		    !package_target(z->e[i].name, t) || !lp_path_ok(t))
			die("%s: LayerPatches refuses this file name",
			    z->e[i].name);
		b = package_file(p, t, g, base);
		if (folder)
			compare_with(folder, t, &b);
		buf_free(&b);
		if (strcmp(t, z->e[i].name)) {
			patches++;
		} else if (replaces_game_file(t, g)) {
			printf("replaces a file of the game: %s\n", t);
			replaced++;
		}
		targets[n++] = xstrdup(t);
	}
	if (!n)
		die("the package installs nothing");
	check_tree(targets, n);
	printf("%s %s: %zu files, %zu of them stored as differences. All of them were rebuilt and checked.\n",
	       p->id, p->version, n, patches);
	if (replaced)
		warn("%zu files of the game are replaced by a whole file: check that you may share them",
		     replaced);
	while (n)
		free(targets[--n]);
	free(targets);
}
