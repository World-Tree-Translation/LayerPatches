// SPDX-License-Identifier: MIT
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>

#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#define make_dir(p) mkdir(p, 0777)
#endif

#define MAX_FOLDER_DEPTH 32

static char g_unfinished[PATH_LEN];
static FILE *g_unfinished_file;

static void remove_unfinished(void)
{
	if (!g_unfinished_file)
		return;
	fclose(g_unfinished_file); /* Windows does not delete an open file */
	remove(g_unfinished);
}

void set_unfinished(FILE *f, const char *path)
{
	static bool registered;

	if (!registered)
		atexit(remove_unfinished);
	registered = true;
	g_unfinished_file = f;
	path_fmt(g_unfinished, "%s", path);
}

void die(const char *fmt, ...)
{
	va_list ap;

	fflush(stdout);
	fputs("\nerror: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	exit(1);
}

void warn(const char *fmt, ...)
{
	va_list ap;

	fflush(stdout);
	fputs("warning: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

void *xmalloc(size_t n)
{
	return xrealloc(NULL, n);
}

void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n ? n : 1);
	if (!p)
		die("out of memory (%zu bytes)", n);
	return p;
}

char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;

	return memcpy(xmalloc(n), s, n);
}

void buf_free(struct buf *b)
{
	free(b->data);
	b->data = NULL;
	b->len = 0;
}

bool buf_equal(const struct buf *a, const struct buf *b)
{
	return a->len == b->len && !memcmp(a->data, b->data, a->len);
}

u32 buf_crc(const struct buf *b)
{
	return (u32)crc32_z(0, b->data, b->len);
}

void path_fmt(char *dst, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(dst, PATH_LEN, fmt, ap);
	va_end(ap);
	if (n < 0 || n >= PATH_LEN)
		die("path too long: %s", dst);
}

bool is_file(const char *path)
{
	struct stat st;

	return !stat(path, &st) && S_ISREG(st.st_mode);
}

bool is_folder(const char *path)
{
	struct stat st;

	return !stat(path, &st) && S_ISDIR(st.st_mode);
}

/* The last separator of a path; Windows also takes a backslash. */
static char *last_separator(char *path)
{
	char *sep = strrchr(path, '/');
#ifdef _WIN32
	char *back = strrchr(path, '\\');

	if (back && (!sep || back > sep))
		sep = back;
#endif
	return sep;
}

/*
 * Starts from the nearest folder, so that the root of a drive or of a network
 * share ("C:", "//server/share") is never created.
 */
void make_parents(const char *path)
{
	char folder[PATH_LEN];
	char *sep;

	path_fmt(folder, "%s", path);
	sep = last_separator(folder);
	if (!sep || sep == folder)
		return;
	*sep = 0;
	if (is_folder(folder))
		return;
	make_parents(folder);
	if (make_dir(folder) && errno != EEXIST)
		die("cannot create the folder %s: %s", folder, strerror(errno));
}

void read_at(FILE *f, u64 off, void *dst, size_t n, const char *what)
{
	if (fseeko(f, (off_t)off, SEEK_SET) || fread(dst, 1, n, f) != n)
		die("%s: cannot read %zu bytes at 0x%llx (truncated file?)",
		    what, n, (unsigned long long)off);
}

struct buf read_file(const char *path)
{
	FILE *f = fopen(path, "rb");
	struct buf b;
	off_t n;

	if (!f)
		die("cannot open %s: %s", path, strerror(errno));
	if (fseeko(f, 0, SEEK_END) || (n = ftello(f)) < 0)
		die("cannot read %s: %s", path, strerror(errno));
	b.len = (size_t)n;
	b.data = xmalloc(b.len);
	read_at(f, 0, b.data, b.len, path);
	fclose(f);
	return b;
}

void write_file(const char *path, const struct buf *b)
{
	FILE *f;

	make_parents(path);
	f = fopen(path, "wb");
	if (!f)
		die("cannot create %s: %s", path, strerror(errno));
	if (fwrite(b->data, 1, b->len, f) != b->len || fclose(f))
		die("cannot write %s: %s", path, strerror(errno));
}

static void list_folder(struct file_list *l, const char *root, const char *rel,
			int depth)
{
	char full[PATH_LEN], sub[PATH_LEN];
	struct dirent *e;
	DIR *d;

	if (depth > MAX_FOLDER_DEPTH)
		die("too many nested folders in %s", root);
	path_fmt(full, "%s/%s", root, rel);
	d = opendir(full);
	if (!d)
		die("cannot open the folder %s: %s", full, strerror(errno));
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		path_fmt(sub, "%s%s%s", rel, *rel ? "/" : "", e->d_name);
		path_fmt(full, "%s/%s", root, sub);
		if (is_folder(full)) {
			list_folder(l, root, sub, depth + 1);
			continue;
		}
		if (!(l->n & (l->n - 1)))
			l->path = xrealloc(l->path, (l->n ? 2 * l->n : 1) *
							    sizeof(*l->path));
		l->path[l->n++] = xstrdup(sub);
	}
	closedir(d);
}

static int compare_paths(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

struct file_list list_files(const char *root)
{
	struct file_list l = { 0 };

	list_folder(&l, root, "", 0);
	if (l.n)
		qsort(l.path, l.n, sizeof(*l.path), compare_paths);
	return l;
}

void file_list_free(struct file_list *l)
{
	for (size_t i = 0; i < l->n; i++)
		free(l->path[i]);
	free(l->path);
	l->path = NULL;
	l->n = 0;
}
