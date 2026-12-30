/* SPDX-License-Identifier: MIT */
/* Errors, memory, files and small byte helpers shared by the whole tool. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "common.h" /* tools/host: u8, u32... and source/core.h */

#define PATH_LEN 1024

/* MinGW checks formats against the old Microsoft printf() by default. */
#ifdef __MINGW32__
#define PRINTF_LIKE(fmt, args) __attribute__((format(gnu_printf, fmt, args)))
#else
#define PRINTF_LIKE(fmt, args) __attribute__((format(printf, fmt, args)))
#endif

struct buf {
	u8 *data;
	size_t len;
};

/* Every error is final: print it, delete the unfinished output, exit(1). */
void die(const char *fmt, ...) PRINTF_LIKE(1, 2) __attribute__((noreturn));
void warn(const char *fmt, ...) PRINTF_LIKE(1, 2);
/* Open file to delete if the program stops early; NULL once it is complete. */
void set_unfinished(FILE *f, const char *path);

void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);

void buf_free(struct buf *b);
bool buf_equal(const struct buf *a, const struct buf *b);
u32 buf_crc(const struct buf *b);

static inline u16 le16(const u8 *p)
{
	return p[0] | p[1] << 8;
}

static inline u32 le32(const u8 *p)
{
	return le16(p) | (u32)le16(p + 2) << 16;
}

static inline u64 le64(const u8 *p)
{
	return le32(p) | (u64)le32(p + 4) << 32;
}

/* snprintf() of a path that dies rather than truncate. */
void path_fmt(char *dst, const char *fmt, ...) PRINTF_LIKE(2, 3);
bool is_file(const char *path);
bool is_folder(const char *path);
void make_parents(const char *path);

void read_at(FILE *f, u64 off, void *dst, size_t n, const char *what);
struct buf read_file(const char *path);
void write_file(const char *path, const struct buf *b);

/* Relative paths, with '/', of every file below a folder, sorted. */
struct file_list {
	char **path;
	size_t n;
};

struct file_list list_files(const char *root);
void file_list_free(struct file_list *l);
