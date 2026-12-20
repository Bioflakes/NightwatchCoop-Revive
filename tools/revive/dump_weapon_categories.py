# SPDX-License-Identifier: GPL-3.0-or-later
"""Prints the moveset category (wepmotionCategory, byte +0xE3 of an EquipParamWeapon row) of every base weapon.

Used once, to build the category -> revive class table in engine/gpu/shim/party/party_revive_rules.h. Nothing reads
game files at run time. Run with `python -I`:

    python -I tools/revive/dump_weapon_categories.py --param <dvdroot_ps4>/param/gameparam/gameparam.parambnd.dcx
        [--msg <dvdroot_ps4>/msg/engus/item.msgbnd.dcx] [--all]

Output: one line per row, `id<TAB>category<TAB>name`. Base weapons are the rows whose id ends in 0000 (upgrade levels
and gems take the lower digits); --all prints every row.
"""
import argparse
import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.normpath(os.path.join(_HERE, "..", "randomizer")))

import containers  # noqa: E402  (the randomizer's DCX / BND4 / PARAM / FMG readers)

CATEGORY_OFFSET = 0xE3  # wepmotionCategory, u8
WEAPON_NAMES_FMG = 11  # item.msgbnd: weapon names


def unpack(path):
    data = open(path, "rb").read()
    return containers.dcx_read(data)[0] if data[:4] == b"DCX\0" else data


def weapon_rows(param_path):
    bnd = containers.bnd4_read(unpack(param_path))
    param = containers.Param(containers.bnd4_find(bnd, "equipparamweapon.param")[3])
    if param.size <= CATEGORY_OFFSET:
        raise SystemExit("EquipParamWeapon rows are %d bytes, too short for +0x%X" % (param.size, CATEGORY_OFFSET))
    return [(row_id, body[CATEGORY_OFFSET]) for row_id, body, _ in param.rows]


def weapon_names(msg_path):
    if not msg_path:
        return {}
    bnd = containers.bnd4_read(unpack(msg_path))
    entry = next((e for e in bnd["entries"] if e[1] == WEAPON_NAMES_FMG), None)
    return containers.fmg_read(entry[3])["texts"] if entry else {}


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--param", required=True, help="gameparam.parambnd.dcx")
    parser.add_argument("--msg", help="item.msgbnd.dcx, for weapon names")
    parser.add_argument("--all", action="store_true", help="every row, not only ids ending in 0000")
    args = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    names = weapon_names(args.msg)
    for row_id, category in weapon_rows(args.param):
        if args.all or row_id % 10000 == 0:
            print("%d\t%d\t%s" % (row_id, category, names.get(row_id) or ""))


if __name__ == "__main__":
    main()
