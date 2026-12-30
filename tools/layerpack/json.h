/* SPDX-License-Identifier: MIT */
/*
 * The little JSON needed by patch.json and by the metadata of the BPS patches.
 * Members keep their order; numbers keep their text.
 */
#pragma once

#include "util.h"

enum json_type {
	JSON_LITERAL, /* number, true, false or null: text as written */
	JSON_STRING,
	JSON_ARRAY,
	JSON_OBJECT
};

struct json {
	enum json_type type;
	char *key; /* member of an object, else NULL */
	char *text; /* JSON_LITERAL, JSON_STRING (UTF-8) */
	struct json *child, *next;
};

/* NULL if the text is not valid JSON. */
struct json *json_parse(const char *text, size_t len);
struct json *json_new(enum json_type type, const char *text);
void json_free(struct json *j);

/* All of these accept a NULL object. */
struct json *json_get(const struct json *obj, const char *key);
const char *json_str(const struct json *obj, const char *key);
bool json_u32(const struct json *obj, const char *key, u32 *v);

/* Both take ownership of `v`; json_set() replaces an existing member. */
void json_set(struct json *obj, const char *key, struct json *v);
void json_append(struct json *array, struct json *v);
void json_set_str(struct json *obj, const char *key, const char *s);
void json_set_u32(struct json *obj, const char *key, u32 v);

/* `indent` < 0: on one line. The result is allocated, NUL-terminated. */
struct buf json_print(const struct json *j, int indent);
