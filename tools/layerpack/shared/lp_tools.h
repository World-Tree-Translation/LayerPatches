/* SPDX-License-Identifier: MIT */
/*
 * Déclarations propres à l'outillage hôte (lp_host) : ce qui n'existe pas sur
 * la console. Les limites, les règles de chemins, BPS et PACA viennent de
 * source/core.h (par common.h) : une seule définition.
 */
#pragma once
#include "common.h"
#include <stddef.h>

/* Compte rendu de l'encodeur BPS (bps_diff.c). */
struct lp_diff_stats {
	size_t actions; /* nombre d'actions écrites */
	size_t literal; /* octets transportés tels quels (TargetRead) */
	size_t source_read; /* octets repris à la même position de l'original */
	size_t source_copy; /* octets copiés d'ailleurs dans l'original */
	size_t target_copy; /* octets copiés de la cible déjà produite */
};

/*
 * Encodeur BPS à tableau de suffixes.
 *
 * `u` contient la CIBLE (tlen octets) suivie de la SOURCE (slen octets), dans
 * un seul bloc : c'est l'ordre dans lequel le tableau de suffixes est
 * construit (voir bps_diff.c). `meta` : métadonnées du patch (peut être vide).
 * Rend 0 et un patch alloué par malloc dans *out, ou :
 *   1 = entrée trop grosse pour des index de 32 bits, 2 = mémoire insuffisante.
 * Mémoire de pointe : environ 5 octets par octet d'entrée pendant le tri,
 * puis 4 x (slen + tlen) + 8 x tlen pendant le calcul des correspondances
 * (soit 8 à 9 octets par octet d'entrée, bloc `u` compris).
 */
int lp_bps_diff(const u8 *u, size_t tlen, size_t slen, const u8 *meta,
		size_t mlen, u8 **out, size_t *olen, struct lp_diff_stats *st);

/* Statistiques d'un patch (bps_stats.c). */
struct lp_patch_stats {
	u64 target; /* taille de la cible */
	u64 actions;
	u64 literal; /* octets littéraux */
	u64 lit_existing; /* dont : couverts par une fenêtre de W octets présente dans l'original */
	u64 lit_short; /* dont : littéraux de moins de W octets (indécidables) */
};

/*
 * `src` : le fichier auquel le patch s'applique. Rend 0, 1 (patch invalide ou
 * qui ne correspond pas à src) ou 2 (mémoire). Mémoire : 8 octets par octet
 * de src.
 */
int lp_bps_stats(const u8 *src, size_t slen, const u8 *patch, size_t plen,
		 size_t w, struct lp_patch_stats *st);
