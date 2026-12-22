#!/usr/bin/env python3
"""Offline payload check. Requires capstone. Pass vi-patch.elf to verify the compiled menu too."""
import re
import struct
import sys
from pathlib import Path

import capstone as cs
from lang.langtool import NP_RVA, NP_VA, load_lang, load_pool

HERE = Path(__file__).resolve().parent
BASE = 0x400000
LO, HI = 0x9EC8EC0, 0x9ECC000
XRS = {0xA7A35B, 0xA7A44C, 0xA78625, 0x196C03C}
MD = cs.Cs(cs.CS_ARCH_X86, cs.CS_MODE_64)
MD.detail = True


def require(ok, msg):
    if not ok:
        sys.exit("LPZ check failed: " + msg)


def check_address(value, where, size=1):
    for base in (0, BASE):
        require(value + size <= base + LO or value >= base + HI,
                f"{where}: {value:#x} + {size} intersects LPZ")


def scan(data, where):
    for off in range(len(data) - 3):
        check_address(struct.unpack_from("<I", data, off)[0], f"{where}+{off:#x}")


def disassemble(start, data):
    scan(data, hex(start))
    # npcstrip/link.ld appends .rodata after .text (three floats in the current build).
    if start == 0xE804000 and data.endswith(struct.pack("<fff", 400, 900, 32)):
        data = data[:-12]
    end = start
    refs = {}
    for ins in MD.disasm(data, start):
        end = ins.address + ins.size
        for op in ins.operands:
            if op.type == cs.CS_OP_MEM and op.mem.base == cs.x86.X86_REG_RIP:
                target = end + op.mem.disp
                check_address(target, hex(ins.address), op.size)
                refs[ins.address] = target
            if op.type == cs.CS_OP_IMM:
                check_address(op.imm, hex(ins.address))
    require(not any(data[end - start:]), f"undecoded code at {end:#x}")
    return refs


def patch_tables(source):
    arrays = re.findall(r'static const struct pline (\w+)\[\] = \{(.*?)\n\};', source, re.S)
    rx = r'\{\s*(0x\w+),\s*(\d+),\s*"([0-9a-fA-F]+)",\s*"([0-9a-fA-F]+)"\s*\}'
    groups = {}
    for name, body in arrays:
        body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
        rows = re.findall(rx, body)
        require(rows and len(rows) == body.count("{"), f"unparsed rows in {name}")
        if name == "g_names":
            require([int(row[0], 16) for row in rows[-4:]] == [0x1F6B340, 0x151BF2C, 0x52BF070, 0x51D207E],
                    "menu entry sites must follow all data and caves")
        segments = {}
        group = groups[name] = {}
        for addr, size, before, after in sorted(rows, key=lambda r: int(r[0], 16)):
            a, n = int(addr, 16), int(size)
            check_address(a, name, n)
            require(len(before) == len(after) == 2*n and 0 < n <= 2048, f"{name} size at {addr}")
            require(a not in group, f"duplicate {addr} in {name}")
            for site in XRS:
                if a < site + (7 if site == 0xA78625 else 8) and site < a+n:
                    require(site == 0x196C03C and name in ("gW21", "gW32"), f"{name} uses XRS site")
            data = group[a] = bytes.fromhex(after)
            scan(data, addr)
            # Short edits can consist entirely of a rel32, with the opcode outside the patch.
            if a < 0x8F692DC and n <= 20:
                for off in range(n-3):
                    dest = a + off + 4 + struct.unpack_from("<i", data, off)[0]
                    check_address(dest, f"possible rel32 at {addr}", 5)
            # Stitch compiler output split across plines. Gyro constants and menu records are data.
            if (0x8F692DC <= a < 0x8F6C000 or 0xE800000 <= a < 0xE800800
                    or 0xE802000 <= a < 0xE806000 or 0xE812000 <= a < 0xE814000):
                start, chunk = segments.pop(a, (a, b""))
                segments[a+n] = (start, chunk + data)
        refs = {}
        for start, chunk in segments.values():
            refs.update(disassemble(start, chunk))
        if name == "g_names":
            for pc, target in {0x8F6955C: 0xE810090, 0x8F6B880: NP_RVA, 0x8F6B8D5: 0xE810058,
                               0x8F6B912: 0xE810040, 0x8F6B921: 0xE810060}.items():
                require(refs.get(pc) == target, f"menu reference at {pc:#x}")
    require({"g_names", "gNPC", "gW21", "gW32", "gHZK"} <= groups.keys(), "missing groups")
    require("gV" not in groups and '{"FOV",' not in source, "FOV still registered")
    return groups


def check_menu(menu, defines):
    rowtab = struct.unpack("<24Q", menu[0xE7C72C0])
    require(rowtab[-1] == 0 and len(set(rowtab)) == 24, "bad row table")
    for i, row in enumerate(rowtab[:-1]):
        vt, record = struct.unpack_from("<QQ", menu[row-BASE], 88)
        require(vt == BASE + 0xE810070 and record + 16 == BASE + defines[f"OWNTOG_TITLE_{i}"],
                f"row {i} pointers")
        require(len(menu[record-BASE]) == 80, f"row {i} size")
    entries, room = load_pool(HERE / "patches.h")
    require(defines["NP_RVA"] == NP_RVA and len(entries) == 77 and room == 4632, "pool metadata")
    pool = b"".join(b for a, b in menu.items() if NP_RVA <= a < 0xE812000)
    for i in range(len(entries)):
        obj = struct.unpack_from("<Q", pool, 16+16*i)[0] - NP_VA
        require(0 <= obj <= len(pool)-16, "object pointer")
        vt, text = struct.unpack_from("<QQ", pool, obj)
        require(0 <= vt-NP_VA <= len(pool)-8 and 0 <= text-NP_VA < len(pool), "object fields")
    for code in ("zh-Hans", "en"):
        lang, problems = load_lang(HERE / "lang" / (code + ".txt"))
        require(not problems and lang.keys() == dict(entries).keys(), f"{code} keys")
        used = sum(len(v)+1 for _, v in lang.values())
        require(used <= room, f"{code} overflow")
        print(f"{code}: {len(lang)}/{len(entries)}, {used}/{room} string bytes")


def main():
    require(len(sys.argv) <= 2, "usage: check_lpz.py [vi-patch.elf]")
    source = "\n".join((HERE / f).read_text() for f in (
        "patches.h", "npc_cave.h", "npcstrip/rotsave.h", "rotsave.h", "vipatch.c",
        "lang.h", "ri_cave.h", "ri_iconhook.h", "iconpick2.h"))
    defines = {k: int(v, 16) for k, v in re.findall(r'^#define\s+(\w+)\s+(0x[0-9a-fA-F]+)', source, re.M)}
    for key, value in defines.items():
        check_address(value, key)
    groups = patch_tables(source)
    require(defines["RS_ENTRY"] == 0xE812000 and defines["RS_STATE"] == 0xE814000,
            "rotating saves must follow the menu names pool")
    require(defines["RS_ENTRY"] in groups["gNPC"], "missing rotating save code")
    menu = groups["g_names"]
    check_menu(menu, defines)
    for blob, where in (("OL", "OL_CAVE"), ("CAP", "CAP_CAVE"), ("RI_CAVE", "RI_CAVE"),
                        ("RI_ICONHOOK", "RI_ICONHOOK"), ("IP2_CAVE", "IP_CAVE")):
        match = re.search(r'\b' + blob + r'_HEX(?:\[\] =)? "([0-9a-fA-F]+)"', source)
        require(match, f"missing {blob}")
        disassemble(defines[where], bytes.fromhex(match[1]))
    blank = re.search(r'RI_BLANK_CODE\[\d+\] = \{([^}]+)', source)[1]
    disassemble(defines["RI_BLANK"], bytes(int(x, 16) for x in re.findall(r'0x\w+', blank)))
    if len(sys.argv) == 2:
        elf = Path(sys.argv[1]).read_bytes()
        require(elf.startswith(b"\x7fELF") and b"/dev/klog" not in elf, "invalid ELF or klog path")
        for group in (menu, groups["gNPC"]):
            for a, data in group.items():
                require(data.hex().encode() + b"\0" in elf, f"ELF missing patch bytes for {a:#x}")
        require(b"FOV=1 ignored" in elf and b"/fov.txt" not in elf, "ELF FOV policy")
    print(f"LPZ OK: {sum(map(len, groups.values()))} plines, {len(groups)} arrays, 23 rows, caves decoded")


if __name__ == "__main__":
    main()
