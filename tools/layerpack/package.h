/* SPDX-License-Identifier: MIT */
/* A LayerPatches package (docs/FORMAT.md) and the files it installs. */
#pragma once

#include "game.h"
#include "json.h"
#include "zip.h"

#define MANIFEST "patch.json"
#define FORMAT_PLAIN 1
#define FORMAT_ADDON 2 /* "requires" or "min_luma" */

struct package {
	struct zip *zip;
	struct json *manifest;
	const char *id, *version,
		*name; /* in the manifest; version: "" if none */
	const char *
		requires; /* id of the patch it adds to, NULL if none */
	u64 title_id;
};

struct package *package_open(const char *path);
void package_close(struct package *p);

/* What the entry installs: romfs/x.bps installs romfs/x. False: nothing. */
bool package_target(const char *entry, char *target);
/* Entry that installs `target`, or -1. */
long package_find(const struct package *p, const char *target);

/*
 * The installed file, rebuilt as the console does. `base` is the package it
 * adds to, or NULL. `target` must exist in the package.
 */
struct buf package_file(const struct package *p, const char *target,
			struct game *g, const struct package *base);

/* The code of the game with the code.bps (or code.bin) of the package. */
struct buf package_code(const struct package *p, struct game *g);

/* Id named by the metadata of a BPS entry as its source; "" for the game. */
void package_source_id(const struct package *p, size_t entry, char *id,
		       size_t n);

/*
 * Checks every rule of the console, rebuilds every file, and prints what the
 * package is. Dies at the first problem. If `folder` is not NULL, the files of
 * romfs/ must be the ones that it holds.
 */
void package_verify(const struct package *p, struct game *g,
		    const struct package *base, const char *folder);

/* BPS patch from `src` to `dst`, with the metadata `meta` (may be NULL). */
struct buf bps_make(const struct buf *src, const struct buf *dst,
		    const struct json *meta);
struct buf bps_use(const struct buf *src, const struct buf *patch,
		   const char *what);
/* PACA archives (Dragon Quest XI), unpacked. */
bool is_paca(const struct buf *b);
struct buf paca_unpack(const struct buf *b, const char *what);
