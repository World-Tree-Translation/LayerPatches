#!/usr/bin/env python3
"""Format BPS (patch binaire de byuu/Near) : décodeur de RÉFÉRENCE et
encodeur de secours.

Les patches des paquets sont fabriqués par l'encodeur C à tableau de suffixes
(tools/host/bps_diff.c, `lp_host bps-diff`) ; ce module les relit avec un
décodeur écrit séparément (`apply`), aussi strict que celui de la console.
L'encodeur d'ici (`diff`, glouton à empreintes de 8 octets) reste utilisable
en secours (make_layerpatch.py --encoder python) : patches plus gros, 140
octets de mémoire par octet d'entrée, à réserver aux petits fichiers.

Structure d'un patch :
    "BPS1"  taille source (varint)  taille cible (varint)  taille méta (varint)  méta
    actions...  CRC32 source  CRC32 cible  CRC32 du patch (sans ces 4 derniers octets)

Chaque action est un varint (longueur-1) << 2 | mode :
    0 SourceRead  : copie source[pos_cible...] (même position que la sortie)
    1 TargetRead  : octets littéraux qui suivent dans le patch
    2 SourceCopy  : copie depuis source[curseur_source + delta signé]
    3 TargetCopy  : copie depuis la sortie déjà écrite[curseur_cible + delta signé]

Le CRC de la source permet au décodeur de refuser un fichier d'origine qui
n'est pas le bon (autre version du jeu) : rien n'est produit dans ce cas.

usage : bps.py diff SOURCE CIBLE PATCH | bps.py apply SOURCE PATCH CIBLE
"""
import struct
import sys
import zlib

MAGIC = b"BPS1"
SOURCE_READ, TARGET_READ, SOURCE_COPY, TARGET_COPY = range(4)
K = 8            # longueur des empreintes de recherche
MIN_COPY = 12    # en dessous, une copie coûte plus que des littéraux


class BPSError(Exception):
    pass


def _enc(n: int) -> bytes:
    out = bytearray()
    while True:
        x = n & 0x7F
        n >>= 7
        if n == 0:
            out.append(0x80 | x)
            return bytes(out)
        out.append(x)
        n -= 1


def _signed(delta: int) -> bytes:
    return _enc((abs(delta) << 1) | (1 if delta < 0 else 0))


def _match_len(a: bytes, ai: int, b: bytes, bi: int, limit: int) -> int:
    """Longueur commune de a[ai:] et b[bi:], au plus `limit` (comparaison par blocs)."""
    n, step = 0, 256
    while n < limit:
        s = min(step, limit - n)
        if a[ai + n:ai + n + s] == b[bi + n:bi + n + s]:
            n += s
            continue
        if s == 1:
            break
        step = max(1, s // 2)
    return n


def diff(source: bytes, target: bytes, metadata: bytes = b"") -> bytes:
    """Encodeur glouton : à chaque position, la plus longue des correspondances
    « même position dans la source », « ailleurs dans la source » ou « plus tôt
    dans la cible » ; sinon octet littéral."""
    index = {}
    for i in range(0, len(source) - K + 1):
        index.setdefault(source[i:i + K], i)       # première occurrence
    tindex = {}

    out = bytearray(MAGIC)
    out += _enc(len(source)) + _enc(len(target)) + _enc(len(metadata)) + metadata
    src_rel = tgt_rel = 0
    literal_start = None
    i, n = 0, len(target)

    def flush(end):
        nonlocal literal_start
        if literal_start is not None and end > literal_start:
            out.extend(_enc(((end - literal_start - 1) << 2) | TARGET_READ))
            out.extend(target[literal_start:end])
        literal_start = None

    while i < n:
        best_len, best_mode, best_off = 0, None, 0
        if i < len(source):
            l = _match_len(source, i, target, i, min(len(source) - i, n - i))
            if l >= best_len:
                best_len, best_mode = l, SOURCE_READ
        key = target[i:i + K]
        if len(key) == K:
            j = index.get(key)
            if j is not None:
                l = _match_len(source, j, target, i, min(len(source) - j, n - i))
                if l > best_len:
                    best_len, best_mode, best_off = l, SOURCE_COPY, j
            j = tindex.get(key)
            if j is not None:
                l = _match_len(target, j, target, i, n - i)
                if l > best_len:
                    best_len, best_mode, best_off = l, TARGET_COPY, j
        need = 4 if best_mode == SOURCE_READ else MIN_COPY
        if best_len >= need:
            flush(i)
            out += _enc(((best_len - 1) << 2) | best_mode)
            if best_mode == SOURCE_COPY:
                out += _signed(best_off - src_rel)
                src_rel = best_off + best_len
            elif best_mode == TARGET_COPY:
                out += _signed(best_off - tgt_rel)
                tgt_rel = best_off + best_len
            end = i + best_len
            for p in range(i, min(end, n - K + 1), 1 if best_len < 64 else 8):
                tindex.setdefault(target[p:p + K], p)
            i = end
        else:
            if literal_start is None:
                literal_start = i
            if len(key) == K:
                tindex.setdefault(key, i)
            i += 1
    flush(n)
    out += struct.pack("<II", zlib.crc32(source), zlib.crc32(target))
    out += struct.pack("<I", zlib.crc32(out))
    return bytes(out)


def _dec_in(buf: bytes, pos: int, end: int):
    """Entier à longueur variable lu dans buf[pos:end], avec les mêmes bornes
    que le décodeur de la console (source/bps.c, rd_varint) : il doit se
    terminer avant `end`, et un entier de plus de 9 octets est refusé."""
    data, shift = 0, 1
    while pos < end:
        x = buf[pos]
        pos += 1
        data += (x & 0x7F) * shift
        if x & 0x80:
            return data, pos
        shift <<= 7
        data += shift
        if shift > (1 << 56):
            raise BPSError("entier trop long")
    raise BPSError("entier tronqué")


def _open(patch: bytes):
    """Contrôles d'en-tête : (taille source, taille cible, métadonnées, début
    des actions, fin des actions). Mêmes refus que source/bps.c."""
    if len(patch) < 4 + 3 + 12 or patch[:4] != MAGIC:
        raise BPSError("pas un patch BPS")
    end = len(patch) - 12
    ss, p = _dec_in(patch, 4, end)
    ts, p = _dec_in(patch, p, end)
    ms, p = _dec_in(patch, p, end)
    if ms > end - p:
        raise BPSError("métadonnées plus longues que le patch")
    return ss, ts, patch[p:p + ms], p + ms, end


def header(patch: bytes):
    """(taille source, taille cible, CRC source, CRC cible) sans appliquer."""
    ss, ts, _, _, _ = _open(patch)
    crc_s, crc_t = struct.unpack("<II", patch[-12:-4])
    return ss, ts, crc_s, crc_t


def metadata(patch: bytes) -> bytes:
    """Métadonnées du patch (octets bruts ; vides s'il n'y en a pas)."""
    return _open(patch)[2]


def actions(patch: bytes):
    """Itère sur les actions sans les appliquer : (mode, longueur, position
    des octets littéraux dans le patch | décalage relatif | None). Mêmes
    bornes que le décodage ; sert aux statistiques (bps_stats.py)."""
    _, ts, _, p, end = _open(patch)
    o = 0
    while p < end:
        d, p = _dec_in(patch, p, end)
        mode, length = d & 3, (d >> 2) + 1
        if length > ts - o:
            raise BPSError("action hors de la cible")
        arg = None
        if mode == TARGET_READ:
            if length > end - p:
                raise BPSError("littéral qui déborde sur le pied du patch")
            arg = p
            p += length
        elif mode != SOURCE_READ:
            d, p = _dec_in(patch, p, end)
            arg = -(d >> 1) if d & 1 else d >> 1
        yield mode, length, arg
        o += length
    if o != ts:
        raise BPSError("la cible n'est pas entièrement décrite")


def apply(source: bytes, patch: bytes) -> bytes:
    """Décodeur de RÉFÉRENCE, indépendant de source/bps.c et aussi strict que
    lui : chaque patch fabriqué est relu par les deux. Seule différence
    voulue : pas de plafond de taille (celui de la console est une limite de
    mémoire, pas une règle du format)."""
    ss, ts, _, p, end = _open(patch)
    crc_s, crc_t, crc_p = struct.unpack("<III", patch[-12:])
    if zlib.crc32(patch[:-4]) != crc_p:
        raise BPSError("patch corrompu (CRC du patch)")
    if len(source) != ss or zlib.crc32(source) != crc_s:
        raise BPSError("fichier d'origine différent de celui attendu")
    out = bytearray()
    src_rel = tgt_rel = 0
    while p < end:
        d, p = _dec_in(patch, p, end)
        mode, length = d & 3, (d >> 2) + 1
        o = len(out)
        if length > ts - o:
            raise BPSError("action hors de la cible")
        if mode == SOURCE_READ:
            if o + length > len(source):
                raise BPSError("lecture hors de la source")
            out += source[o:o + length]
        elif mode == TARGET_READ:
            if length > end - p:
                raise BPSError("littéral qui déborde sur le pied du patch")
            out += patch[p:p + length]
            p += length
        else:
            d, p = _dec_in(patch, p, end)
            delta = -(d >> 1) if d & 1 else d >> 1
            if mode == SOURCE_COPY:
                src_rel += delta
                if src_rel < 0 or src_rel + length > len(source):
                    raise BPSError("copie hors de la source")
                out += source[src_rel:src_rel + length]
                src_rel += length
            else:
                tgt_rel += delta
                if tgt_rel < 0 or tgt_rel >= o:
                    raise BPSError("copie hors de la cible")
                if tgt_rel + length <= o:
                    out += out[tgt_rel:tgt_rel + length]
                else:
                    # recouvrement : la copie répète le motif out[tgt_rel:o]
                    period = o - tgt_rel
                    motif = bytes(out[tgt_rel:o])
                    out += (motif * (length // period + 1))[:length]
                tgt_rel += length
    if len(out) != ts:
        raise BPSError("la cible n'est pas entièrement décrite")
    if zlib.crc32(out) != crc_t:
        raise BPSError("résultat incorrect (CRC de la cible)")
    return bytes(out)


def main():
    if len(sys.argv) != 5 or sys.argv[1] not in ("diff", "apply"):
        sys.exit(__doc__)
    a = open(sys.argv[2], "rb").read()
    b = open(sys.argv[3], "rb").read()
    out = diff(a, b) if sys.argv[1] == "diff" else apply(a, b)
    open(sys.argv[4], "wb").write(out)


if __name__ == "__main__":
    main()
