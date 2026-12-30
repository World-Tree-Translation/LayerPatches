// SPDX-License-Identifier: MIT
/*
 * Encodeur BPS de l'outillage hôte (lp_host bps-diff).
 *
 * Principe : à chaque position de la cible, la PLUS LONGUE correspondance
 * parmi TOUTES les occurrences de l'original et de la cible déjà produite
 * (l'ancien encodeur Python ne gardait que la première occurrence de chaque
 * fenêtre de 8 octets : tout ce qu'il manquait partait en littéraux, donc en
 * données du jeu transportées dans le paquet).
 *
 * 1. Tableau de suffixes (SA-IS, temps linéaire) du bloc U = CIBLE + SOURCE.
 *    La cible est placée en premier pour que toute correspondance soit
 *    exacte : un suffixe de la source se termine à la fin du bloc (il ne peut
 *    pas « déborder » dans la cible), et une correspondance avec la cible ne
 *    peut de toute façon pas dépasser la fin de la cible.
 * 2. On renumérote les positions dans l'ordre « source puis cible » : une
 *    occurrence est utilisable depuis la position p si et seulement si son
 *    numéro est inférieur à celui de p (toute la source, ou la cible déjà
 *    produite). Les deux voisines de p dans le tableau de suffixes qui ont un
 *    numéro inférieur (PSV/NSV, calculées en un passage avec une pile, comme
 *    dans les factorisations LZ77 de Kärkkäinen, Kempa et Puglisi) donnent
 *    alors la plus longue correspondance possible.
 * 3. Découpage glouton avec un pas d'évaluation différée, au coût réel de
 *    chaque action (longueur + décalage relatif, en octets du patch).
 *
 * Le résultat est relu par DEUX décodeurs indépendants avant d'être livré
 * (tools/bps.py et source/bps.c) : voir tools/make_layerpatch.py.
 */
#include "lp_tools.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

enum {
	SOURCE_READ,
	TARGET_READ,
	SOURCE_COPY,
	TARGET_COPY
};

/*
 * ------------------------------------------------------------------ SA-IS
 * Tri de suffixes par induction (Nong, Zhang, Chan 2009). Le texte est soit
 * des octets (niveau 0, avec une sentinelle VIRTUELLE en dernière position,
 * plus petite que tout octet : les octets valent 1..256, la sentinelle 0),
 * soit des entiers (niveaux récursifs, logés dans la fin du tableau SA).
 */

struct text {
	const u8 *b; /* niveau 0 : n - 1 octets */
	const s32 *w; /* niveaux récursifs : n entiers, le dernier vaut 0 */
	s32 n;
};

static inline s32 chr(const struct text *t, s32 i)
{
	if (t->w)
		return t->w[i];
	return i == t->n - 1 ? 0 : (s32)t->b[i] + 1;
}

#define TGET(i) ((ty[(i) >> 3] >> ((i) & 7)) & 1)
#define TSET(i, v)                                                  \
	(ty[(i) >> 3] = (v) ? ty[(i) >> 3] | (u8)(1 << ((i) & 7)) : \
			      ty[(i) >> 3] & (u8) ~(1 << ((i) & 7)))
#define IS_LMS(i) ((i) > 0 && TGET(i) && !TGET((i) - 1))

static void buckets(const struct text *t, s32 *bkt, s32 K, bool end)
{
	s32 sum = 0;

	for (s32 i = 0; i <= K; i++)
		bkt[i] = 0;
	for (s32 i = 0; i < t->n; i++)
		bkt[chr(t, i)]++;
	for (s32 i = 0; i <= K; i++) {
		sum += bkt[i];
		bkt[i] = end ? sum : sum - bkt[i];
	}
}

static void induce(const struct text *t, const u8 *ty, s32 *SA, s32 *bkt, s32 K)
{
	s32 n = t->n;

	buckets(t, bkt, K, false); /* suffixes de type L */
	for (s32 i = 0; i < n; i++) {
		s32 j = SA[i] - 1;

		if (j >= 0 && !TGET(j))
			SA[bkt[chr(t, j)]++] = j;
	}
	buckets(t, bkt, K, true); /* suffixes de type S */
	for (s32 i = n - 1; i >= 0; i--) {
		s32 j = SA[i] - 1;

		if (j >= 0 && TGET(j))
			SA[--bkt[chr(t, j)]] = j;
	}
}

/*
 * Tableau de suffixes de t (n >= 2, dernier symbole = sentinelle unique et
 * minimale), symboles dans 0..K. Rend faux si la mémoire manque.
 */
static bool sais(const struct text *t, s32 *SA, s32 K)
{
	s32 n = t->n, i, j;
	u8 *ty = calloc((size_t)n / 8 + 1, 1);
	s32 *bkt = malloc(sizeof(s32) * ((size_t)K + 1));

	if (!ty || !bkt) {
		free(ty);
		free(bkt);
		return false;
	}

	TSET(n - 2, 0);
	TSET(n - 1, 1);
	for (i = n - 3; i >= 0; i--) {
		s32 a = chr(t, i), b = chr(t, i + 1);

		TSET(i, a < b || (a == b && TGET(i + 1)));
	}
	/* étape 1 : trier les sous-chaînes LMS */
	buckets(t, bkt, K, true);
	for (i = 0; i < n; i++)
		SA[i] = -1;
	for (i = 1; i < n; i++)
		if (IS_LMS(i))
			SA[--bkt[chr(t, i)]] = i;
	induce(t, ty, SA, bkt, K);

	s32 n1 = 0;

	for (i = 0; i < n; i++)
		if (IS_LMS(SA[i]))
			SA[n1++] = SA[i];
	for (i = n1; i < n; i++)
		SA[i] = -1;
	s32 name = 0, prev = -1;

	for (i = 0; i < n1; i++) {
		s32 pos = SA[i];
		bool diff = false;

		for (s32 d = 0; d < n; d++) {
			if (prev == -1 || chr(t, pos + d) != chr(t, prev + d) ||
			    TGET(pos + d) != TGET(prev + d)) {
				diff = true;
				break;
			}
			if (d > 0 && (IS_LMS(pos + d) || IS_LMS(prev + d)))
				break;
		}
		if (diff) {
			name++;
			prev = pos;
		}
		SA[n1 + pos / 2] = name - 1;
	}
	for (i = n - 1, j = n - 1; i >= n1; i--)
		if (SA[i] >= 0)
			SA[j--] = SA[i];

	/* étape 2 : problème réduit (dans la fin de SA) */
	s32 *s1 = SA + n - n1;

	if (name < n1) {
		struct text t1 = { NULL, s1, n1 };

		if (!sais(&t1, SA, name - 1)) {
			free(ty);
			free(bkt);
			return false;
		}
	} else {
		for (i = 0; i < n1; i++)
			SA[s1[i]] = i;
	}

	/* étape 3 : induire le tableau complet à partir des LMS triés */
	buckets(t, bkt, K, true);
	for (i = 1, j = 0; i < n; i++)
		if (IS_LMS(i))
			s1[j++] = i;
	for (i = 0; i < n1; i++)
		SA[i] = s1[SA[i]];
	for (i = n1; i < n; i++)
		SA[i] = -1;
	for (i = n1 - 1; i >= 0; i--) {
		j = SA[i];
		SA[i] = -1;
		SA[--bkt[chr(t, j)]] = j;
	}
	induce(t, ty, SA, bkt, K);
	free(ty);
	free(bkt);
	return true;
}

/* ------------------------------------------------------------- écriture */

struct buf {
	u8 *d;
	size_t n, cap;
	bool oom;
};

static void put(struct buf *b, const u8 *p, size_t n)
{
	if (b->oom || !n)
		return;
	if (b->n + n > b->cap) {
		size_t cap = b->cap ? b->cap : 4096;

		while (cap < b->n + n)
			cap *= 2;
		u8 *d = realloc(b->d, cap);

		if (!d) {
			b->oom = true;
			return;
		}
		b->d = d;
		b->cap = cap;
	}
	memcpy(b->d + b->n, p, n);
	b->n += n;
}

/* Entier à longueur variable du format BPS. */
static void put_num(struct buf *b, u64 v)
{
	u8 tmp[10];
	size_t n = 0;

	for (;;) {
		u8 x = v & 0x7F;

		v >>= 7;
		if (v == 0) {
			tmp[n++] = 0x80 | x;
			break;
		}
		tmp[n++] = x;
		v--;
	}
	put(b, tmp, n);
}

static unsigned int num_len(u64 v)
{
	unsigned int n = 1;

	for (v >>= 7; v; v >>= 7) {
		v--;
		n++;
	}
	return n;
}

static void put32(struct buf *b, u32 v)
{
	u8 t[4] = { (u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24) };

	put(b, t, 4);
}

/* -------------------------------------------------------- correspondances */

static size_t common(const u8 *a, const u8 *b, size_t max)
{
	size_t n = 0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	while (n + 8 <= max) {
		u64 x, y;

		memcpy(&x, a + n, 8);
		memcpy(&y, b + n, 8);
		if (x != y)
			return n + ((size_t)__builtin_ctzll(x ^ y) >> 3);
		n += 8;
	}
#endif
	while (n < max && a[n] == b[n])
		n++;
	return n;
}

struct cand {
	int mode;
	size_t len, off;
	long gain;
};

/*
 * Gain minimal (octets de cible moins octets de patch) pour préférer une
 * action à des littéraux, et seuil au-delà duquel on ne diffère plus.
 * Valeurs retenues par mesure : voir tools/CORRECTIFS_OUTILLAGE.md.
 */
#define MIN_GAIN 1
#define LAZY_MAX 64

struct ctx {
	const u8 *S, *T;
	size_t ns, nt;
	const s32 *psv, *nsv;
	size_t srel, trel; /* curseurs relatifs du format */
	long min_gain;
};

static void consider(struct cand *best, int mode, size_t len, size_t off,
		     size_t cursor)
{
	if (!len)
		return;
	u64 delta = off >= cursor ? off - cursor : cursor - off;
	long cost = (long)num_len((u64)(len - 1) << 2) +
		    (mode == SOURCE_READ ? 0 : (long)num_len(delta << 1));
	long gain = (long)len - cost;

	if (gain > best->gain || (gain == best->gain && len > best->len)) {
		best->mode = mode;
		best->len = len;
		best->off = off;
		best->gain = gain;
	}
}

/* Meilleure action possible à la position i de la cible. */
static struct cand best_at(const struct ctx *c, size_t i)
{
	struct cand b = { -1, 0, 0, -1000 };
	size_t left = c->nt - i;

	if (i < c->ns)
		consider(&b, SOURCE_READ,
			 common(c->S + i, c->T + i,
				left < c->ns - i ? left : c->ns - i),
			 i, i);
	/* suite de la dernière copie : décalage nul, donc action très courte */
	if (c->srel < c->ns)
		consider(&b, SOURCE_COPY,
			 common(c->S + c->srel, c->T + i,
				left < c->ns - c->srel ? left :
							 c->ns - c->srel),
			 c->srel, c->srel);
	if (c->trel < i)
		consider(&b, TARGET_COPY,
			 common(c->T + c->trel, c->T + i, left), c->trel,
			 c->trel);
	/* plus longues correspondances parmi toutes les occurrences utilisables */
	for (int k = 0; k < 2; k++) {
		s32 p = k ? c->nsv[i] : c->psv[i];

		if (p < 0)
			continue;
		if ((size_t)p < c->ns) {
			size_t max = c->ns - (size_t)p;

			consider(&b, SOURCE_COPY,
				 common(c->S + p, c->T + i,
					left < max ? left : max),
				 (size_t)p, c->srel);
		} else {
			size_t q = (size_t)p - c->ns; /* q < i : déjà produit */

			consider(&b, TARGET_COPY,
				 common(c->T + q, c->T + i, left), q, c->trel);
		}
	}
	return b;
}

int lp_bps_diff(const u8 *u, size_t tlen, size_t slen, const u8 *meta,
		size_t mlen, u8 **out, size_t *olen, struct lp_diff_stats *st)
{
	*out = NULL;
	*olen = 0;
	memset(st, 0, sizeof(*st));
	if (tlen + slen + 1 >= 0x7FFFFFFFu)
		return 1;
	const u8 *T = u, *S = u + tlen;
	s32 n = (s32)(tlen + slen + 1); /* + sentinelle */
	s32 *psv = NULL, *nsv = NULL;

	if (tlen) {
		s32 *SA = malloc(sizeof(s32) * (size_t)n);

		psv = malloc(sizeof(s32) * tlen);
		nsv = malloc(sizeof(s32) * tlen);
		struct text t = { u, NULL, n };

		if (!SA || !psv || !nsv || !sais(&t, SA, 256)) {
			free(SA);
			free(psv);
			free(nsv);
			return 2;
		}
		/*
		 * PSV/NSV. SA[0] est la sentinelle : elle sert de fond de pile (-1).
		 * La pile occupe le début de SA, qu'on a déjà lu (sommet < rang).
		 */
		s32 top = 0, ns = (s32)slen, nt = (s32)tlen;

		SA[0] = -1;
		for (s32 r = 1; r < n; r++) {
			s32 p = SA[r];
			s32 cur =
				p >= nt ?
					p - nt :
					p + ns; /* numéro « source puis cible » */
			while (SA[top] > cur) {
				s32 x = SA[top];

				if (x >= ns) {
					nsv[x - ns] = cur;
					psv[x - ns] = SA[top - 1];
				}
				top--;
			}
			SA[++top] = cur;
		}
		for (; top > 0; top--) {
			s32 x = SA[top];

			if (x >= ns) {
				nsv[x - ns] = -1;
				psv[x - ns] = SA[top - 1];
			}
		}
		free(SA);
	}

	struct buf b = { 0 };

	put(&b, (const u8 *)"BPS1", 4);
	put_num(&b, slen);
	put_num(&b, tlen);
	put_num(&b, mlen);
	put(&b, meta, mlen);

	struct ctx c = { S, T, slen, tlen, psv, nsv, 0, 0, MIN_GAIN };
	const char *g =
		getenv("LP_BPS_MIN_GAIN"); /* réglage, pour les mesures */
	if (g && *g)
		c.min_gain = atol(g);

	size_t i = 0, lit = 0; /* lit : début des littéraux en attente */
	bool have_next = false;
	struct cand next = { 0 };

	while (i < tlen) {
		struct cand m = have_next ? next : best_at(&c, i);

		have_next = false;
		bool take = m.mode >= 0 && m.gain >= c.min_gain;

		if (take && m.len < LAZY_MAX && i + 1 < tlen) {
			/*
			 * évaluation différée : un littéral de plus si la position
			 * suivante offre nettement mieux
			 */
			next = best_at(&c, i + 1);
			have_next = true;
			if (next.mode >= 0 && next.gain > m.gain + 1)
				take = false;
		}
		if (!take) {
			i++;
			continue;
		}
		have_next = false;
		if (i > lit) {
			put_num(&b, (u64)(i - lit - 1) << 2 | TARGET_READ);
			put(&b, T + lit, i - lit);
			st->literal += i - lit;
			st->actions++;
		}
		put_num(&b, (u64)(m.len - 1) << 2 | (u64)m.mode);
		if (m.mode == SOURCE_COPY) {
			put_num(&b, m.off >= c.srel ?
					    (u64)(m.off - c.srel) << 1 :
					    (u64)(c.srel - m.off) << 1 | 1);
			c.srel = m.off + m.len;
			st->source_copy += m.len;
		} else if (m.mode == TARGET_COPY) {
			put_num(&b, m.off >= c.trel ?
					    (u64)(m.off - c.trel) << 1 :
					    (u64)(c.trel - m.off) << 1 | 1);
			c.trel = m.off + m.len;
			st->target_copy += m.len;
		} else {
			st->source_read += m.len;
		}
		st->actions++;
		i += m.len;
		lit = i;
	}
	if (tlen > lit) {
		put_num(&b, (u64)(tlen - lit - 1) << 2 | TARGET_READ);
		put(&b, T + lit, tlen - lit);
		st->literal += tlen - lit;
		st->actions++;
	}
	free(psv);
	free(nsv);
	put32(&b, (u32)crc32(0, S, slen));
	put32(&b, (u32)crc32(0, T, tlen));
	if (!b.oom)
		put32(&b, (u32)crc32(0, b.d, b.n));
	if (b.oom) {
		free(b.d);
		return 2;
	}
	*out = b.d;
	*olen = b.n;
	return 0;
}
