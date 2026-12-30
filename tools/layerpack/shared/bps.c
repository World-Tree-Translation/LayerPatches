// SPDX-License-Identifier: MIT
/*
 * Application d'un patch BPS (format de byuu/Near), en mémoire.
 *
 * Le patch porte le CRC32 du fichier d'origine attendu, du résultat et du
 * patch lui-même : un fichier d'origine d'une autre version du jeu, ou un
 * patch abîmé, est refusé sans rien produire. Même format et mêmes contrôles
 * que tools/bps.py, qui fabrique les patches et sert de référence aux tests.
 */
#include "common.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

enum {
	SOURCE_READ,
	TARGET_READ,
	SOURCE_COPY,
	TARGET_COPY
};

static bool rd_varint(const u8 *p, size_t end, size_t *pos, u64 *out)
{
	u64 data = 0, shift = 1;

	while (*pos < end) {
		u8 x = p[(*pos)++];

		data += (u64)(x & 0x7F) * shift;
		if (x & 0x80) {
			*out = data;
			return true;
		}
		shift <<= 7;
		data += shift;
		if (shift > (1ull << 56))
			return false; /* varint absurde */
	}
	return false;
}

static u32 rd32(const u8 *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

enum bps_result bps_header(const u8 *patch, size_t plen, u64 *src_size,
			   u64 *dst_size, u32 *dst_crc)
{
	if (plen < 4 + 3 + 12 || memcmp(patch, "BPS1", 4))
		return BPS_BAD_PATCH;
	size_t pos = 4;

	if (!rd_varint(patch, plen - 12, &pos, src_size) ||
	    !rd_varint(patch, plen - 12, &pos, dst_size))
		return BPS_BAD_PATCH;
	*dst_crc = rd32(patch + plen - 8);
	return BPS_OK;
}

/*
 * Métadonnées du patch (texte libre du format ; ici du JSON, voir
 * docs/FORMAT.md). *meta pointe dans `patch`, sans copie.
 */
enum bps_result bps_metadata(const u8 *patch, size_t plen, const u8 **meta,
			     size_t *mlen)
{
	u64 v;
	size_t pos = 4;

	if (plen < 19 || memcmp(patch, "BPS1", 4))
		return BPS_BAD_PATCH;
	if (!rd_varint(patch, plen - 12, &pos, &v) ||
	    !rd_varint(patch, plen - 12, &pos, &v) ||
	    !rd_varint(patch, plen - 12, &pos, &v) || v > plen - 12 - pos)
		return BPS_BAD_PATCH;
	*meta = patch + pos;
	*mlen = v;
	return BPS_OK;
}

enum bps_result bps_apply(const u8 *src, size_t slen, const u8 *patch,
			  size_t plen, u8 **out, size_t *olen)
{
	*out = NULL;
	*olen = 0;
	u64 ss, ts;
	u32 tcrc;

	if (bps_header(patch, plen, &ss, &ts, &tcrc) != BPS_OK)
		return BPS_BAD_PATCH;
	if ((u32)crc32(0, patch, plen - 4) != rd32(patch + plen - 4))
		return BPS_BAD_PATCH;
	if (ss != slen || (u32)crc32(0, src, slen) != rd32(patch + plen - 12))
		return BPS_WRONG_SOURCE;
	if (ts > BPS_MAX_SIZE)
		return BPS_TOO_BIG;

	size_t pos = 4, end = plen - 12;
	u64 skip, meta;

	rd_varint(patch, end, &pos, &skip); /* tailles déjà lues */
	rd_varint(patch, end, &pos, &skip);
	if (!rd_varint(patch, end, &pos, &meta) || meta > end - pos)
		return BPS_BAD_PATCH;
	pos += meta;

	u8 *t = malloc(ts ? ts : 1);

	if (!t)
		return BPS_NO_MEMORY;
	u64 o = 0; /* position dans la sortie */
	s64 srel = 0, trel = 0;

	while (pos < end) {
		u64 d;

		if (!rd_varint(patch, end, &pos, &d))
			goto bad;
		u32 mode = d & 3;
		u64 len = (d >> 2) + 1;

		if (len > ts - o)
			goto bad;
		switch (mode) {
		case SOURCE_READ:
			if (o + len > slen)
				goto bad;
			memcpy(t + o, src + o, len);
			break;
		case TARGET_READ:
			if (len > end - pos)
				goto bad;
			memcpy(t + o, patch + pos, len);
			pos += len;
			break;
		default: {
			u64 v;

			if (!rd_varint(patch, end, &pos, &v))
				goto bad;
			s64 delta = (v & 1) ? -(s64)(v >> 1) : (s64)(v >> 1);

			if (mode == SOURCE_COPY) {
				srel += delta;
				if (srel < 0 || (u64)srel + len > slen)
					goto bad;
				memcpy(t + o, src + srel, len);
				srel += len;
			} else {
				trel += delta;
				if (trel < 0 || (u64)trel >= o)
					goto bad;
				if ((u64)trel + len <=
				    o) { /* pas de chevauchement */
					memcpy(t + o, t + trel, len);
					trel += len;
				} else {
					/*
					 * la copie chevauche la zone en cours d'écriture (motif
					 * répété) : octet par octet, comme le format l'exige
					 */
					for (u64 i = 0; i < len; i++)
						t[o + i] = t[trel++];
				}
			}
		}
		}
		o += len;
	}
	if (o != ts)
		goto bad;
	if ((u32)crc32(0, t, ts) != tcrc) {
		free(t);
		return BPS_BAD_RESULT;
	}
	*out = t;
	*olen = ts;
	return BPS_OK;
bad:
	free(t);
	return BPS_BAD_PATCH;
}
