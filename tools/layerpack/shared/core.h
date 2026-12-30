/* SPDX-License-Identifier: MIT */
/*
 * Cœur de LayerPatches sans dépendance à la 3DS : limites, règles de chemins,
 * BPS, BLZ/PACA. Inclus par l'application (common.h), par l'outil hôte
 * (tools/host/common.h) et par les tests hôte : une seule définition, pas de
 * copie qui dérive.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * ------------------------------------------------------------- limites
 * Mesurées pour une Old 3DS (application 64 Mo, tas linéaire réduit à 4 Mo
 * dans ui/main.cpp : environ 59 Mo pour malloc). docs/FORMAT.md les reprend et
 * make_layerpatch.py refuse au-delà.
 */
#define BPS_MAX_SIZE (16u * 1024 * 1024) /* original et résultat d'un BPS */
#define PACA_MAX_SIZE \
	(8u * 1024 * 1024) /* PACK décompressé (source et cible) */
#define MAX_ZIP_ENTRIES 20000u
#define MAX_TOTAL_SIZE (2ull * 1024 * 1024 * 1024)
#define MAX_PATH_BYTES 200
#define MAX_PATH_DEPTH 16
#define MAX_JSON_DEPTH 8

/*
 * --------------------------------------------------------------- chemins
 * Règles d'un chemin relatif à luma/titles/<TID>/ (docs/FORMAT.md) :
 * ASCII imprimable seulement, ni absolu ni vide, pas de \ : * ? " < > |,
 * segments non vides, ni « . » ni « .. », pas de point ou d'espace final,
 * au plus 16 segments et 200 octets. Jumelle Python : tools/make_layerpatch.py.
 */
bool lp_path_ok(const char *p);

/*
 * Icône, bannière et notice du titre (fichiers lus par le module content_redir
 * de luma-homepatch) : installés à la racine de luma/titles/<TID>/, patchables
 * par <nom>.bps. Jumelle Python : tools/lp_rules.py (META_FILES).
 */
enum meta_kind {
	META_ICON,
	META_BANNER,
	META_MANUAL,
	META_COUNT
};

extern const char *const META_NAMES[META_COUNT];
/*
 * META_ICON, META_BANNER ou META_MANUAL pour exactement "icon.bin",
 * "banner.bin" ou "manual.bin" ; -1 sinon.
 */
int lp_meta_kind(const char *target);

/*
 * Compare deux versions numériques pointées (« 1 », « 1.2 », « 1.2.10 » :
 * chiffres et points, au plus 9 chiffres par nombre, 1.2 == 1.2.0) : -1, 0
 * ou 1. LP_VER_UNORDERED si l'une des deux est d'une autre forme (version
 * libre) : on ne sait pas laquelle est la plus récente.
 */
#define LP_VER_UNORDERED 2
int lp_version_cmp(const char *a, const char *b);

/*
 * Profondeur d'imbrication d'un texte JSON (crochets et accolades hors
 * chaînes) : refuser avant jansson, dont l'analyse est récursive.
 */
bool lp_json_depth_ok(const char *buf, size_t len, int max_depth);

/*
 * Remplace sur place les caractères de contrôle (sauf \n si keep_nl) par des
 * espaces : une chaîne de manifeste ne doit pas piloter la console.
 */
void lp_sanitize(char *s, bool keep_nl);

/* ------------------------------------------------------------------ BPS */

enum bps_result {
	BPS_OK,
	BPS_BAD_PATCH,
	BPS_WRONG_SOURCE,
	BPS_BAD_RESULT,
	BPS_TOO_BIG,
	BPS_NO_MEMORY
};

enum bps_result bps_header(const uint8_t *patch, size_t plen,
			   uint64_t *src_size, uint64_t *dst_size,
			   uint32_t *dst_crc);
enum bps_result bps_metadata(const uint8_t *patch, size_t plen,
			     const uint8_t **meta, size_t *mlen);
/* Applique `patch` à `src` ; *out est alloué (malloc) en cas de succès. */
enum bps_result bps_apply(const uint8_t *src, size_t slen, const uint8_t *patch,
			  size_t plen, uint8_t **out, size_t *olen);

/* --------------------------------------------------------- BLZ / PACA */

/*
 * Archives PACA (BLZ) de Dragon Quest XI : portage exact du compresseur du kit.
 * Les fonctions rendent vrai/faux ; paca_last_result() dit pourquoi le
 * dernier appel a échoué (mémoire, entrée invalide, flux non sûr sur place).
 */
enum paca_result {
	PACA_OK,
	PACA_BAD_INPUT,
	PACA_NO_MEMORY,
	PACA_UNSAFE
};

bool paca_decompress(const uint8_t *in, size_t n, uint8_t **out, size_t *olen);

/* ExeFS .code compressé, décodé dans son propre tampon (sur place si possible). */
enum code_dec {
	CD_OK,
	CD_NOT_BLZ,
	CD_MEMORY
};

enum code_dec code_decompress_buf(uint8_t **buf, size_t n, size_t *olen);
bool paca_compress_k(const uint8_t *pack, size_t n, uint32_t k, uint8_t **out,
		     size_t *olen);
long paca_find_k(const uint8_t *pack, size_t n, const uint8_t *paca,
		 size_t plen);
enum paca_result paca_last_result(void);

#ifdef __cplusplus
}
#endif
