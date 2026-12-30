/* SPDX-License-Identifier: MIT */
/*
 * En-tête de substitution : compile source/bps.c et source/blz.c sur l'hôte
 * (outil lp_host, tests), sans libctru. Les déclarations viennent de
 * source/core.h : une seule source, pas de copie.
 */
#pragma once
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;
#include "core.h"
