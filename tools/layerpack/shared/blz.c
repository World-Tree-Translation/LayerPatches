// SPDX-License-Identifier: MIT
/*
 * Compression BLZ (« backwards LZ ») des archives PACA de Dragon Quest XI 3DS.
 *
 * Portage EXACT de dqxikit/formats/blz.py (kit de traduction DQXI) : même
 * découpage en jetons, même sérialisation, mêmes vérifications. Pour un même
 * PACK décompressé et un même nombre de jetons k, on obtient donc les mêmes
 * octets que le build : le CRC final le vérifie.
 *
 * Le compresseur du kit cherche le plus grand k tel que le flux reste
 * décodable SUR PLACE (le jeu décompresse dans le même tampon). Cette
 * recherche coûte une centaine de décodages ; elle est faite à la fabrication
 * du paquet, qui note k dans le patch. Ici on ne fait que : découpage, k
 * jetons, un décodage sur place de contrôle.
 *
 * Format PACA : "PACA" + taille décompressée (u32, en-tête compris) + corps
 * BLZ du PACK privé de ses 8 premiers octets. Le corps : préfixe brut, jetons
 * lus à l'envers, pied de 8 octets (enc_len | 8 << 24, inc_len).
 */
#include "common.h"

#include <stdlib.h>
#include <string.h>

#define MIN_M 3
#define MAX_M 18
#define MAX_D 4098
#define CHAIN_MAX 128
#define HBITS 12 /* 16 Ko : la table doit tenir dans le cache de l'ARM11 */
#define RING 8192 /* > MAX_D : assez pour remonter les chaînes utiles */

static u32 rd32(const u8 *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

static void wr32(u8 *p, u32 v)
{
	p[0] = v;
	p[1] = v >> 8;
	p[2] = v >> 16;
	p[3] = v >> 24;
}

/* ------------------------------------------------------------ décodage */

/* Décode un corps BLZ (séparé) vers dec_len octets. */
static bool blz_decode(const u8 *comp, size_t n, u8 *out, size_t dec_len)
{
	if (n < 8 || n > dec_len)
		return false;
	u32 enc_hdr = rd32(comp + n - 8), inc = rd32(comp + n - 4);
	size_t enc_len = enc_hdr & 0xFFFFFF, hdr_len = enc_hdr >> 24;

	if (enc_len > n || hdr_len > enc_len || n + inc != dec_len)
		return false;
	size_t raw = n - enc_len;

	memcpy(out, comp, raw);
	size_t rp = n - hdr_len, wp = dec_len;

	while (rp > raw) {
		u8 flags = comp[--rp];

		for (int i = 0; i < 8 && rp > raw; i++, flags <<= 1) {
			if (!(flags & 0x80)) {
				if (wp == 0)
					return false;
				out[--wp] = comp[--rp];
			} else {
				if (rp < raw + 2)
					return false;
				u8 hi = comp[rp - 1], lo = comp[rp - 2];

				rp -= 2;
				size_t len = (hi >> 4) + 3,
				       disp = ((hi & 0xF) << 8 | lo) + 3;
				if (len > wp)
					return false;
				for (size_t k = 0; k < len; k++) {
					wp--;
					if (wp + disp >= dec_len)
						return false;
					out[wp] = out[wp + disp];
				}
			}
		}
	}
	return wp == raw;
}

/*
 * Vérifie que `body` se décode SUR PLACE (comme le jeu, FUN_00502038) en
 * `expected` : c'est le contrôle qui protège la console. `work` : dec_len octets.
 */
static bool inplace_ok(const u8 *body, size_t comp, const u8 *expected,
		       size_t dec_len, u8 *work)
{
	if (comp > dec_len || comp < 8)
		return false;
	memcpy(work, body, comp);
	u32 enc_hdr = rd32(work + comp - 8), inc = rd32(work + comp - 4);
	size_t enc_len = enc_hdr & 0xFFFFFF, hdr_len = enc_hdr >> 24;

	if (enc_len > comp || hdr_len > comp)
		return false;
	size_t raw = comp - enc_len;
	size_t rp = comp - hdr_len, wp = comp + inc;

	if (wp != dec_len)
		return false;
	while (rp > raw) {
		u8 flags = work[--rp];

		for (int i = 0; i < 8; i++, flags <<= 1) {
			if (rp <= raw)
				break;
			if (!(flags & 0x80)) {
				if (wp == 0 || rp == 0)
					return false;
				rp--;
				wp--;
				work[wp] = work[rp];
			} else {
				if (rp < 2)
					return false;
				u8 hi = work[rp - 1], lo = work[rp - 2];

				rp -= 2;
				size_t len = (hi >> 4) + 3,
				       disp = ((hi & 0xF) << 8 | lo) + 3;
				for (size_t k = 0; k < len; k++) {
					if (wp == 0)
						return false;
					wp--;
					if (wp + disp >= dec_len)
						return false;
					work[wp] = work[wp + disp];
				}
			}
		}
	}
	return wp == raw && !memcmp(work, expected, dec_len);
}

static enum paca_result g_last = PACA_OK;

enum paca_result paca_last_result(void)
{
	return g_last;
}

#define FAIL(r)               \
	do {                  \
		g_last = (r); \
		goto fail;    \
	} while (0)

bool paca_decompress(const u8 *in, size_t n, u8 **out, size_t *olen)
{
	*out = NULL;
	g_last = PACA_BAD_INPUT;
	if (n < 16 || memcmp(in, "PACA", 4))
		return false;
	size_t dec = rd32(in + 4);

	if (dec < 8 || dec > PACA_MAX_SIZE)
		return false;
	u8 *o = malloc(dec);

	if (!o) {
		g_last = PACA_NO_MEMORY;
		return false;
	}
	/*
	 * une PACA décompressée est une PACK valide : on l'écrit comme telle
	 * (le jeu la lirait directement), taille identique
	 */
	memcpy(o, "PACK", 4);
	memcpy(o + 4, in + 4, 4);
	if (!blz_decode(in + 8, n - 8, o + 8, dec - 8)) {
		free(o);
		return false;
	}
	*out = o;
	*olen = dec;
	g_last = PACA_OK;
	return true;
}

/*
 * Code du jeu (ExeFS .code) compressé : même BLZ, sans en-tête, la taille
 * décompressée = taille compressée + le dernier mot du pied.
 *
 * Parcours d'un corps BLZ (buf, n) -> dec_len octets, SUR PLACE dans un
 * tampon de dec_len octets dont les n premiers sont le flux compressé (comme
 * le loader décompresse le .code). `write` faux : simple vérification, rien
 * n'est écrit. Rend BLZ_BAD si blz_decode refuserait le flux, BLZ_UNSAFE si
 * une écriture tomberait sur un octet du flux pas encore lu (le décodage sur
 * place donnerait autre chose que blz_decode), BLZ_INPLACE sinon. Mêmes
 * contrôles que blz_decode : sur place, le résultat est identique.
 */
enum {
	BLZ_BAD,
	BLZ_UNSAFE,
	BLZ_INPLACE
};

static int blz_walk(u8 *buf, size_t n, size_t dec_len, bool write)
{
	if (n < 8 || n > dec_len)
		return BLZ_BAD;
	u32 enc_hdr = rd32(buf + n - 8), inc = rd32(buf + n - 4);
	size_t enc_len = enc_hdr & 0xFFFFFF, hdr_len = enc_hdr >> 24;

	if (enc_len > n || hdr_len > enc_len || n + inc != dec_len)
		return BLZ_BAD;
	size_t raw = n - enc_len;
	size_t rp = n - hdr_len, wp = dec_len;

	while (rp > raw) {
		u8 flags = buf[--rp];

		for (int i = 0; i < 8 && rp > raw; i++, flags <<= 1) {
			if (!(flags & 0x80)) {
				if (wp == 0)
					return BLZ_BAD;
				--rp;
				if (--wp < rp)
					return BLZ_UNSAFE;
				if (write)
					buf[wp] = buf[rp];
			} else {
				if (rp < raw + 2)
					return BLZ_BAD;
				u8 hi = buf[rp - 1], lo = buf[rp - 2];

				rp -= 2;
				size_t len = (hi >> 4) + 3,
				       disp = ((hi & 0xF) << 8 | lo) + 3;
				if (len > wp || wp - 1 + disp >= dec_len)
					return BLZ_BAD; /* la première copie est la plus haute */
				if (wp - len < rp)
					return BLZ_UNSAFE;
				for (size_t k = 0; k < len; k++) {
					wp--;
					if (write)
						buf[wp] = buf[wp + disp];
				}
			}
		}
	}
	return wp == raw ? BLZ_INPLACE : BLZ_BAD;
}

/*
 * .code compressé, dans *buf (n octets, alloué par malloc/memalign), décodé
 * avec le moins de mémoire possible : sur place quand le flux le permet
 * (tampon agrandi par realloc, qui l'étend sans copie s'il est en haut du
 * tas), sinon dans un second tampon (blz_decode). Console du 2026-12-19 : le
 * .code de DQXI (3 920 924 -> 7 090 176 octets) lu au démarrage passait pour
 * « non reconnu » alors que le même contrôle le trouvait conforme à
 * l'installation : le second tampon de 7 Mo, pris EN PLUS des 3,9 Mo lus,
 * n'était pas obtenu, et l'échec de malloc se confondait avec « pas du BLZ ».
 * CD_OK : *buf contient *olen octets décodés ; CD_NOT_BLZ : *buf intact ;
 * CD_MEMORY : flux valide, mémoire refusée. Dans tous les cas, *buf reste à
 * libérer par l'appelant.
 */
enum code_dec code_decompress_buf(u8 **buf, size_t n, size_t *olen)
{
	*olen = 0;
	if (n < 8)
		return CD_NOT_BLZ;
	size_t dec = n + rd32(*buf + n - 4);

	if (dec <= n || dec > BPS_MAX_SIZE)
		return CD_NOT_BLZ;
	int w = blz_walk(*buf, n, dec, false);

	if (w == BLZ_BAD)
		return CD_NOT_BLZ;
	if (w == BLZ_INPLACE) {
		u8 *p = realloc(*buf, dec);

		if (!p)
			return CD_MEMORY;
		*buf = p;
		blz_walk(p, n, dec, true);
	} else {
		u8 *o = malloc(dec);

		if (!o)
			return CD_MEMORY;
		if (!blz_decode(*buf, n, o, dec)) {
			free(o);
			return CD_NOT_BLZ;
		}
		free(*buf);
		*buf = o;
	}
	*olen = dec;
	return CD_OK;
}

/* ------------------------------------------------------- découpage (LZ) */

/* Jeton : littéral = octet (bit 31 à 0) ; copie = 1<<31 | len<<16 | disp. */
#define TOK_MATCH 0x80000000u

/*
 * Le kit travaille sur les données inversées R ; on lit data à rebours au
 * lieu d'en faire une copie (une copie = N octets de plus en mémoire).
 */
#define RB(p) (data[M - 1 - (p)])

/*
 * Les quatre octets RB(p + 3) .. RB(p) en un accès, RB(p) en poids fort
 * (p + 4 <= M) : la comparaison de deux positions se fait mot par mot.
 */
static inline u32 word4(const u8 *data, size_t M, size_t p)
{
	u32 v;

	memcpy(&v, data + M - 4 - p, sizeof(v));
	return v;
}

static inline u32 key3(const u8 *data, size_t M, size_t p)
{
	if (p + 4 <= M)
		return word4(data, M, p) >> 8;
	return RB(p) << 16 | RB(p + 1) << 8 | RB(p + 2);
}

static inline u32 hash3(u32 k)
{
	return (k * 2654435761u) >> (32 - HBITS);
}

/* Longueur commune à partir de r et de cand (< r) ; les 3 premiers octets le sont. */
static inline size_t common_len(const u8 *data, size_t M, size_t r,
				size_t cand, size_t maxl)
{
	size_t l = MIN_M;

	while (l + 4 <= maxl) {
		u32 x = word4(data, M, r + l) ^ word4(data, M, cand + l);

		if (x)
			return l + (__builtin_clz(x) >> 3);
		l += 4;
	}
	while (l < maxl && RB(r + l) == RB(cand + l))
		l++;
	return l;
}

/*
 * Découpe `data` (lu à l'envers) en jetons, exactement comme _tokenize du kit :
 * chaîne des positions de MÊME clé de 3 octets, de la plus récente à la plus
 * ancienne, au plus 128 candidates, distance <= 4098, première plus longue.
 * Les positions de clé différente partageant l'empreinte sont sautées sans
 * compter : on parcourt la même suite de candidates que le dictionnaire du kit.
 * Pas de borne sur ces sauts : de vrais fichiers DQXI en font plusieurs
 * centaines, et toute borne change le résultat (mesuré). La fenêtre de 4 098
 * positions borne déjà chaque recherche ; un contenu fabriqué pour saturer
 * une case ne peut que ralentir l'installation, pas fausser le résultat.
 *
 * S'arrête dès que `max_tok` jetons sont produits, ou dès que les jetons
 * couvrent `stop_cover` octets (pour paca_find_k).
 */
static u32 *tokenize(const u8 *data, size_t M, size_t max_tok,
		     size_t stop_cover, size_t *ntok)
{
	size_t cap = max_tok < 4096 ? 4096 : max_tok;

	if (cap > M + 1)
		cap = M + 1;
	s32 *bhead = malloc(sizeof(s32) << HBITS);
	u16 *bprev = malloc(sizeof(u16) * RING); /* recul jusqu'à la précédente */
	u32 *tok = malloc(sizeof(u32) * cap);

	if (!bhead || !bprev || !tok) {
		free(bhead);
		free(bprev);
		free(tok);
		return NULL;
	}
	memset(bhead, 0xFF, sizeof(s32) << HBITS); /* -1 */

	size_t n = 0, r = 0;
#define INSERT(p)                                    \
	do {                                         \
		u32 h_ = hash3(key3(data, M, p));    \
		s32 b_ = bhead[h_];                  \
		size_t d_ = (p) - (size_t)b_;        \
		bprev[(p) & (RING - 1)] =            \
			b_ < 0 || d_ > MAX_D ? 0 : d_; \
		bhead[h_] = (s32)(p);                \
	} while (0)
	while (r < M && n < max_tok && r < stop_cover) {
		size_t best_l = 0, best_d = 0;

		if (r + MIN_M <= M) {
			u32 k = key3(data, M, r);
			s32 cand = bhead[hash3(k)];
			int chain = 0;
			size_t maxl = M - r < MAX_M ? M - r : MAX_M;

			while (cand >= 0 && r - (size_t)cand <= MAX_D) {
				if (key3(data, M, cand) == k) {
					if (chain >= CHAIN_MAX)
						break;
					size_t d = r - cand;
					/*
					 * un candidat ne remplace le meilleur que s'il est
					 * strictement plus long : il doit donc coïncider à
					 * l'indice best_l. Test préalable, résultat identique.
					 */
					if (d >= MIN_M &&
					    (best_l >= maxl ||
					     RB(cand + best_l) ==
						     RB(r + best_l))) {
						size_t l = common_len(data, M, r, cand,
								      maxl);

						if (l > best_l) {
							best_l = l;
							best_d = d;
							if (l == MAX_M)
								break;
						}
					}
					chain++;
				}
				u32 back = bprev[cand & (RING - 1)];

				if (!back) /* hors de la fenêtre, ou aucune */
					break;
				cand -= back;
			}
		}
		if (n == cap) { /* sans limite connue : on agrandit */
			u32 *t2 = realloc(tok, sizeof(u32) * (cap *= 2));

			if (!t2) {
				free(tok);
				tok = NULL;
				break;
			}
			tok = t2;
		}
		if (best_l >= MIN_M) {
			size_t end = r + best_l;

			for (; r < end; r++)
				if (r + MIN_M <= M)
					INSERT(r);
			tok[n++] = TOK_MATCH | best_l << 16 | best_d;
		} else {
			if (r + MIN_M <= M)
				INSERT(r);
			tok[n++] = RB(r);
			r++;
		}
	}
#undef INSERT
	free(bhead);
	free(bprev);
	*ntok = n;
	return tok;
}

#undef RB

/* Corps BLZ avec les k premiers jetons (build(k) du kit). NULL si impossible. */
static u8 *build(const u8 *data, size_t DEC, const u32 *tok, size_t k,
		 size_t *blen)
{
	size_t covered = 0, nmatch = 0;

	for (size_t i = 0; i < k; i++) {
		if (tok[i] & TOK_MATCH) {
			covered += (tok[i] >> 16) & 0x7FFF;
			nmatch++;
		} else
			covered++;
	}
	if (covered > DEC)
		return NULL;
	size_t Rr = DEC - covered;
	size_t tr = k + (k + 7) / 8 +
		    nmatch; /* drapeaux + littéraux + 2 o par copie */
	size_t enc_len = tr + 8, comp = Rr + enc_len;

	if (comp > DEC)
		return NULL; /* inc < 0 */
	u8 *b = malloc(comp);

	if (!b)
		return NULL;
	memcpy(b, data, Rr);
	/*
	 * _serialize : groupes (drapeau, corps) écrits « mémoire bas -> haut »
	 * puis tout le bloc inversé ; on écrit directement à l'envers.
	 */
	u8 *w = b + Rr + tr; /* fin de la région, on descend */

	for (size_t i = 0; i < k; i += 8) {
		u8 *flagp = --w;
		u8 flag = 0;

		for (size_t j = 0; j < 8 && i + j < k; j++) {
			u32 t = tok[i + j];

			if (t & TOK_MATCH) {
				size_t l = (t >> 16) & 0x7FFF, d = t & 0xFFFF;

				flag |= 0x80 >> j;
				*--w = ((l - 3) << 4) | (((d - 3) >> 8) & 0xF);
				*--w = (d - 3) & 0xFF;
			} else {
				*--w = t & 0xFF;
			}
		}
		*flagp = flag;
	}
	wr32(b + Rr + tr, (8u << 24) | (enc_len & 0xFFFFFF));
	wr32(b + Rr + tr + 4, (u32)(DEC - comp));
	*blen = comp;
	return b;
}

bool paca_compress_k(const u8 *pack, size_t n, u32 k, u8 **out, size_t *olen)
{
	*out = NULL;
	u32 *tok = NULL;
	u8 *body = NULL, *work = NULL;

	g_last = PACA_BAD_INPUT;
	/* PACK (ou PACA décompressée qui a gardé son en-tête, comme dans le kit) */
	if (n < 8 || n > PACA_MAX_SIZE ||
	    (memcmp(pack, "PACK", 4) && memcmp(pack, "PACA", 4)))
		return false;
	const u8 *data = pack + 8;
	size_t DEC = n - 8, ntok = 0, blen = 0;

	tok = tokenize(data, DEC, k, (size_t)-1, &ntok);
	if (!tok)
		FAIL(PACA_NO_MEMORY);
	if (k > ntok)
		FAIL(PACA_BAD_INPUT);
	body = build(data, DEC, tok, k, &blen);
	free(tok);
	tok = NULL;
	if (!body)
		FAIL(PACA_UNSAFE);
	work = malloc(DEC ? DEC : 1);
	if (!work)
		FAIL(PACA_NO_MEMORY);
	if (!inplace_ok(body, blen, data, DEC, work))
		FAIL(PACA_UNSAFE);
	free(work);
	work = NULL;
	u8 *o = malloc(8 + blen);

	if (!o)
		FAIL(PACA_NO_MEMORY);
	memcpy(o, "PACA", 4);
	wr32(o + 4, (u32)n);
	memcpy(o + 8, body, blen);
	free(body);
	*out = o;
	*olen = 8 + blen;
	g_last = PACA_OK;
	return true;
fail:
	free(tok);
	free(body);
	free(work);
	return false;
}

/*
 * Pour l'outil hôte : retrouve k tel que la compression redonne exactement
 * `paca` (fichier du build). Renvoie -1 si aucun k ne convient.
 */
long paca_find_k(const u8 *pack, size_t n, const u8 *paca, size_t plen)
{
	if (plen < 16 || memcmp(paca, "PACA", 4) || n < 8)
		return -1;
	size_t comp = plen - 8, DEC = n - 8;
	u32 enc_len = rd32(paca + plen - 8) & 0xFFFFFF;

	if (enc_len > comp)
		return -1;
	size_t covered_target = DEC - (comp - enc_len); /* = pref[k] */
	size_t ntok = 0, covered = 0;
	u32 *tok = tokenize(pack + 8, DEC, (size_t)-1, covered_target, &ntok);

	if (!tok)
		return -1;
	long k = -1;

	for (size_t i = 0; i <= ntok; i++) {
		if (covered == covered_target) {
			k = (long)i;
			break;
		}
		if (i == ntok || covered > covered_target)
			break;
		covered += (tok[i] & TOK_MATCH) ? ((tok[i] >> 16) & 0x7FFF) : 1;
	}
	free(tok);
	if (k < 0)
		return -1;
	u8 *o = NULL;
	size_t ol = 0;
	bool same = paca_compress_k(pack, n, (u32)k, &o, &ol) && ol == plen &&
		    !memcmp(o, paca, plen);
	free(o);
	return same ? k : -1;
}
