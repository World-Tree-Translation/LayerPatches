// SPDX-License-Identifier: MIT
/*
 * layerpack rebase: an add-on made for one version of its base is moved to the
 * next one. What the new version does not touch is taken as it is; the rest is
 * a conflict that only the author can solve, so nothing is guessed.
 */
#include "commands.h"
#include "ips.h"
#include "package.h"

#include <stdlib.h>
#include <string.h>

struct rebase {
	struct game *game;
	struct package *addon, *old_base, *new_base;
	char conflicts[PATH_LEN]; /* folder */
	size_t n_conflicts;
};

/* False if this version of the base does not have the file. */
static bool base_file(const struct rebase *r, const struct package *base,
		      const char *target, struct buf *b)
{
	b->data = NULL;
	b->len = 0;
	if (package_find(base, target) < 0)
		return false;
	*b = package_file(base, target, r->game, NULL);
	return true;
}

static void save(const struct rebase *r, const char *side, const char *target,
		 const struct buf *b)
{
	char path[PATH_LEN];

	if (!b->data)
		return;
	path_fmt(path, "%s/%s/%s", r->conflicts, side, target);
	write_file(path, b);
}

static void check_file(struct rebase *r, const char *target)
{
	struct buf before, after, ours = { 0 };
	bool had = base_file(r, r->old_base, target, &before);
	bool has = base_file(r, r->new_base, target, &after);

	if (had != has || (has && !buf_equal(&before, &after))) {
		printf("conflict: %s was changed by %s %s\n", target,
		       r->new_base->id, r->new_base->version);
		ours = package_file(r->addon, target, r->game, r->old_base);
		save(r, "old-base", target, &before);
		save(r, "new-base", target, &after);
		save(r, "addon", target, &ours);
		r->n_conflicts++;
	}
	buf_free(&before);
	buf_free(&after);
	buf_free(&ours);
}

struct code_check {
	const struct buf *before, *after;
	size_t overlaps;
};

/* Past its end, the code reads as if it were filled with zeroes. */
static u8 code_byte(const struct buf *code, size_t i)
{
	return i < code->len ? code->data[i] : 0;
}

static void check_code_range(void *ctx, u32 off, u32 len)
{
	struct code_check *c = ctx;
	size_t i = off, end = (size_t)off + len;

	/* bytes added at the end must not land on code that the base added */
	while (i < end && code_byte(c->before, i) == code_byte(c->after, i) &&
	       (i < c->before->len) == (i < c->after->len))
		i++;
	if (i == end)
		return;
	printf("conflict: code.ips writes 0x%X-0x%X, changed by the new base at 0x%zX\n",
	       off, off + len, i);
	c->overlaps++;
}

/* Returns the CRC32 of the code of the new base. */
static u32 check_code(struct rebase *r)
{
	struct buf before = package_code(r->old_base, r->game);
	struct buf after = package_code(r->new_base, r->game);
	struct code_check c = { &before, &after, 0 };
	struct buf ips = package_file(r->addon, "code.ips", r->game, NULL);
	u32 crc = buf_crc(&after);

	ips_each(&ips, "code.ips", check_code_range, &c);
	if (c.overlaps) {
		save(r, "old-base", "code.bin", &before);
		save(r, "new-base", "code.bin", &after);
		save(r, "addon", "code.ips", &ips);
		r->n_conflicts++;
	}
	buf_free(&before);
	buf_free(&after);
	buf_free(&ips);
	return crc;
}

static void accept_version(struct rebase *r, bool code, u32 crc)
{
	struct json *req = json_get(r->addon->manifest, "requires");
	struct json *versions = json_get(req, "versions");
	struct json *v;

	for (v = versions->child; v; v = v->next)
		if (!strcmp(json_str(v, "version"), r->new_base->version))
			die("this add-on already accepts %s %s",
			    r->new_base->id, r->new_base->version);
	v = json_new(JSON_OBJECT, NULL);
	json_set_str(v, "version", r->new_base->version);
	if (code)
		json_set_u32(v, "code_crc", crc);
	json_append(versions, v);
}

static void write_package(const struct rebase *r, const char *path)
{
	struct buf manifest = json_print(r->addon->manifest, 0);
	const struct zip *z = r->addon->zip;
	struct zip_writer *w = zip_create(path);

	for (size_t i = 0; i < z->n; i++)
		if (strcmp(z->e[i].name, MANIFEST))
			zip_copy(w, z, i);
	zip_add(w, MANIFEST, &manifest);
	zip_finish(w);
	buf_free(&manifest);
}

static void open_all(struct rebase *r, const struct options *o)
{
	r->game = game_open(o->game);
	r->addon = package_open(o->input);
	r->old_base = package_open(o->old_base);
	r->new_base = package_open(o->new_base);
	path_fmt(r->conflicts, "%s.conflicts", o->output);
	if (!r->addon->requires)
		die("%s is not an add-on", o->input);
	if (strcmp(r->new_base->id, r->addon->requires) ||
	    r->new_base->title_id != r->addon->title_id)
		die("%s is not %s", o->new_base, r->addon->requires);
	if (!r->new_base->version[0])
		die("%s has no version", o->new_base);
	if (is_folder(r->conflicts))
		die("%s already exists: move it away first", r->conflicts);
}

static void close_all(struct rebase *r)
{
	package_close(r->addon);
	package_close(r->old_base);
	package_close(r->new_base);
	game_close(r->game);
}

int cmd_rebase(const struct options *o)
{
	struct rebase r = { 0 };
	struct package *result;
	struct buf req;
	u32 crc = 0;
	bool code;

	open_all(&r, o);
	package_verify(r.addon, r.game, r.old_base, NULL);
	for (size_t i = 0; i < r.addon->zip->n; i++) {
		char target[PATH_LEN];

		if (package_target(r.addon->zip->e[i].name, target) &&
		    strcmp(target, "code.ips"))
			check_file(&r, target);
	}
	code = package_find(r.addon, "code.ips") >= 0;
	if (code)
		crc = check_code(&r);
	if (r.n_conflicts) {
		printf("\n%zu conflicts: no package was written.\n"
		       "Both versions of the base and yours are in %s.\n"
		       "Merge them in your own folder, then run \"make\" with the new base.\n",
		       r.n_conflicts, r.conflicts);
		close_all(&r);
		return 2;
	}
	accept_version(&r, code, crc);
	write_package(&r, o->output);
	result = package_open(o->output);
	package_verify(result, r.game, r.new_base, NULL);
	package_close(result);
	req = json_print(json_get(r.addon->manifest, "requires"), 0);
	printf("Written: %s\nIt works with every version listed here:\n%s\n",
	       o->output, req.data);
	if (code)
		puts("No byte of code is changed by both. That does not prove that they work together: test on a console.");
	buf_free(&req);
	close_all(&r);
	return 0;
}
