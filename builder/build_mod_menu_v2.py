#!/usr/bin/env python3
"""MOD MENU v2 for X-T5 4.31 from an SD card: a SET UP category with one DEMO TOGGLE (OFF/ON, RAM only).

Card side (APP_A, the only section an SD boot keeps from the card):
  * SET UP's tables move to the zero run at 0x199d100 with a seventh row (key 2600, unique: rows are
    found by key) whose record names text 0x1414; the row opens a page node (POWER MANAGEMENT's
    header, menu id 203, one row key 0, record text 0x1415) whose row opens a copy of POWER OFF
    TEMPERATURE's two-choice leaf (0x187be50, 8 rows per page) with virtual setting 0xe02, menu id
    203 (stock setting leaves carry their section's id) and choice texts 0x1416/0x1417.
  * cave.bin (mod_menu_v2/cave.S) at 0x15ed2b0 and `b 0x15ed2b0` over menu_registry_lookup's RET
    (0x12e4bc8). With the menu open the cave installs the setting gates in RAM, answers id 203 with
    the page, and seeds the runtime text records (0xe40000 table) of ids 0x1414..0x1417 from stock
    donors with our strings, so every text path (string, size, style) is native.

Camera, 2026-11-28: copied ids (191, 263) opened stock pages; the 1-per-page template leaf showed
two pages; a leaf id of its own (223) jumped elsewhere; the text hook was lost after a re-decode.

v1b (data only, same tables, POWER MANAGEMENT copy) was camera-verified on 2026-11-28.
usage: python build_mod_menu_v2.py STOCK_DIR CAVE_BIN OUT_DIR
"""
import argparse
import os
import struct
import zlib

ROW, RECORD, NODE = 16, 0x60, 0x38
END_KEY = 0x7FFFFFFE

SETUP_NODE, SETUP_CHILDREN, SETUP_RECORDS, SETUP_ROWS = 0x1BC7340, 0x1BC1958, 0x1BC19C8, 6
POWER_NODE, POWER_CHILDREN = 0x1BC5E40, 0x1BC5C10
LEAF_TEMPLATE = 0x187BE50        # POWER OFF TEMPERATURE: kind 10, setting 331, 8 rows per page
NEW_ROW_KEY, PAGE_ROW_KEY = 2600, 0
SECTION_RECORD, SETTING_RECORD = 0x353, 0x35A
# Text ids below the lookup's special block 0x141d..0x1429 (RAM-table strings), unused by stock records.
MOD_TEXT, TOGGLE_TEXT, OFF_TEXT, ON_TEXT, TOGGLE_SETTING = 0x1414, 0x1415, 0x1416, 0x1417, 0xE02
# Own menu id for the page and its leaf (stock resolves nodes by id; the cave's lookup hook
# answers 203 with the page).
PAGE_ID = 203
REGISTRY, REGISTRY_ROWS = 0x17D96F8, 432

CAVE_LOW, CAVE_HIGH = 0x199D0E8, 0x199FBC0
T_SETUP_ROWS = 0x199D100
T_SETUP_RECORDS = T_SETUP_ROWS + (SETUP_ROWS + 2) * ROW
T_PAGE = T_SETUP_RECORDS + (SETUP_ROWS + 2) * RECORD
T_PAGE_ROWS = (T_PAGE + NODE + 15) & ~15
T_PAGE_RECORDS = T_PAGE_ROWS + 2 * ROW
T_LEAF = T_PAGE_RECORDS + 2 * RECORD
T_LEAF_ROWS = (T_LEAF + NODE + 15) & ~15
T_LEAF_RECORDS = T_LEAF_ROWS + 3 * ROW
T_END = T_LEAF_RECORDS + 3 * RECORD

CODE_CAVE, CODE_CAVE_END, CODE_BASE = 0x15ED2A8, 0x15ED5C4, 0x15ED2B0
LOOKUP_RET, RET_WORD = 0x12E4BC8, 0xD65F03C0
# Runtime text records (cave.S seed): {u64 buffer, u64 string, u32 id, u32 donor}, then UTF-16LE
# strings, then a MAX_VARIANTS x 16-byte variant-entry buffer per id, all in the data cave after the tables.
SEEDS, STRINGS, BUFFERS = 0x199D740, 0x199D7A0, 0x199D800
TEXTS = [(MOD_TEXT, 0x5EB, 'MOD MENU'), (TOGGLE_TEXT, 0x5EC, 'DEMO TOGGLE'),
         (OFF_TEXT, 0xD08, 'OFF'), (ON_TEXT, 0xD08, 'ON')]  # donors: POWER MANAGEMENT, AUTO POWER OFF, a POWER OFF TEMPERATURE choice
MAX_VARIANTS = 16                 # cave.S: donors with more variants are left unseeded
BUFFER_BYTES = MAX_VARIANTS * 16
DATA_END = BUFFERS + len(TEXTS) * BUFFER_BYTES
SITES = [(0x2BC8618, 0xA9B87BFD), (0x2BD5CB8, 0xA9B77BFD), (0x2BD3678, 0xA9BE7BFD),
         (0x2BDCBFC, 0xD11103FF)]  # APP_B stock words (APP_B is not reloaded)
APP_A_LOW, APP_A_HIGH = 0x1101000, 0x1C340E0


def u32(b, a): return struct.unpack_from('<I', b, a)[0]
def u64(b, a): return struct.unpack_from('<Q', b, a)[0]


def rows_of(b, table):
    out, a = [], table
    while True:
        key, _, child = struct.unpack_from('<iIQ', b, a)
        out.append((key, child))
        if key == END_KEY:
            return out
        a += ROW


def record(title, labels):
    r = bytearray(RECORD)
    struct.pack_into('<4Q', r, 0, title, *labels, *([0] * (3 - len(labels))))
    return bytes(r)


def branch(src, dst):
    off = (dst - src) >> 2
    assert -(1 << 25) <= off < (1 << 25)
    return 0x14000000 | (off & 0x3FFFFFF)


def symbol(sym_path, name):
    for line in open(sym_path):
        address, _, label = line.split()
        if label == name:
            return int(address, 16)
    raise KeyError(name)


def check_stock(ff, cave, sites_offset):
    assert u64(ff, SETUP_NODE + 0x20) == SETUP_CHILDREN and u64(ff, SETUP_NODE + 0x28) == SETUP_RECORDS
    setup = rows_of(ff, SETUP_CHILDREN)
    assert len(setup) == SETUP_ROWS + 1 and all(k != NEW_ROW_KEY for k, _ in setup)
    assert ff[SETUP_RECORDS + SETUP_ROWS * RECORD:SETUP_RECORDS + (SETUP_ROWS + 1) * RECORD] == b'\xff' * RECORD
    leaf = rows_of(ff, u64(ff, LEAF_TEMPLATE + 0x20))
    assert [k for k, c in leaf] == [0, 1, END_KEY] and not leaf[0][1] and not leaf[1][1]
    leaf_records = u64(ff, LEAF_TEMPLATE + 0x28)
    assert ff[leaf_records + 2 * RECORD:leaf_records + 3 * RECORD] == b'\xff' * RECORD
    assert struct.unpack_from('<iiii', ff, LEAF_TEMPLATE)[1:4] == (10, 331, 8)
    assert ff[CAVE_LOW:CAVE_HIGH] == bytes(CAVE_HIGH - CAVE_LOW) and T_END <= CAVE_HIGH
    assert ff[CODE_CAVE:CODE_CAVE_END] == bytes(CODE_CAVE_END - CODE_CAVE)
    assert CODE_BASE + len(cave) <= CODE_CAVE_END
    assert u32(ff, LOOKUP_RET) == RET_WORD
    for site, word in SITES:
        assert u32(ff, site) == word, hex(site)
    table = [struct.unpack_from('<QQI', cave, sites_offset + i * 24) for i in range(len(SITES))]
    assert [(s, w) for s, _, w in table] == SITES
    assert all(CODE_BASE <= g < CODE_BASE + len(cave) for _, g, _ in table)
    ids = {struct.unpack_from('<i', ff, REGISTRY + i * 16)[0] for i in range(REGISTRY_ROWS)}
    assert PAGE_ID not in ids
    assert T_END <= SEEDS and DATA_END <= CAVE_HIGH
    for a in (CAVE_LOW, DATA_END, CODE_CAVE, CODE_CAVE_END, LOOKUP_RET):
        assert APP_A_LOW <= a <= APP_A_HIGH


def text_data():
    seeds, strings, at = b'', b'', STRINGS
    for k, (text_id, donor, text) in enumerate(TEXTS):
        seeds += struct.pack('<QQII', BUFFERS + k * BUFFER_BYTES, at, text_id, donor)
        blob = text.encode('utf-16le') + bytes(2)
        strings += blob
        at += len(blob)
    assert STRINGS + len(strings) <= BUFFERS
    return seeds, strings


def patch(ff, cave):
    stock = bytes(ff)
    rows = stock[SETUP_CHILDREN:SETUP_CHILDREN + SETUP_ROWS * ROW] + struct.pack('<iIQ', NEW_ROW_KEY, 0, T_PAGE) \
        + stock[SETUP_CHILDREN + SETUP_ROWS * ROW:SETUP_CHILDREN + (SETUP_ROWS + 1) * ROW]
    records = stock[SETUP_RECORDS:SETUP_RECORDS + SETUP_ROWS * RECORD] + record(SECTION_RECORD, [MOD_TEXT]) \
        + stock[SETUP_RECORDS + SETUP_ROWS * RECORD:SETUP_RECORDS + (SETUP_ROWS + 1) * RECORD]
    page = bytearray(stock[POWER_NODE:POWER_NODE + NODE])
    struct.pack_into('<i', page, 0, PAGE_ID)
    struct.pack_into('<QQQ', page, 0x18, SETUP_NODE, T_PAGE_ROWS, T_PAGE_RECORDS)
    page_rows = struct.pack('<iIQ', PAGE_ROW_KEY, 0, T_LEAF) + stock[POWER_CHILDREN + 4 * ROW:POWER_CHILDREN + 5 * ROW]
    page_records = record(SETTING_RECORD, [0, TOGGLE_TEXT]) + b'\xff' * RECORD
    leaf = bytearray(stock[LEAF_TEMPLATE:LEAF_TEMPLATE + NODE])
    struct.pack_into('<i', leaf, 0, PAGE_ID)
    struct.pack_into('<i', leaf, 8, TOGGLE_SETTING)
    struct.pack_into('<QQQ', leaf, 0x18, T_PAGE, T_LEAF_ROWS, T_LEAF_RECORDS)
    leaf_rows = stock[u64(stock, LEAF_TEMPLATE + 0x20):u64(stock, LEAF_TEMPLATE + 0x20) + 3 * ROW]
    leaf_records = bytearray(stock[u64(stock, LEAF_TEMPLATE + 0x28):u64(stock, LEAF_TEMPLATE + 0x28) + 3 * RECORD])
    for row, text in enumerate((OFF_TEXT, ON_TEXT)):
        struct.pack_into('<QQ', leaf_records, row * RECORD + 8, text, text)
    leaf_records = bytes(leaf_records)
    for address, blob in ((T_SETUP_ROWS, rows), (T_SETUP_RECORDS, records), (T_PAGE, bytes(page)),
                          (T_PAGE_ROWS, page_rows), (T_PAGE_RECORDS, page_records), (T_LEAF, bytes(leaf)),
                          (T_LEAF_ROWS, leaf_rows), (T_LEAF_RECORDS, leaf_records), (CODE_BASE, cave),
                          (SEEDS, text_data()[0]), (STRINGS, text_data()[1])):
        ff[address:address + len(blob)] = blob
    struct.pack_into('<QQ', ff, SETUP_NODE + 0x20, T_SETUP_ROWS, T_SETUP_RECORDS)
    struct.pack_into('<I', ff, LOOKUP_RET, branch(LOOKUP_RET, CODE_BASE))


def verify(ff, stock, cave):
    setup = rows_of(ff, u64(ff, SETUP_NODE + 0x20))
    assert setup[:SETUP_ROWS] == rows_of(stock, SETUP_CHILDREN)[:SETUP_ROWS] and setup[SETUP_ROWS] == (NEW_ROW_KEY, T_PAGE)
    assert len(setup) == SETUP_ROWS + 2 and setup[-1][0] == END_KEY
    assert u64(ff, u64(ff, SETUP_NODE + 0x28) + SETUP_ROWS * RECORD + 8) == MOD_TEXT
    assert rows_of(ff, T_PAGE_ROWS) == [(PAGE_ROW_KEY, T_LEAF), (END_KEY, 0)] and u64(ff, T_PAGE + 0x18) == SETUP_NODE
    assert struct.unpack_from('<i', ff, T_LEAF + 8)[0] == TOGGLE_SETTING and u64(ff, T_LEAF + 0x18) == T_PAGE
    assert struct.unpack_from('<i', ff, T_PAGE)[0] == PAGE_ID and struct.unpack_from('<i', ff, T_LEAF)[0] == PAGE_ID
    assert [struct.unpack_from('<QQ', ff, T_LEAF_RECORDS + r * RECORD + 8) for r in (0, 1)] == [(OFF_TEXT,) * 2, (ON_TEXT,) * 2]
    assert [k for k, _ in rows_of(ff, T_LEAF_ROWS)] == [0, 1, END_KEY]
    for table, count in ((u64(ff, SETUP_NODE + 0x28), SETUP_ROWS + 1), (T_PAGE_RECORDS, 1), (T_LEAF_RECORDS, 2)):
        assert ff[table + count * RECORD:table + (count + 1) * RECORD] == b'\xff' * RECORD
    assert ff[CODE_BASE:CODE_BASE + len(cave)] == cave
    assert u32(ff, LOOKUP_RET) == branch(LOOKUP_RET, CODE_BASE)
    seeds, strings = text_data()
    assert ff[SEEDS:SEEDS + len(seeds)] == seeds and ff[STRINGS:STRINGS + len(strings)] == strings
    assert ff[BUFFERS:DATA_END] == bytes(DATA_END - BUFFERS)
    spans = [(T_SETUP_ROWS, DATA_END), (SETUP_NODE + 0x20, SETUP_NODE + 0x30), (CODE_BASE, CODE_BASE + len(cave)),
             (LOOKUP_RET, LOOKUP_RET + 4)]
    changed = [i for i in range(0, len(ff), 4096) if ff[i:i + 4096] != stock[i:i + 4096]]
    for page in changed:
        bad = [a for a in range(page, page + 4096) if ff[a] != stock[a] and not any(s <= a < e for s, e in spans)]
        assert not bad, f'unexpected change at {bad[0]:#x}'
    return len(changed)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('stock_dir')
    p.add_argument('cave_bin')
    p.add_argument('out_dir')
    a = p.parse_args()
    ff = bytearray(open(os.path.join(a.stock_dir, 'ffboot.bin'), 'rb').read())
    mi = bytearray(open(os.path.join(a.stock_dir, 'marble_init.bin'), 'rb').read())
    cave = open(a.cave_bin, 'rb').read()
    stock = bytes(ff)
    crc_off = mi.find(struct.pack('<Q', len(ff)))
    assert crc_off >= 0 and u64(mi, crc_off + 8) == zlib.crc32(stock), 'stock marble CRC does not match ffboot.bin'
    sym = os.path.splitext(a.cave_bin)[0] + '.sym'
    assert symbol(sym, 'lookup_ret_hook') == CODE_BASE
    assert (symbol(sym, 'PAGE_NODE'), symbol(sym, 'PAGE_ID')) == (T_PAGE, PAGE_ID), 'cave and card disagree on the page'
    check_stock(ff, cave, symbol(sym, 'sites') - CODE_BASE)
    seed_symbols = (symbol(sym, 'SEEDS'), symbol(sym, 'SEED_COUNT'), symbol(sym, 'MAX_VARIANTS'))
    assert seed_symbols == (SEEDS, len(TEXTS), MAX_VARIANTS), 'cave and card disagree on text seeds'
    patch(ff, cave)
    pages = verify(ff, stock, cave)
    struct.pack_into('<Q', mi, crc_off + 8, zlib.crc32(ff))
    os.makedirs(a.out_dir, exist_ok=False)
    open(os.path.join(a.out_dir, 'ffboot.bin'), 'wb').write(ff)
    open(os.path.join(a.out_dir, 'marble_init.bin'), 'wb').write(mi)
    print(f'tables {T_SETUP_ROWS:#x}..{T_END:#x} ({T_END - T_SETUP_ROWS} bytes), cave {CODE_BASE:#x}+{len(cave)}, '
          f'RET {LOOKUP_RET:#x} -> {u32(ff, LOOKUP_RET):#010x}')
    print(f'changed 4 KiB pages: {pages}; CRC {zlib.crc32(stock):#010x} -> {zlib.crc32(ff):#010x}')


if __name__ == '__main__':
    main()
