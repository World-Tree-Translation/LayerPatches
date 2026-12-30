#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tests of layerpack on a made-up game: test_layerpack.py PATH_OF_LAYERPACK"""
import json
import os
import random
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

sys.path[:0] = [os.path.join(os.path.dirname(os.path.abspath(__file__)), d) for d in ("shared", "..")]
import bps  # noqa: E402  (reference decoder, written apart from the C one)

TOOL = os.path.abspath(sys.argv[1])
TID = 0x000400000FF00000
RND = random.Random(1)
results = []


def noise(n):
    return bytes(RND.getrandbits(8) for _ in range(n))


CODE = noise(6000)
GAME = {"a.bin": noise(5000), "dir/b.bin": noise(3000), "dir/sub/c.bin": noise(2000), "dir/empty": b"", "z.bin": noise(100)}


def check(label, ok, detail=""):
    results.append(ok)
    print(("ok    " if ok else "FAIL  ") + label + ("" if ok else f"\n{detail}"))


def run(*args, stdin=None):
    return subprocess.run([TOOL, *map(str, args)], capture_output=True, text=True, encoding="utf-8", errors="replace",
                          input=stdin)


# ------------------------------------------------------------ made-up game

def align(n, a):
    return (n + a - 1) // a * a


def romfs(files):
    """IVFC image: header, master hash (zeroes), file tree."""
    dirs, metas, data = [""], [], b""
    for path in files:
        parts = path.split("/")[:-1]
        for i in range(len(parts)):
            d = "/".join(parts[:i + 1])
            if d not in dirs:
                dirs.append(d)
    none = 0xFFFFFFFF
    name = {d: d.split("/")[-1].encode("utf-16-le") for d in dirs}
    dir_off, pos = {}, 0
    for d in dirs:
        dir_off[d] = pos
        pos += 0x18 + align(len(name[d]), 4)
    file_off, pos = {}, 0
    for f in files:
        file_off[f] = pos
        pos += 0x20 + align(len(f.split("/")[-1]) * 2, 4)
    parent = lambda p: p.rpartition("/")[0]
    def following(items, item, off):
        later = [x for x in items[items.index(item) + 1:] if x and parent(x) == parent(item)]
        return off[later[0]] if item and later else none
    dir_table = b""
    for d in dirs:
        sub = [x for x in dirs if x and parent(x) == d]
        own = [f for f in files if parent(f) == d]
        dir_table += struct.pack("<6I", dir_off[parent(d)], following(dirs, d, dir_off), dir_off[sub[0]] if sub else none,
                                 file_off[own[0]] if own else none, none, len(name[d])) + name[d].ljust(align(len(name[d]), 4), b"\0")
    file_table = b""
    for f, content in files.items():
        n = f.split("/")[-1].encode("utf-16-le")
        data = data.ljust(align(len(data), 16), b"\0")
        file_table += struct.pack("<2I2Q2I", dir_off[parent(f)], following(list(files), f, file_off), len(data), len(content),
                                  none, len(n)) + n.ljust(align(len(n), 4), b"\0")
        data += content
    start = align(0x28 + len(dir_table) + len(file_table), 16)
    level3 = struct.pack("<10I", 0x28, 0x28, 0, 0x28, len(dir_table), 0x28 + len(dir_table), 0, 0x28 + len(dir_table),
                         len(file_table), start) + dir_table + file_table
    head = bytearray(0x60)
    head[:12] = b"IVFC" + struct.pack("<2I", 0x10000, 0x20)
    struct.pack_into("<I", head, 0x4C, 12)
    return bytes(head).ljust(0x1000, b"\0") + level3.ljust(start, b"\0") + data


def ncch(files, code, crypto=False):
    exefs = bytearray(0x200)
    exefs[:16] = b"icon\0\0\0\0" + struct.pack("<2I", 0, 4)
    exefs[16:32] = b".code\0\0\0" + struct.pack("<2I", 0x200, len(code))
    exefs = (bytes(exefs) + b"ICON".ljust(0x200, b"\0") + code).ljust(align(0x400 + len(code), 0x200), b"\0")
    rom = romfs(files)
    head = bytearray(0x200)
    head[0x100:0x104] = b"NCCH"
    struct.pack_into("<Q", head, 0x118, TID)
    head[0x18F] = 0 if crypto else 4
    struct.pack_into("<2I", head, 0x1A0, 1, len(exefs) // 0x200)
    struct.pack_into("<2I", head, 0x1B0, 1 + len(exefs) // 0x200, align(len(rom), 0x200) // 0x200)
    return bytes(head) + exefs + rom


def cia(content):
    sizes = (0xA00, 0x350, 0xB34)
    head = struct.pack("<I2H4IQ", 0x2020, 0, 0, *sizes, 0, len(content)).ljust(align(0x2020, 64), b"\0")
    return head + b"".join(b"x" * n + b"\0" * (align(n, 64) - n) for n in sizes) + content


def ncsd(content):
    head = bytearray(0x4000)
    head[0x100:0x104] = b"NCSD"
    struct.pack_into("<2I", head, 0x120, 0x4000 // 0x200, len(content) // 0x200)
    return bytes(head) + content


def write_tree(root, files):
    for name, data in files.items():
        path = os.path.join(root, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as h:
            h.write(data)


def package(path, files, **manifest):
    m = {"format": 1, "title_id": f"{TID:016X}", "name": "n", **manifest}
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("patch.json", json.dumps(m))
        for name, data in files.items():
            z.writestr(name, data)


def content(path):
    with zipfile.ZipFile(path) as z:
        assert z.testzip() is None
        return {i.filename: z.read(i) for i in z.infolist()}


def change(data, *edits):
    b = bytearray(data)
    for off, new in edits:
        b[off:off + len(new)] = new
    return bytes(b)


def ips(*records):
    return b"PATCH" + b"".join(struct.pack(">I", o)[1:] + struct.pack(">H", len(d)) + d for o, d in records) + b"EOF"


def apply_ips(data, patch):
    b, p = bytearray(data), 5
    while patch[p:] != b"EOF":
        off, n = int.from_bytes(patch[p:p + 3], "big"), int.from_bytes(patch[p + 3:p + 5], "big")
        b[len(b):] = b"\0" * max(0, off + n - len(b))
        b[off:off + n] = patch[p + 5:p + 5 + n]
        p += 5 + n
    return bytes(b)


# --------------------------------------------------------------- the tests

BASE_CODE = change(CODE, (100, b"translated"))
NEXT_CODE = change(CODE, (100, b"translated again"))
SHARED = change(GAME["a.bin"], (50, b"english"))
VOICED = change(SHARED, (2000, b"voice"))
NEW = {"romfs/a.bin": VOICED, "romfs/dir/b.bin": change(GAME["dir/b.bin"], (7, b"!")), "romfs/dir/sub/c.bin": GAME["dir/sub/c.bin"],
       "romfs/new/v.bin": noise(400), "romfs/z.bin": noise(100), "code.ips": ips((3000, b"hook"), (6000, b"cave" * 4)),
       "exheader.bin": noise(64)}


def base(path, version="1.1", code=BASE_CODE, shared=SHARED, **files):
    package(path, {"code.bps": bps.diff(CODE, code), "romfs/a.bin.bps": bps.diff(GAME["a.bin"], shared), "romfs/t.bin": b"text", **files},
            id="base", version=version)


def refused(label, r, word, *absent):
    left = [p for p in absent if os.path.exists(p) or os.path.exists(p + ".tmp")]
    check(label, r.returncode == 1 and word in r.stderr and not left, r.stdout + r.stderr + str(left))


def make(out, *args, game="game.cia", src="mod", pid="voices"):
    return run("make", "--game", game, "--from", src, "--id", pid, "--name", "Voices", "--version", "1", *args, out)


def test_game_formats():
    write_tree("game", {"romfs/" + k: v for k, v in GAME.items()} | {"exefs/code.bin": CODE})
    image = ncch(GAME, CODE)
    write_tree(".", {"game.cxi": image, "game.cia": cia(image), "game.3ds": ncsd(image), "locked.cia": cia(ncch(GAME, CODE, True)),
                     "cut.cxi": image[:-300], "text.cia": b"hello" * 200})
    write_tree("mod/luma/titles/%016X" % TID, NEW)
    write_tree("mod", {"README.md": b"read me"})
    made = {}
    for name in ("game.cxi", "game.cia", "game.3ds", "game"):
        r = make(name + ".zip", game=name)
        check(f"make from {name}", r.returncode == 0, r.stdout + r.stderr)
        with open(name + ".zip", "rb") as h:
            made[name] = h.read()
    check("same package from every format", len(set(made.values())) == 1)
    refused("encrypted game", make("x.zip", game="locked.cia"), "encrypted", "x.zip")
    refused("truncated game", make("x.zip", game="cut.cxi", src="mod"), "truncated", "x.zip")
    refused("not a game", make("x.zip", game="text.cia"), "is not a .cia", "x.zip")
    refused("missing game", make("x.zip", game="none.cia"), "cannot open", "x.zip")
    refused("existing output", make("game.zip"), "already exists")
    for path in (os.path.abspath("p1/q/out.zip").replace(os.sep, "/"), os.path.join(os.getcwd(), "p2", "q", "out.zip")):
        r = make(path)
        check("full output path, missing folders created", r.returncode == 0 and os.path.isfile(path), r.stdout + r.stderr)


def test_plain():
    c = content("game.cia.zip")
    m = json.loads(c["patch.json"])
    check("plain package: larger code needs a recent Luma3DS", m["format"] == 2 and m["min_luma"] == "13.5" and "requires" not in m, str(m))
    check("plain package: differences only", bps.apply(GAME["a.bin"], c["romfs/a.bin.bps"]) == VOICED and "romfs/a.bin" not in c)
    check("plain package: unchanged file left out", not any("c.bin" in n for n in c))
    check("plain package: new and unrelated files whole", c["romfs/new/v.bin"] == NEW["romfs/new/v.bin"] and c["romfs/z.bin"] == NEW["romfs/z.bin"])
    check("plain package: notice kept", c["README.md"] == b"read me")
    write_tree("full", {"code.bin": NEXT_CODE})
    r = make("full.zip", src="full")
    c = content("full.zip") if r.returncode == 0 else {"code.bps": b""}
    check("complete code becomes code.bps", r.returncode == 0 and bps.apply(CODE, c["code.bps"]) == NEXT_CODE and not bps.metadata(c["code.bps"])
          and json.loads(c["patch.json"])["format"] == 1, r.stdout + r.stderr)


def test_addon():
    base("base.zip")
    r = make("addon.zip", "--base", "base.zip")
    check("make an add-on", r.returncode == 0, r.stdout + r.stderr)
    c = content("addon.zip")
    m = json.loads(c["patch.json"])
    check("add-on: names its base and its code", m["format"] == 2 and
          m["requires"] == {"id": "base", "versions": [{"version": "1.1", "code_crc": zlib.crc32(BASE_CODE)}]}, str(m))
    meta = json.loads(bps.metadata(c["romfs/a.bin.bps"]))
    check("add-on: shared file compared with the base", meta == {"from": "base", "size": len(VOICED), "crc": zlib.crc32(VOICED)}
          and bps.apply(SHARED, c["romfs/a.bin.bps"]) == VOICED, str(meta))
    check("add-on: other file compared with the game", not bps.metadata(c["romfs/dir/b.bin.bps"]))
    check("check accepts it", run("check", "--game", "game", "--base", "base.zip", "addon.zip").returncode == 0)
    refused("check without its base", run("check", "--game", "game", "addon.zip"), "needs the package of base")
    target = change(BASE_CODE, (0, b"\1"), (5000, noise(300))) + noise(70000)
    write_tree("bin", {"code.bin": target, "romfs/n": b"n"})
    r = make("bin.zip", "--base", "base.zip", src="bin")
    check("complete code becomes code.ips", r.returncode == 0 and apply_ips(BASE_CODE, content("bin.zip")["code.ips"]) == target, r.stderr)
    write_tree("two", {"code.bps": bps.diff(CODE, NEXT_CODE)})
    refused("code.bps refused in an add-on", make("x.zip", "--base", "base.zip", src="two"), "cannot be combined", "x.zip")
    refused("add-on on an add-on", make("x.zip", "--base", "addon.zip", pid="other"), "itself an add-on", "x.zip")
    refused("id of the base", make("x.zip", "--base", "base.zip", pid="base"), "is the one of the base", "x.zip")
    refused("bad id", make("x.zip", pid="Voices !"), "not valid", "x.zip")
    write_tree("same", {"romfs/a.bin": SHARED})
    refused("nothing new", make("x.zip", "--base", "base.zip", src="same"), "nothing differs", "x.zip")
    write_tree("accent", {"romfs/\u00e9.bin": b"x"})
    refused("file name refused by the console", make("x.zip", src="accent"), "refuses this file name", "x.zip")


def test_eof_offset():
    """No IPS record may start at 0x454F46, which reads as the end mark."""
    code = bytes(0x455000)
    write_tree("big", {"romfs/a.bin": b"a", "code.bin": code})
    package("bigbase.zip", {"code.bps": bps.diff(code, change(code, (1, b"x")))}, id="base", version="1")
    write_tree("eof", {"code.bin": change(code, (1, b"x"), (0x454F46, b"yz"))})
    r = make("eof.zip", "--base", "bigbase.zip", game="big", src="eof")
    c = content("eof.zip") if r.returncode == 0 else {"code.ips": b"PATCHEOF"}
    check("code.ips: record moved before the end mark", b"EOF\0" not in c["code.ips"][:-3]
          and apply_ips(change(code, (1, b"x")), c["code.ips"]) == change(code, (1, b"x"), (0x454F46, b"yz")), r.stderr)


def rebase(out, new, *args):
    return run("rebase", "--game", "game.cia", "--old-base", "base.zip", "--new-base", new, *args, "addon.zip", out)


def test_rebase():
    base("next.zip", "1.2", NEXT_CODE, **{"romfs/t2.bin": b"more"})
    r = rebase("moved.zip", "next.zip")
    old, new = content("addon.zip"), content("moved.zip") if r.returncode == 0 else {}
    versions = json.loads(new.get("patch.json", b"{}")).get("requires", {}).get("versions")
    check("rebase: accepts both versions", versions == [{"version": "1.1", "code_crc": zlib.crc32(BASE_CODE)},
                                                        {"version": "1.2", "code_crc": zlib.crc32(NEXT_CODE)}], r.stdout + r.stderr)
    check("rebase: files untouched", {k: v for k, v in old.items() if k != "patch.json"} == {k: v for k, v in new.items() if k != "patch.json"})
    refused("rebase: version already accepted", rebase("x.zip", "base.zip"), "already accepts", "x.zip")
    cases = {
        "shared file changed": (dict(shared=change(SHARED, (9, b"#"))), "romfs/a.bin"),
        "file now changed by the base": ({"romfs/new/v.bin": b"theirs"}, "romfs/new/v.bin"),
        "same bytes of code": (dict(code=change(BASE_CODE, (3001, b"@"))), "code.bin"),
        "code added at the same place": (dict(code=BASE_CODE + b"\0" * 8), "code.bin"),
    }
    for i, (label, (kw, name)) in enumerate(cases.items()):
        base(f"c{i}.zip", "1.2", **kw)
        r = rebase(f"r{i}.zip", f"c{i}.zip")
        check(f"rebase conflict: {label}", r.returncode == 2 and "conflict" in r.stdout and not os.path.exists(f"r{i}.zip")
              and os.path.isfile(f"r{i}.zip.conflicts/new-base/{name}"), r.stdout + r.stderr)
    base("fixed.zip", "1.2", shared=change(SHARED, (9, b"#")))
    refused("rebase: wrong old base", run("rebase", "--game", "game.cia", "--old-base", "fixed.zip", "--new-base", "next.zip", "addon.zip", "x.zip"),
            "does not accept", "x.zip")


def test_damage():
    """No damaged input may crash the tool: it stops with a message."""
    bad = []
    for name in ("addon.zip", "base.zip", "game.cxi"):
        with open(name, "rb") as h:
            good = h.read()
        for i in range(60):
            b = bytearray(good)
            where = range(0x100, 0x1C0) if name == "game.cxi" and i % 2 else range(len(b))
            for _ in range(3):
                b[RND.choice(where)] = RND.getrandbits(8)
            write_tree(".", {"damaged": bytes(b[:RND.randrange(len(b))]) if i % 5 == 0 else bytes(b)})
            args = {"addon.zip": ("game.cxi", "base.zip", "damaged"), "base.zip": ("game.cxi", "damaged", "addon.zip"),
                    "game.cxi": ("damaged", "base.zip", "addon.zip")}[name]
            r = run("check", "--game", args[0], "--base", args[1], args[2])
            if r.returncode not in (0, 1) or "Sanitizer" in r.stderr or (r.returncode and "error:" not in r.stderr):
                bad.append((name, i, r.returncode, r.stderr[-600:]))
    check("damaged files: 180 cases, always a message", not bad, str(bad[:2]))


def test_guided():
    answers = ["9", "", " 1", '"game.cia"', "base.zip", "mod", "My voices", "my-voices", "1.0", "", "", "guided.zip", ""]
    r = run(stdin="\n".join(answers) + "\n")
    m = json.loads(content("guided.zip")["patch.json"]) if r.returncode == 0 else {}
    check("questions instead of options", m.get("id") == "my-voices" and "author" not in m and m["requires"]["id"] == "base", r.stdout + r.stderr)
    ask = lambda *lines: run(stdin="\n".join(lines) + "\n\n")
    r = ask("2", "game.cia", "addon.zip", "base.zip")
    check("questions: check", r.returncode == 0 and "rebuilt and checked" in r.stdout, r.stdout + r.stderr)
    refused("questions: check against another version", ask("2", "game.cia", "addon.zip", "next.zip"), "does not accept base 1.2 yet")
    r = ask("3", "game.cia", "addon.zip", "base.zip", "next.zip", "asked.zip")
    check("questions: new version of the base", r.returncode == 0 and content("asked.zip") == content("moved.zip"), r.stdout + r.stderr)
    r = ask("3", "game.cia", "addon.zip", "base.zip", "c0.zip", "asked0.zip")
    check("questions: conflict with the new version", r.returncode == 2 and "conflict" in r.stdout and not os.path.exists("asked0.zip"), r.stdout)
    r = run("make", "--game")
    refused("bad title id", make("x.zip", "--title-id", "1234", game="game"), "16 hexadecimal digits", "x.zip")
    refused("option without a value", r, "needs a value")
    refused("unknown option", run("make", "--gmae", "x"), "unknown option")


def main():
    with tempfile.TemporaryDirectory() as d:
        os.chdir(d)
        for test in (test_game_formats, test_plain, test_addon, test_eof_offset, test_rebase, test_damage, test_guided):
            test()
        os.chdir(os.path.dirname(TOOL))
    print(f"{sum(results)}/{len(results)} checks passed")
    return not all(results)


if __name__ == "__main__":
    sys.exit(main())
