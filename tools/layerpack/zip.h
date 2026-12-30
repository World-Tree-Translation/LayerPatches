/* SPDX-License-Identifier: MIT */
/* The subset of .zip that LayerPatches reads: stored or deflated, no zip64. */
#pragma once

#include "util.h"

struct zip_entry {
	char *name;
	u16 method;
	u32 crc, packed, size;
	u32 header; /* offset of the local header */
};

struct zip {
	char path[PATH_LEN];
	FILE *f;
	struct zip_entry *e;
	size_t n;
};

struct zip *zip_open(const char *path);
void zip_close(struct zip *z);
/* Case-insensitive, like the FAT file system of the SD card; -1 if absent. */
long zip_find(const struct zip *z, const char *name);
/* Unpacked and checked against its CRC32. */
struct buf zip_read(const struct zip *z, size_t i);

/* Written next to `path` as .tmp, renamed by zip_finish(). */
struct zip_writer;

struct zip_writer *zip_create(const char *path);
void zip_add(struct zip_writer *w, const char *name, const struct buf *b);
/* Copies an entry without unpacking it. */
void zip_copy(struct zip_writer *w, const struct zip *z, size_t i);
void zip_finish(struct zip_writer *w);
