/* SPDX-License-Identifier: MIT */
/*
 * The original game, read only: a decrypted .cia, .3ds/.cci or .cxi, or a
 * folder where it was extracted (romfs/ and code.bin or exefs/code.bin).
 */
#pragma once

#include "util.h"

struct game;

struct game *game_open(const char *path);
void game_close(struct game *g);
/* 0 if unknown: a folder does not say which title it comes from. */
u64 game_title_id(const struct game *g);
/* `path` is relative to the RomFS. False if the game has no such file. */
bool game_file(struct game *g, const char *path, struct buf *out);
/* The code, decompressed. The buffer belongs to the game. */
const struct buf *game_code(struct game *g);
