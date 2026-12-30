// SPDX-License-Identifier: MIT
#include "json.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

struct reader {
	const char *p, *end;
};

static struct json *parse_value(struct reader *r, int depth);

static void skip_space(struct reader *r)
{
	while (r->p < r->end && strchr(" \t\r\n", *r->p) && *r->p)
		r->p++;
}

static bool take(struct reader *r, char c)
{
	skip_space(r);
	if (r->p >= r->end || *r->p != c)
		return false;
	r->p++;
	return true;
}

static bool parse_hex4(struct reader *r, u32 *v)
{
	*v = 0;
	if (r->end - r->p < 4)
		return false;
	for (int i = 0; i < 4; i++) {
		int c = tolower((unsigned char)*r->p++);

		if (!isxdigit(c))
			return false;
		*v = *v << 4 | (u32)(c <= '9' ? c - '0' : c - 'a' + 10);
	}
	return true;
}

static size_t put_utf8(char *d, u32 c)
{
	if (c < 0x80) {
		d[0] = (char)c;
		return 1;
	}
	if (c < 0x800) {
		d[0] = (char)(0xC0 | c >> 6);
		d[1] = (char)(0x80 | (c & 0x3F));
		return 2;
	}
	if (c < 0x10000) {
		d[0] = (char)(0xE0 | c >> 12);
		d[1] = (char)(0x80 | (c >> 6 & 0x3F));
		d[2] = (char)(0x80 | (c & 0x3F));
		return 3;
	}
	d[0] = (char)(0xF0 | c >> 18);
	d[1] = (char)(0x80 | (c >> 12 & 0x3F));
	d[2] = (char)(0x80 | (c >> 6 & 0x3F));
	d[3] = (char)(0x80 | (c & 0x3F));
	return 4;
}

/* After "\u": one UTF-16 unit, or two for a surrogate pair. */
static bool parse_unicode(struct reader *r, u32 *c)
{
	u32 low;

	if (!parse_hex4(r, c) || !*c || (*c >= 0xDC00 && *c < 0xE000))
		return false;
	if (*c < 0xD800 || *c >= 0xE000)
		return true;
	if (r->end - r->p < 2 || r->p[0] != '\\' || r->p[1] != 'u')
		return false;
	r->p += 2;
	if (!parse_hex4(r, &low) || low < 0xDC00 || low >= 0xE000)
		return false;
	*c = 0x10000 + ((*c - 0xD800) << 10) + (low - 0xDC00);
	return true;
}

static char *parse_string(struct reader *r)
{
	static const char from[] = "\"\\/bfnrt", to[] = "\"\\/\b\f\n\r\t";
	char *s, *d;

	if (!take(r, '"'))
		return NULL;
	/* an escape is never shorter than what it stands for */
	s = d = xmalloc((size_t)(r->end - r->p) + 1);
	while (r->p < r->end && *r->p != '"') {
		const char *e;
		u32 c;

		if ((unsigned char)*r->p < 0x20)
			break;
		if (*r->p != '\\') {
			*d++ = *r->p++;
			continue;
		}
		if (++r->p >= r->end)
			break;
		c = (unsigned char)*r->p++;
		e = c ? strchr(from, (int)c) : NULL;
		if (e)
			*d++ = to[e - from];
		else if (c == 'u' && parse_unicode(r, &c))
			d += put_utf8(d, c);
		else
			goto bad;
	}
	if (r->p >= r->end || *r->p != '"')
		goto bad;
	r->p++;
	*d = 0;
	return s;
bad:
	free(s);
	return NULL;
}

static bool valid_literal(const char *s)
{
	char *end;

	if (!strcmp(s, "true") || !strcmp(s, "false") || !strcmp(s, "null"))
		return true;
	if (*s != '-' && !isdigit((unsigned char)*s))
		return false;
	strtod(s, &end);
	return !*end && !strpbrk(s, "xX");
}

static struct json *parse_literal(struct reader *r)
{
	const char *start = r->p;
	struct json *j;

	while (r->p < r->end &&
	       (isalnum((unsigned char)*r->p) || strchr("+-.", *r->p)) && *r->p)
		r->p++;
	j = json_new(JSON_LITERAL, "");
	free(j->text);
	j->text = xmalloc((size_t)(r->p - start) + 1);
	memcpy(j->text, start, (size_t)(r->p - start));
	j->text[r->p - start] = 0;
	if (valid_literal(j->text))
		return j;
	json_free(j);
	return NULL;
}

static struct json *parse_members(struct reader *r, enum json_type type,
				  int depth)
{
	char close = type == JSON_OBJECT ? '}' : ']';
	struct json *j = json_new(type, NULL), **tail = &j->child;

	r->p++;
	if (take(r, close))
		return j;
	do {
		char *key = NULL;

		if (type == JSON_OBJECT) {
			key = parse_string(r);
			if (!key || !take(r, ':')) {
				free(key);
				goto bad;
			}
		}
		*tail = parse_value(r, depth + 1);
		if (!*tail) {
			free(key);
			goto bad;
		}
		(*tail)->key = key;
		tail = &(*tail)->next;
	} while (take(r, ','));
	if (take(r, close))
		return j;
bad:
	json_free(j);
	return NULL;
}

static struct json *parse_value(struct reader *r, int depth)
{
	struct json *j;
	char *s;

	skip_space(r);
	if (r->p >= r->end || depth > MAX_JSON_DEPTH)
		return NULL;
	if (*r->p == '{')
		return parse_members(r, JSON_OBJECT, depth);
	if (*r->p == '[')
		return parse_members(r, JSON_ARRAY, depth);
	if (*r->p != '"')
		return parse_literal(r);
	s = parse_string(r);
	if (!s)
		return NULL;
	j = json_new(JSON_STRING, s);
	free(s);
	return j;
}

struct json *json_parse(const char *text, size_t len)
{
	struct reader r = { text, text + len };
	struct json *j = parse_value(&r, 0);

	skip_space(&r);
	if (j && r.p != r.end) {
		json_free(j);
		return NULL;
	}
	return j;
}

struct json *json_new(enum json_type type, const char *text)
{
	struct json *j = xmalloc(sizeof(*j));

	memset(j, 0, sizeof(*j));
	j->type = type;
	if (text)
		j->text = xstrdup(text);
	return j;
}

void json_free(struct json *j)
{
	while (j) {
		struct json *next = j->next;

		json_free(j->child);
		free(j->key);
		free(j->text);
		free(j);
		j = next;
	}
}

struct json *json_get(const struct json *obj, const char *key)
{
	struct json *m = obj && obj->type == JSON_OBJECT ? obj->child : NULL;

	while (m && strcmp(m->key, key))
		m = m->next;
	return m;
}

const char *json_str(const struct json *obj, const char *key)
{
	struct json *m = json_get(obj, key);

	return m && m->type == JSON_STRING ? m->text : NULL;
}

bool json_u32(const struct json *obj, const char *key, u32 *v)
{
	struct json *m = json_get(obj, key);
	unsigned long long x;
	char *end;

	if (!m || m->type != JSON_LITERAL ||
	    !isdigit((unsigned char)m->text[0]))
		return false;
	x = strtoull(m->text, &end, 10);
	if (*end || x > 0xFFFFFFFFull)
		return false;
	*v = (u32)x;
	return true;
}

void json_append(struct json *array, struct json *v)
{
	struct json **tail = &array->child;

	while (*tail)
		tail = &(*tail)->next;
	*tail = v;
}

void json_set(struct json *obj, const char *key, struct json *v)
{
	struct json **m = &obj->child;

	v->key = xstrdup(key);
	while (*m && strcmp((*m)->key, key))
		m = &(*m)->next;
	if (*m) {
		struct json *old = *m;

		v->next = old->next;
		old->next = NULL;
		json_free(old);
	}
	*m = v;
}

void json_set_str(struct json *obj, const char *key, const char *s)
{
	json_set(obj, key, json_new(JSON_STRING, s));
}

void json_set_u32(struct json *obj, const char *key, u32 v)
{
	char s[16];

	snprintf(s, sizeof(s), "%lu", (unsigned long)v);
	json_set(obj, key, json_new(JSON_LITERAL, s));
}

static void put(struct buf *b, const char *s, size_t n)
{
	b->data = xrealloc(b->data, b->len + n + 1);
	memcpy(b->data + b->len, s, n);
	b->len += n;
	b->data[b->len] = 0;
}

static void put_line(struct buf *b, int indent)
{
	if (indent < 0)
		return;
	put(b, "\n", 1);
	while (indent--)
		put(b, " ", 1);
}

static void put_string(struct buf *b, const char *s)
{
	char esc[8];

	put(b, "\"", 1);
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;

		if (c == '"' || c == '\\')
			put(b, "\\", 1);
		if (c >= 0x20) {
			put(b, s, 1);
			continue;
		}
		snprintf(esc, sizeof(esc), "\\u%04x", c);
		put(b, esc, 6);
	}
	put(b, "\"", 1);
}

static void put_value(struct buf *b, const struct json *j, int indent)
{
	int inner = indent < 0 ? -1 : indent + 1;

	if (j->type == JSON_LITERAL) {
		put(b, j->text, strlen(j->text));
		return;
	}
	if (j->type == JSON_STRING) {
		put_string(b, j->text);
		return;
	}
	put(b, j->type == JSON_OBJECT ? "{" : "[", 1);
	for (const struct json *m = j->child; m; m = m->next) {
		put_line(b, inner);
		if (m->key) {
			put_string(b, m->key);
			put(b, ": ", indent < 0 ? 1 : 2);
		}
		put_value(b, m, inner);
		if (m->next)
			put(b, ",", 1);
	}
	if (j->child)
		put_line(b, indent);
	put(b, j->type == JSON_OBJECT ? "}" : "]", 1);
}

struct buf json_print(const struct json *j, int indent)
{
	struct buf b = { 0 };

	put_value(&b, j, indent);
	return b;
}
