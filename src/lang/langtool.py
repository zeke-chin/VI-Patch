#!/usr/bin/env python3
"""Check a VI-Patch menu language file against the names pool in patches.h (same rules as lang.h).

    python3 lang/langtool.py lang/zh-Hans.txt          (run from src/)

Reports keys the menu does not have, keys left in English, and whether all texts fit the pool's string area
(if not, the payload keeps English for the texts that grow most, as listed here).
"""
import os
import re
import struct
import sys

NP_RVA = 0x9ECA400
NP_VA = 0x400000 + NP_RVA


def joaat(s):
    h = 0
    for c in s.encode():
        h = (h + c) & 0xFFFFFFFF
        h = (h + (h << 10)) & 0xFFFFFFFF
        h ^= h >> 6
    h = (h + (h << 3)) & 0xFFFFFFFF
    h ^= h >> 11
    return (h + (h << 15)) & 0xFFFFFFFF


def load_pool(patches_h):
    t = open(patches_h, encoding="utf-8").read()
    blk = t[t.index("g_names[] = {"):]
    blk = blk[:blk.index("};")]
    rows = {int(r, 16): bytes.fromhex(nw)
            for r, _n, _o, nw in re.findall(r'\{0x([0-9a-f]+), (\d+), "([0-9a-f]*)", ?"([0-9a-f]*)"\}', blk)}
    pool, at = b"", NP_RVA
    while at in rows:
        pool += rows[at]
        at += len(rows[at])
    cnt = struct.unpack_from("<Q", pool, 0)[0]
    entries = []                                   # (hash, english)
    lo = len(pool)
    for i in range(cnt):
        h, _, ob = struct.unpack_from("<IIQ", pool, 8 + 16 * i)
        so = struct.unpack_from("<Q", pool, ob - NP_VA + 8)[0] - NP_VA
        entries.append((h, pool[so:pool.index(b"\0", so)]))
        lo = min(lo, so)
    return entries, len(pool) - lo


def load_lang(path):
    out, problems = {}, []
    with open(path, encoding="utf-8-sig") as f:
        for no, line in enumerate(f, 1):
            line = line.rstrip("\r\n")
            s = line.lstrip(" \t")
            if not s or s.startswith("#") or "=" not in s:
                continue
            k, v = s.split("=", 1)
            k, v = k.rstrip(" \t"), v.strip(" \t")
            if not k or not v:
                continue
            if any(ord(c) < 0x20 for c in v):
                problems.append(f"line {no}: control character, ignored by the payload")
                continue
            if len(line.encode()) >= 1023:
                problems.append(f"line {no}: longer than 1022 bytes, ignored by the payload")
                continue
            h = int(k[2:], 16) if k[:2].lower() == "0x" else joaat(k)
            out[h] = (k, v.encode())
    return out, problems


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    here = os.path.dirname(os.path.abspath(__file__))
    entries, room = load_pool(os.path.join(here, "..", "patches.h"))
    lang, problems = load_lang(sys.argv[1])
    hashes = {h for h, _ in entries}

    for p in problems:
        print("!", p)
    for h, (k, _) in lang.items():
        if h not in hashes:
            print(f"! {k}: not a menu label, ignored")
    english = [h for h, _ in entries if h not in lang]
    if english:
        print(f"{len(english)} text(s) stay English:", ", ".join(f"{h:08x}" for h in english))

    use = {h for h, _ in entries if h in lang}
    eng = dict(entries)
    need = sum(len(lang[h][1]) if h in use else len(eng[h]) for h, _ in entries) + len(entries)
    while need > room:
        grow = {h: len(lang[h][1]) - len(eng[h]) for h in use}
        h = max(grow, key=grow.get)
        if grow[h] <= 0:
            sys.exit("the English texts alone do not fit")
        print(f"! no room for {lang[h][0]} (+{grow[h]} bytes): the payload keeps its English")
        use.discard(h)
        need -= grow[h]
    print(f"{len(use)} of {len(entries)} texts translated, {need} of {room} bytes used")
    return 0 if len(use) == len([h for h, _ in entries if h in lang]) and not problems else 1


if __name__ == "__main__":
    sys.exit(main())
