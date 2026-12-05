#!/usr/bin/env python3
"""MOD MENU v7 for X-T5 4.31: a SET UP category whose rows come from the C mod's item table.

  * Mod: x70view decomp/mods/aarch64/xt5-setup-category (items.c = the table), built with
    `mod.py build --target xt5-431 --mode card`; MOD_BUILD_DIR holds its manifest.json,
    ram-patches.json, region.bin and mods.sym.txt (llvm-nm -S of mods.elf).
  * Card tables (APP_A zero run from 0x199d100), as v4 for one row, generated for every item:
    SET UP's rows moved with a seventh row (key 2600, label slot 0x1425) -> page (POWER MANAGEMENT
    header, id 191) with row i (key i, label slot pool_slot(i)) -> leaf i (copy of 0x187be50,
    index 191, setting 0xe02 + i, choice rows 0..count-1, its own unused node ordinal). Leaf i's
    records pointer names the mod's leaf_records[i] (card_bss), which the mod fills per context.
  * Loader (mod_menu_v2/loader.S) at 0x15ed2b0 over menu_registry_lookup's entry, runtime word
    table at 0x199df00 (APP_B words), APP_A words written on the card.

usage: python build_mod_menu_v7.py STOCK_DIR MOD_BUILD_DIR LOADER_BIN OUT_DIR
"""
import hashlib
import json
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_mod_menu_v2 as v2

LOOKUP_ENTRY, LOOKUP_ENTRY_WORD = 0x12E4B88, 0x2A0003E4    # mov w4, w0
APP_A = (0x1101000, 0x1C340E0)
WORDS = 0x199DF00
CARD_BSS = (0x199E000, 0x1BC0)
ARENA = (0x1B76000, 0x3000)          # mod data arena (loader maps it RWX); zero, unreferenced, never on the image
PAGE_ID, FIRST_SETTING = 191, 0xE02
FIRST_SLOT, SLOTS, MOD_MENU_SLOT, LABEL_CHARS = 0x141D, 13, 0x1425, 27
MAX_ITEMS, MAX_CHOICES = 8, 9
ITEM, CHOICE = 24, 16
# Node ordinals. Stock keeps node_by_ordinal[ordinal] = node at 0x1bb9288 (1,619 entries; APP_A),
# and MENU reopened after a half-press exit resumes the saved position through it, with no lookup.
# Our page and leaves need ordinals of their own whose entries name them: v4/v1f borrowed POWER
# MANAGEMENT's (530, 817), so a resume landed on the stock nodes; v7..v1e used ordinals whose
# entries name nodes no menu reaches (322 -> 0x181af28); both went black. These ordinals are those
# unreachable nodes' (notes/xt5_menu_tree.json: absent from every menu); their entries now name ours.
NODE_BY_ORDINAL, ORDINAL_COUNT = 0x1BB9288, 1619
PAGE_ORDINAL = 322
ORDINALS = [323, 324, 329, 497, 498, 499, 508]          # leaves
# Table entries rewritten to name our nodes: only the page's and the first leaf's (camera v1j/T1). leaks1
# also rewrote 324/329/497 and every shot after any setting change hung: stock reads those hidden settings'
# nodes through the table. Later leaves keep their own ordinal with the stock entry untouched (as v7's
# leaves); a resume into them never happens, since fm_menu_park walks the cursor out of our nodes.
TABLE_ENTRIES = 2


def in_app_a(address):
    return APP_A[0] <= address < APP_A[1]


def align16(x):
    return (x + 15) & ~15


def pool_slot(k):                    # menu.c pool_slot
    return FIRST_SLOT + k + (FIRST_SLOT + k >= MOD_MENU_SLOT)


def symbols(path):
    out = {}
    for line in open(path):
        parts = line.split()
        if len(parts) == 4:
            out[parts[3]] = (int(parts[0], 16), int(parts[1], 16))
    return out


def utf16(region, base, address):
    at = address - base
    chars = []
    while True:
        (c,) = struct.unpack_from('<H', region, at + 2 * len(chars))
        if not c:
            return ''.join(chars)
        chars.append(chr(c))


def items_of(region, base, sym):
    address, size = sym['fm_items']
    assert size % ITEM == 0 and 1 <= size // ITEM <= MAX_ITEMS
    items = []
    for i in range(size // ITEM):
        label, count, initial, choices = struct.unpack_from('<QBB6xQ', region, address - base + i * ITEM)
        assert 2 <= count <= MAX_CHOICES and initial < count, f'item {i}'
        texts = []
        for k in range(count):
            stock, text = struct.unpack_from('<H6xQ', region, choices - base + k * CHOICE)
            assert bool(stock) != bool(text), f'item {i} choice {k}: stock id xor text'
            texts.append(stock if stock else utf16(region, base, text))
        name = utf16(region, base, label)
        assert all(len(t) <= LABEL_CHARS for t in [name] + [t for t in texts if isinstance(t, str)])
        items.append((name, initial, texts))
    # Screens: the page shows every label and each row's current value; a leaf, every label and
    # its own choices (menu.c refresh). Labels take len(items) of the 12 shared slots.
    free = SLOTS - 1 - len(items)
    page = sum(any(isinstance(t, str) for t in texts) for _, _, texts in items)
    leaf = max(sum(isinstance(t, str) for t in texts) for _, _, texts in items)
    assert max(page, leaf) <= free, f'texts on one screen exceed the {SLOTS} slots: page {page}, leaf {leaf}, free {free}'
    return items


def tables(stock, items, records_base):
    """{address: bytes} of the menu tables, and their end."""
    n, out = len(items), {}
    s_rows, s_recs, s_n = v2.SETUP_CHILDREN, v2.SETUP_RECORDS, v2.SETUP_ROWS
    out[v2.T_SETUP_ROWS] = stock[s_rows:s_rows + s_n * v2.ROW] + struct.pack('<iIQ', v2.NEW_ROW_KEY, 0, v2.T_PAGE) \
        + stock[s_rows + s_n * v2.ROW:s_rows + (s_n + 1) * v2.ROW]
    out[v2.T_SETUP_RECORDS] = stock[s_recs:s_recs + s_n * v2.RECORD] + v2.record(v2.SECTION_RECORD, [MOD_MENU_SLOT]) \
        + stock[s_recs + s_n * v2.RECORD:s_recs + (s_n + 1) * v2.RECORD]
    page_rows = align16(v2.T_PAGE + v2.NODE)
    page_records = page_rows + (n + 1) * v2.ROW
    at = page_records + (n + 1) * v2.RECORD
    page = bytearray(stock[v2.POWER_NODE:v2.POWER_NODE + v2.NODE])
    struct.pack_into('<QQQH', page, 0x18, v2.SETUP_NODE, page_rows, page_records, PAGE_ORDINAL)
    out[v2.T_PAGE] = bytes(page)
    rows, records = b'', b''
    donor_rows = v2.u64(stock, v2.LEAF_TEMPLATE + 0x20)
    for i, (_, _, texts) in enumerate(items):
        leaf, leaf_rows = at, align16(at + v2.NODE)
        node = bytearray(stock[v2.LEAF_TEMPLATE:v2.LEAF_TEMPLATE + v2.NODE])
        struct.pack_into('<i', node, 0, PAGE_ID)
        struct.pack_into('<i', node, 8, FIRST_SETTING + i)
        struct.pack_into('<QQQH', node, 0x18, v2.T_PAGE, leaf_rows, records_base + i * (MAX_CHOICES + 1) * v2.RECORD, ORDINALS[i])
        out[leaf] = bytes(node)
        out[leaf_rows] = b''.join(struct.pack('<iIQ', k, 0, 0) for k in range(len(texts))) \
            + stock[donor_rows + 2 * v2.ROW:donor_rows + 3 * v2.ROW]
        at = leaf_rows + (len(texts) + 1) * v2.ROW
        rows += struct.pack('<iIQ', i, 0, leaf)
        records += v2.record(v2.SETTING_RECORD, [0, pool_slot(i)])
    out[page_rows] = rows + stock[v2.POWER_CHILDREN + 4 * v2.ROW:v2.POWER_CHILDREN + 5 * v2.ROW]
    out[page_records] = records + b'\xff' * v2.RECORD
    leaves = [struct.unpack('<iIQ', rows[16 * i:16 * i + 16])[2] for i in range(n)]
    for ordinal, node in ([(PAGE_ORDINAL, v2.T_PAGE)] + list(zip(ORDINALS, leaves)))[:TABLE_ENTRIES]:
        out[NODE_BY_ORDINAL + 8 * ordinal] = struct.pack('<Q', node)
    return out, at


def main():
    stock_dir, mod_dir, loader_bin, out_dir = sys.argv[1:5]
    ff = bytearray(open(os.path.join(stock_dir, 'ffboot.bin'), 'rb').read())
    mi = bytearray(open(os.path.join(stock_dir, 'marble_init.bin'), 'rb').read())
    stock = bytes(ff)
    crc_off = mi.find(struct.pack('<Q', len(ff)))
    assert crc_off >= 0 and v2.u64(mi, crc_off + 8) == zlib.crc32(stock), 'stock marble CRC does not match ffboot.bin'

    manifest = json.load(open(os.path.join(mod_dir, 'manifest.json')))
    patches = json.load(open(os.path.join(mod_dir, 'ram-patches.json')))
    sym = symbols(os.path.join(mod_dir, 'mods.sym.txt'))
    assert manifest['target'] == 'xt5-431' and manifest['mode'] == 'card'
    (payload,) = patches['payloads']
    region = open(os.path.join(mod_dir, payload['file']), 'rb').read()
    assert hashlib.sha256(region).hexdigest() == payload['sha256']
    base = payload['address']
    assert hashlib.sha256(stock[base:base + len(region)]).hexdigest() == payload['replaces']
    assert stock[base:base + len(region)] == bytes(len(region)) and in_app_a(base) and in_app_a(base + len(region))
    # The region's tail 0x1b9de00..0x1b9f000 is the mod's raw scratch (osd.c lines, menu.c log): code stays below.
    assert base + len(region) <= 0x1B9DE00, f'mod image ends {base + len(region):#x}, into the scratch tail'
    assert stock[CARD_BSS[0]:CARD_BSS[0] + CARD_BSS[1]] == bytes(CARD_BSS[1])
    assert CARD_BSS[0] <= sym['__card_bss_end'][0] <= sum(CARD_BSS), 'mod state outside card_bss'
    (override,) = [o for o in manifest['overrides'] if o['name'] == 'menu_registry_lookup']
    mod_lookup = int(override['address'], 16)
    assert struct.unpack_from('<Q', region, sym['fm_page'][0] - base)[0] == v2.T_PAGE, 'mod and card disagree on the page'

    items = items_of(region, base, sym)
    records_base, records_size = sym['leaf_records']
    assert records_size == len(items) * (MAX_CHOICES + 1) * v2.RECORD
    assert CARD_BSS[0] <= records_base and records_base + records_size <= sum(CARD_BSS)

    loader = open(loader_bin, 'rb').read()
    lsym = os.path.splitext(loader_bin)[0] + '.sym'
    assert v2.symbol(lsym, 'lookup_entry') == v2.CODE_BASE and v2.symbol(lsym, 'WORDS') == WORDS
    assert v2.symbol(lsym, 'CARD_BSS') == CARD_BSS[0] and v2.symbol(lsym, 'CARD_BSS_MAP') >= CARD_BSS[1], 'loader must map card_bss'
    assert (v2.symbol(lsym, 'ARENA'), v2.symbol(lsym, 'ARENA_SIZE')) == ARENA, 'loader must map the arena'
    assert stock[ARENA[0]:sum(ARENA)] == bytes(ARENA[1])
    assert v2.symbol(lsym, 'REGION') == base and v2.symbol(lsym, 'mod_lookup') == mod_lookup, 'loader built for another mod'
    assert v2.CODE_BASE + len(loader) <= v2.CODE_CAVE_END and stock[v2.CODE_CAVE:v2.CODE_CAVE_END] == bytes(v2.CODE_CAVE_END - v2.CODE_CAVE)
    assert v2.u32(stock, LOOKUP_ENTRY) == LOOKUP_ENTRY_WORD
    assert struct.unpack_from('<i', stock, v2.POWER_NODE)[0] == PAGE_ID

    # Every mod word is written by the loader: a branch into the region is only safe once the loader
    # has mapped it executable (an APP_A word on the card would run at boot, before that).
    static, runtime = [], []
    for w in patches['words']:
        assert v2.u32(stock, w['address']) == w['old'] or not in_app_a(w['address']), hex(w['address'])
        if w['address'] != LOOKUP_ENTRY:
            runtime.append(w)
    table = struct.pack('<II', len(runtime), 0) + b''.join(struct.pack('<QII', w['address'], w['old'], w['new']) for w in runtime)
    assert WORDS + len(table) <= CARD_BSS[0] and stock[WORDS:WORDS + len(table)] == bytes(len(table))

    assert len(items) <= len(ORDINALS), 'more items than leaf ordinals'
    assert v2.u64(stock, NODE_BY_ORDINAL + 8 * 530) == v2.POWER_NODE      # the table is what we think
    for ordinal in [PAGE_ORDINAL] + ORDINALS:
        node = v2.u64(stock, NODE_BY_ORDINAL + 8 * ordinal)
        assert struct.unpack_from('<H', stock, node + 0x30)[0] == ordinal, ordinal
    blobs, end = tables(stock, items, records_base)
    entries = [(a, a + 8) for a in blobs if NODE_BY_ORDINAL <= a < NODE_BY_ORDINAL + 8 * ORDINAL_COUNT]
    end_blobs = max(a + len(b) for a, b in blobs.items() if not NODE_BY_ORDINAL <= a < NODE_BY_ORDINAL + 8 * ORDINAL_COUNT)
    assert end_blobs == end
    assert end <= WORDS, f'menu tables end {end:#x} past the word table'
    assert stock[v2.T_SETUP_ROWS:end] == bytes(end - v2.T_SETUP_ROWS)
    blobs.update({base: region, WORDS: table, v2.CODE_BASE: loader})
    for address, blob in blobs.items():
        ff[address:address + len(blob)] = blob
    struct.pack_into('<QQ', ff, v2.SETUP_NODE + 0x20, v2.T_SETUP_ROWS, v2.T_SETUP_RECORDS)
    for w in static:
        struct.pack_into('<I', ff, w['address'], w['new'])
    struct.pack_into('<I', ff, LOOKUP_ENTRY, v2.branch(LOOKUP_ENTRY, v2.CODE_BASE))

    # Verify: SET UP, the page and its leaves as built; nothing else changed.
    setup = v2.rows_of(ff, v2.u64(ff, v2.SETUP_NODE + 0x20))
    assert setup[:v2.SETUP_ROWS] == v2.rows_of(stock, v2.SETUP_CHILDREN)[:v2.SETUP_ROWS]
    assert setup[v2.SETUP_ROWS] == (v2.NEW_ROW_KEY, v2.T_PAGE) and len(setup) == v2.SETUP_ROWS + 2
    assert ff[v2.T_PAGE:v2.T_PAGE + 0x18] == stock[v2.POWER_NODE:v2.POWER_NODE + 0x18]
    page_rows = v2.rows_of(ff, v2.u64(ff, v2.T_PAGE + 0x20))
    assert [k for k, _ in page_rows] == list(range(len(items))) + [v2.END_KEY]
    for i, (key, leaf) in enumerate(page_rows[:-1]):
        index, _, setting = struct.unpack_from('<iii', ff, leaf)
        assert (index, setting, v2.u64(ff, leaf + 0x18)) == (PAGE_ID, FIRST_SETTING + i, v2.T_PAGE)
        assert [k for k, _ in v2.rows_of(ff, v2.u64(ff, leaf + 0x20))] == list(range(len(items[i][2]))) + [v2.END_KEY]
    spans = [(v2.T_SETUP_ROWS, end), (v2.SETUP_NODE + 0x20, v2.SETUP_NODE + 0x30), (base, base + len(region)),
             (WORDS, WORDS + len(table)), (v2.CODE_BASE, v2.CODE_BASE + len(loader)), (LOOKUP_ENTRY, LOOKUP_ENTRY + 4)]
    spans += [(w['address'], w['address'] + 4) for w in static] + entries
    for k, (ordinal, node) in enumerate([(PAGE_ORDINAL, v2.T_PAGE)] + [(o, l) for o, (_, l) in zip(ORDINALS, page_rows[:-1])]):
        assert struct.unpack_from('<H', ff, node + 0x30)[0] == ordinal
        expected = node if k < TABLE_ENTRIES else v2.u64(stock, NODE_BY_ORDINAL + 8 * ordinal)
        assert v2.u64(ff, NODE_BY_ORDINAL + 8 * ordinal) == expected, ordinal
    changed = [i for i in range(0, len(ff), 4096) if ff[i:i + 4096] != stock[i:i + 4096]]
    for page in changed:
        bad = [a for a in range(page, page + 4096) if ff[a] != stock[a] and not any(s <= a < e for s, e in spans)]
        assert not bad, f'unexpected change at {bad[0]:#x}'

    struct.pack_into('<Q', mi, crc_off + 8, zlib.crc32(ff))
    os.makedirs(out_dir, exist_ok=False)
    open(os.path.join(out_dir, 'ffboot.bin'), 'wb').write(ff)
    open(os.path.join(out_dir, 'marble_init.bin'), 'wb').write(mi)
    for name, initial, texts in items:
        print(f'  {name}: {texts} (initial {texts[initial]})')
    print(f'{len(items)} items, tables {v2.T_SETUP_ROWS:#x}..{end:#x}, records {records_base:#x}, runtime words {len(runtime)}, '
          f'loader {len(loader)} B, changed pages {len(changed)}, CRC {zlib.crc32(stock):#010x} -> {zlib.crc32(ff):#010x}')


if __name__ == '__main__':
    main()
