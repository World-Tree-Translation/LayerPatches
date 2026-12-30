// SPDX-License-Identifier: MIT
/*
 * Règles de chemins et garde-fous sur les textes venus des paquets (pur C,
 * sans libctru : utilisé par l'application, l'outil hôte et les tests).
 */
#include "core.h"

#include <string.h>

const char *const META_NAMES[META_COUNT] = { "icon.bin", "banner.bin",
					     "manual.bin" };

int lp_meta_kind(const char *target)
{
	for (int i = 0; i < META_COUNT; i++)
		if (!strcmp(target, META_NAMES[i]))
			return i;
	return -1;
}

/*
 * Lit le nombre suivant de `*s` ; faux si ce n'est pas 1 à 9 chiffres suivis
 * de « . » (et d'un autre nombre) ou de la fin.
 */
static bool ver_part(const char **s, long *v)
{
	const char *c = *s;
	long x = 0;
	int nd = 0;

	while (*c >= '0' && *c <= '9') {
		if (++nd > 9)
			return false;
		x = x * 10 + (*c++ - '0');
	}
	if (nd == 0 || (*c != 0 && *c != '.') || (*c == '.' && c[1] == 0))
		return false;
	*v = x;
	*s = *c ? c + 1 : c;
	return true;
}

static bool ver_ok(const char *s)
{
	long v;

	if (!*s)
		return false;
	while (*s)
		if (!ver_part(&s, &v))
			return false;
	return true;
}

int lp_version_cmp(const char *a, const char *b)
{
	if (!ver_ok(a) || !ver_ok(b))
		return LP_VER_UNORDERED;
	while (*a || *b) {
		long x = 0, y = 0; /* partie absente = 0 */

		if (*a)
			ver_part(&a, &x);
		if (*b)
			ver_part(&b, &y);
		if (x != y)
			return x < y ? -1 : 1;
	}
	return 0;
}

bool lp_path_ok(const char *p)
{
	size_t len = strlen(p);

	if (len == 0 || len > MAX_PATH_BYTES || p[0] == '/')
		return false;
	int depth = 0;
	const char *seg = p;

	for (const char *c = p;; c++) {
		unsigned char ch = (unsigned char)*c;

		if (ch == '/' || ch == 0) {
			size_t sl = (size_t)(c - seg);

			if (sl == 0)
				return false; /* « // » ou « / » final */
			if (sl == 1 && seg[0] == '.')
				return false;
			if (sl == 2 && seg[0] == '.' && seg[1] == '.')
				return false;
			if (seg[sl - 1] == '.' || seg[sl - 1] == ' ')
				return false; /* FAT les retire */
			if (++depth > MAX_PATH_DEPTH)
				return false;
			if (ch == 0)
				return true;
			seg = c + 1;
			continue;
		}
		/*
		 * ASCII imprimable seulement : la comparaison sans casse de FAT sur
		 * l'Unicode ne se reproduit pas fidèlement ; les RomFS sont en ASCII
		 */
		if (ch < 0x20 || ch >= 0x7F)
			return false;
		if (strchr("\\:*?\"<>|", ch))
			return false;
	}
}

bool lp_json_depth_ok(const char *buf, size_t len, int max_depth)
{
	int depth = 0;
	bool in_str = false, esc = false;

	for (size_t i = 0; i < len; i++) {
		char c = buf[i];

		if (in_str) {
			if (esc)
				esc = false;
			else if (c == '\\')
				esc = true;
			else if (c == '"')
				in_str = false;
		} else if (c == '"') {
			in_str = true;
		} else if (c == '[' || c == '{') {
			if (++depth > max_depth)
				return false;
		} else if (c == ']' || c == '}') {
			depth--;
		}
	}
	return true;
}

void lp_sanitize(char *s, bool keep_nl)
{
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;

		if ((c < 0x20 && !(keep_nl && c == '\n')) || c == 0x7F)
			*s = ' ';
	}
}
