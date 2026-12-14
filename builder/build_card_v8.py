#!/usr/bin/env python3
"""Fuji Xcape SD card image (v8): the core (mod/xt5-core, card mode) on the image, the mods in
FUJIMOD/XCAPE.BIN (builder/build_xcape.py). The menu tables still come from the mod's item table, read
from its arena build (TABLES_DIR, image mode at 0x400000). Otherwise as v7 below.

v7: a SET UP category whose rows come from the C mod's item table.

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

usage: python build_card_v8.py STOCK_DIR CORE_BUILD_DIR TABLES_BUILD_DIR LOADER_BIN OUT_DIR
"""
import hashlib
import json
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_mod_menu_v2 as v2
import film_rows

LOOKUP_ENTRY, LOOKUP_ENTRY_WORD = 0x12E4B88, 0x2A0003E4    # mov w4, w0
MODE_ENTRY, MODE_ENTRY_WORD = 0x1307940, 0xA9BE7BFD        # ui_commit_pending_frame_mode: stp x29,x30,[sp,#-0x20]! (boot auto-load hook, UI mode task)
APP_A = (0x1101000, 0x1C340E0)
WORDS = 0x199DF40
CARD_BSS = (0x199E000, 0x1BC0)
ARENA = (0x1B76000, 0x3000)          # mod data arena (loader maps it RWX); zero, unreferenced, never on the image
PAGE_ID, CATEGORY_ID, FIRST_SETTING = 191, 192, 0xE02
CATEGORY_NODE = 0x1BC61F8          # SET UP section 192 (id 192, setting 10): the sub-category template
CATEGORIES = 4
FIRST_SLOT, SLOTS, MOD_MENU_SLOT, LABEL_CHARS = 0x141D, 13, 0x1425, 27
MAX_ITEMS, MAX_CHOICES = 20, 9
ITEM, CHOICE = 24, 16
# Node ordinals. Stock keeps node_by_ordinal[ordinal] = node at 0x1bb9288 (1,619 entries; APP_A),
# and MENU reopened after a half-press exit resumes the saved position through it, with no lookup.
# Our page and leaves need ordinals of their own whose entries name them: v4/v1f borrowed POWER
# MANAGEMENT's (530, 817), so a resume landed on the stock nodes; v7..v1e used ordinals whose
# entries name nodes no menu reaches (322 -> 0x181af28); both went black. These ordinals are those
# unreachable nodes' (notes/xt5_menu_tree.json: absent from every menu); their entries now name ours.
NODE_BY_ORDINAL, ORDINAL_COUNT = 0x1BB9288, 1619
PAGE_ORDINAL = 322
ORDINALS = [323, 324, 329, 497, 498, 499, 508, 330, 710,  # feature leaves (710: GRAIN)
            851, 852,                                   # ASPECT RATIO, SURROUND VIEW: C7's next siblings
                                                        # (parent 0x179d980), childless and reached by no
                                                        # menu (BFS from all 117 roots); entries untouched
            824, 826, 827, 847, 848, 849, 850]          # C1-C7 (only ORDINALS[11] used: the shared picker)
# Leaves share choice rows ({key k, node 0} per choice, then the end row: they depend only on the count)
# with the first leaf of the same choice count: the card tables end at WORDS. Rows are read-only to the
# engine (found by key); camera-proven (ASPECT RATIO's leaf on shared rows).
SHARE_ROWS = None                                  # None: every leaf
CATEGORY_ORDINALS = [532, 533, 538, 711]                # sub-category pages (RECIPES: 711, BFS-dead)
# Table entries rewritten to name our nodes: only the page's and the first leaf's (camera v1j/T1). leaks1
# also rewrote 324/329/497 and every shot after any setting change hung: stock reads those hidden settings'
# nodes through the table. Later leaves keep their own ordinal with the stock entry untouched (as v7's
# leaves); a resume into them never happens, since fm_menu_park walks the cursor out of our nodes.
# Rewritten entries: the MOD MENU page (322) and the first sub-category (the node you land on when you
# enter MOD MENU), mirroring v1j's page + first child.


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
    cats = categories_of(region, base, sym, len(items))
    ncats = len(cats)
    # Slots (menu.c refresh): the category names always hold pool_slot(0..ncats-1) (the category column
    # shows beside the items). A sub-category screen then puts its item labels at pool_slot(ncats..) and
    # each row's current custom value after them; a leaf screen, the labels then the leaf's custom
    # choices. The category-page view (labels + values) must fit in SLOTS - 1 (the MOD MENU slot aside);
    # a value list whose choices run past the slots falls back to the item label (menu.c), so it is a
    # soft limit.
    for name, first, count, shared in cats:
        members = items[first:first + count]
        custom = [sum(isinstance(t, str) for t in texts) for _, _, texts in members]
        if shared:
            # RECIPES: single-column (label only) page, one shared picker leaf whose rows/records are in
            # the arena and filled scroll-aware at runtime, so neither bound applies the usual way.
            page = ncats + count
            assert page <= SLOTS - 1, f'{name}: single-column page texts exceed the slots ({page} > {SLOTS - 1})'
            continue
        # Category page (cats column | items): category names + labels + one custom value per item.
        page = ncats + count + count
        assert page <= SLOTS - 1, f'{name}: category-page texts exceed the slots ({page} > {SLOTS - 1})'
        # Value list (items | choices, no cats column): item labels + the active leaf's custom choices.
        leaf = count + (max(custom) if custom else 0)
        assert leaf <= SLOTS - 1, f'{name}: value-list texts exceed the slots ({leaf} > {SLOTS - 1})'
    return items, cats


def categories_of(region, base, sym, nitems):
    address, size = sym['fm_categories']
    assert size == CATEGORIES * 16 and size // 16 == CATEGORIES
    cats, seen = [], 0
    for c in range(CATEGORIES):
        name_ptr, first, count, shared = struct.unpack_from('<QBBB5x', region, address - base + c * 16)
        assert first == seen and count >= 1 and first + count <= nitems, f'category {c} range'
        seen += count
        cats.append((utf16(region, base, name_ptr), first, count, shared))
    # Categories cover a prefix of the item table; items [seen, nitems) are storage/Xcape-only (no native
    # MOD MENU card node — they are surfaced through the Xcape catalog instead).
    assert seen <= nitems, 'categories cover more items than exist'
    return cats


def cat_record_offset(cats, c):
    return sum(count + 1 for _, _, count, _ in cats[:c])


def _row(key, node):
    return struct.pack('<iIQ', key, 0, node)


def tables(stock, items, cats, records_base, cat_records_base, picker_rows, picker_records,
           picker_leaves, picker_leaves_size):
    """{address: bytes} of the menu tables, and their end, and the category node addresses.

    SET UP -> MOD MENU page (POWER MANAGEMENT header, id 191) -> one sub-category page per category
    (section 192 header, id 192) -> that category's item leaves (index 192, setting FIRST_SETTING + i).
    MOD MENU's records (SECTION, naming the category name slots) are static here; each category page's
    records live in the arena (cat_records, filled by the mod); each leaf's records are leaf_records.
    """
    out, end_row = {}, _row(v2.END_KEY, 0)
    s_rows, s_recs, s_n = v2.SETUP_CHILDREN, v2.SETUP_RECORDS, v2.SETUP_ROWS
    out[v2.T_SETUP_ROWS] = stock[s_rows:s_rows + s_n * v2.ROW] + _row(v2.NEW_ROW_KEY, v2.T_PAGE) \
        + stock[s_rows + s_n * v2.ROW:s_rows + (s_n + 1) * v2.ROW]
    out[v2.T_SETUP_RECORDS] = stock[s_recs:s_recs + s_n * v2.RECORD] + v2.record(v2.SECTION_RECORD, [MOD_MENU_SLOT]) \
        + stock[s_recs + s_n * v2.RECORD:s_recs + (s_n + 1) * v2.RECORD]
    ncats = len(cats)
    page_rows = align16(v2.T_PAGE + v2.NODE)
    page_records = page_rows + (ncats + 1) * v2.ROW
    at = page_records + (ncats + 1) * v2.RECORD
    page = bytearray(stock[v2.POWER_NODE:v2.POWER_NODE + v2.NODE])
    struct.pack_into('<QQQH', page, 0x18, v2.SETUP_NODE, page_rows, page_records, PAGE_ORDINAL)
    out[v2.T_PAGE] = bytes(page)
    page_row_list, page_rec_list, cat_nodes = b'', b'', []
    rows_by_count = {}                       # choice count -> the first leaf's rows ({k, 0} ... end)
    for c, (name, first, count, shared) in enumerate(cats):
        cat_node, cat_rows = at, align16(at + v2.NODE)
        at = cat_rows + (count + 1) * v2.ROW
        node = bytearray(stock[CATEGORY_NODE:CATEGORY_NODE + v2.NODE])     # id 192, setting 10 (header kept)
        struct.pack_into('<QQQH', node, 0x18, v2.T_PAGE, cat_rows,
                         cat_records_base + cat_record_offset(cats, c) * v2.RECORD, CATEGORY_ORDINALS[c])
        out[cat_node] = bytes(node)
        cat_nodes.append(cat_node)
        cat_row_list = b''
        if shared:
            # RECIPES: each C1..C7 row has its OWN leaf node (distinct setting + ordinal) so the engine
            # addresses the 7 category-page rows by distinct child nodes (a shared node collapses them,
            # cursor-dependently). All 7 leaves point at the SAME picker rows/records in the arena. The
            # leaves live in the arena too (picker_leaves; the card tables are full) and are filled by the
            # mod at runtime (recipe_slots_prepare: parent/children/records/setting/ordinal), since the
            # arena BSS tail is not in region.bin. Only one slot leaf is ever open at a time.
            assert count * v2.NODE <= picker_leaves_size, f'{name}: more slots than picker_leaves holds'
            for pos in range(count):
                cat_row_list += _row(pos, picker_leaves + pos * v2.NODE)   # each slot row -> its own leaf
        else:
            for pos in range(count):
                idx = first + pos
                texts = items[idx][2]
                leaf = at
                if (SHARE_ROWS is None or items[idx][0] in SHARE_ROWS) and len(texts) in rows_by_count:
                    leaf_rows = rows_by_count[len(texts)]           # identical read-only rows, already placed
                    at = align16(at + v2.NODE)
                else:
                    leaf_rows = align16(at + v2.NODE)
                    at = leaf_rows + (len(texts) + 1) * v2.ROW
                    rows_by_count.setdefault(len(texts), leaf_rows)
                ln = bytearray(stock[v2.LEAF_TEMPLATE:v2.LEAF_TEMPLATE + v2.NODE])
                struct.pack_into('<i', ln, 0, CATEGORY_ID)                 # a setting leaf carries its section's id
                struct.pack_into('<i', ln, 8, FIRST_SETTING + idx)
                struct.pack_into('<QQQH', ln, 0x18, cat_node, leaf_rows,
                                 records_base + idx * (MAX_CHOICES + 1) * v2.RECORD, ORDINALS[idx])
                out[leaf] = bytes(ln)
                rows = b''.join(_row(k, 0) for k in range(len(texts))) + end_row
                assert out.get(leaf_rows, rows) == rows, 'shared leaf rows differ'
                out[leaf_rows] = rows
                cat_row_list += _row(pos, leaf)
        out[cat_rows] = cat_row_list + end_row
        page_row_list += _row(c, cat_node)
        page_rec_list += v2.record(v2.SETTING_RECORD, [0, pool_slot(c)])   # MOD MENU is a settings page: name in labels[1]
    out[page_rows] = page_row_list + end_row
    out[page_records] = page_rec_list + b'\xff' * v2.RECORD
    # Ordinal table: the MOD MENU page and the first sub-category (you land on it when entering MOD MENU).
    out[NODE_BY_ORDINAL + 8 * PAGE_ORDINAL] = struct.pack('<Q', v2.T_PAGE)
    out[NODE_BY_ORDINAL + 8 * CATEGORY_ORDINALS[0]] = struct.pack('<Q', cat_nodes[0])
    return out, at, cat_nodes


def main():
    stock_dir, mod_dir, tables_dir, loader_bin, out_dir = sys.argv[1:6]
    ff = bytearray(open(os.path.join(stock_dir, 'ffboot.bin'), 'rb').read())
    mi = bytearray(open(os.path.join(stock_dir, 'marble_init.bin'), 'rb').read())
    stock = bytes(ff)
    crc_off = mi.find(struct.pack('<Q', len(ff)))
    assert crc_off >= 0 and v2.u64(mi, crc_off + 8) == zlib.crc32(stock), 'stock marble CRC does not match ffboot.bin'

    manifest = json.load(open(os.path.join(mod_dir, 'manifest.json')))
    patches = json.load(open(os.path.join(mod_dir, 'ram-patches.json')))
    sym = symbols(os.path.join(mod_dir, 'mods.sym.txt'))
    assert manifest['target'] in ('xt5-431', 'xt5-432') and manifest['mode'] == 'card'
    (payload,) = patches['payloads']
    region = bytearray(open(os.path.join(mod_dir, payload['file']), 'rb').read())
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
    tables_manifest = json.load(open(os.path.join(tables_dir, 'manifest.json')))
    (tables_region,) = tables_manifest['regions']
    tables_base = int(tables_region['address'], 16)
    tables_image = open(os.path.join(tables_dir, tables_region['file']), 'rb').read()
    tables_sym = symbols(os.path.join(tables_dir, 'mods.sym.txt'))
    assert tables_base == 0x400000 and tables_manifest['mode'] == 'image'
    assert struct.unpack_from('<Q', tables_image, tables_sym['fm_page'][0] - tables_base)[0] == v2.T_PAGE, 'mod and card disagree on the page'

    items, cats = items_of(tables_image, tables_base, tables_sym)
    records_base, records_size = tables_sym['leaf_records']
    assert records_size == len(items) * (MAX_CHOICES + 1) * v2.RECORD
    assert 0x400000 <= records_base and records_base + records_size <= 0x4BC000, 'leaf records outside the arena image'
    cat_records_base, cat_records_size = tables_sym['cat_records']
    assert cat_records_size == (len(items) + len(cats)) * v2.RECORD
    assert 0x400000 <= cat_records_base and cat_records_base + cat_records_size <= 0x4BC000, 'cat records outside the arena image'
    # RECIPES shared picker leaf: its rows/records live in the arena (the mod fills them scroll-aware).
    picker_rows_base, picker_rows_size = tables_sym['picker_rows']
    picker_records_base, picker_records_size = tables_sym['picker_records']
    picker_leaves_base, picker_leaves_size = tables_sym['picker_leaves']
    for b, e in ((picker_rows_base, picker_rows_base + picker_rows_size),
                 (picker_records_base, picker_records_base + picker_records_size),
                 (picker_leaves_base, picker_leaves_base + picker_leaves_size)):
        assert 0x400000 <= b and e <= 0x4BC000, 'picker arrays outside the arena image'

    loader = open(loader_bin, 'rb').read()
    lsym = os.path.splitext(loader_bin)[0] + '.sym'
    assert v2.symbol(lsym, 'lookup_entry') == v2.CODE_BASE and v2.symbol(lsym, 'WORDS') == WORDS
    assert v2.symbol(lsym, 'CARD_BSS') == CARD_BSS[0] and v2.symbol(lsym, 'CARD_BSS_MAP') >= CARD_BSS[1], 'loader must map card_bss'
    assert (v2.symbol(lsym, 'ARENA'), v2.symbol(lsym, 'ARENA_SIZE')) == ARENA, 'loader must map the arena'
    assert stock[ARENA[0]:sum(ARENA)] == bytes(ARENA[1])
    assert v2.symbol(lsym, 'REGION') == base and v2.symbol(lsym, 'mod_lookup') == mod_lookup, 'loader built for another mod'
    assert v2.CODE_BASE + len(loader) <= v2.CODE_CAVE_END and stock[v2.CODE_CAVE:v2.CODE_CAVE_END] == bytes(v2.CODE_CAVE_END - v2.CODE_CAVE)
    assert v2.u32(stock, LOOKUP_ENTRY) == LOOKUP_ENTRY_WORD
    assert v2.u32(stock, MODE_ENTRY) == MODE_ENTRY_WORD and in_app_a(MODE_ENTRY), 'boot hook site moved'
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

    # Only items on a stock sub-category page get a leaf node (and an ordinal); the later ones (12 on) are on
    # the XMOD menu only.
    assert all(first + count <= len(ORDINALS) for _, first, count, _ in cats), 'more page items than leaf ordinals'
    assert len(cats) == len(CATEGORY_ORDINALS) == CATEGORIES, 'category count'
    assert v2.u64(stock, NODE_BY_ORDINAL + 8 * 530) == v2.POWER_NODE      # the table is what we think
    assert struct.unpack_from('<i', stock, CATEGORY_NODE)[0] == CATEGORY_ID
    for ordinal in [PAGE_ORDINAL] + ORDINALS + CATEGORY_ORDINALS:
        node = v2.u64(stock, NODE_BY_ORDINAL + 8 * ordinal)
        assert struct.unpack_from('<H', stock, node + 0x30)[0] == ordinal, ordinal
    blobs, end, cat_nodes = tables(stock, items, cats, records_base, cat_records_base,
                                   picker_rows_base, picker_records_base, picker_leaves_base, picker_leaves_size)
    entries = [(a, a + 8) for a in blobs if NODE_BY_ORDINAL <= a < NODE_BY_ORDINAL + 8 * ORDINAL_COUNT]
    end_blobs = max(a + len(b) for a, b in blobs.items() if not NODE_BY_ORDINAL <= a < NODE_BY_ORDINAL + 8 * ORDINAL_COUNT)
    assert end_blobs == end
    assert end <= WORDS, f'menu tables end {end:#x} past the word table'
    assert stock[v2.T_SETUP_ROWS:end] == bytes(end - v2.T_SETUP_ROWS)
    blobs.update({base: region, WORDS: table, v2.CODE_BASE: loader})
    for address, blob in blobs.items():
        ff[address:address + len(blob)] = blob
    # SET UP stays stock at build time: the runtime shadow (menu.c shadow_inject_setup) adds the
    # MOD MENU row into SET UP in RAM via lib/menu/edit-shadow. (Was: redirect SETUP_NODE+0x20/0x28 to
    # the baked T_SETUP_ROWS/RECORDS.)
    for w in static:
        struct.pack_into('<I', ff, w['address'], w['new'])
    film_spans = film_rows.apply(ff)          # LUT FILMS: rows after NOSTALGIC NEG (lutfilm.c)
    struct.pack_into('<I', ff, LOOKUP_ENTRY, v2.branch(LOOKUP_ENTRY, v2.CODE_BASE))
    # boot auto-load hook: loads the mod at boot (mode_entry on ui_commit_pending_frame_mode). The earlier
    # half-shutter/movie freeze was the since-removed read-only PROBE, not this hook; this build has no
    # probe/badge/compositor-wake. Gives true zero-click LOAD: mod installed with no button press.
    # XCAPE_BOOT_HOOK=1 to apply it. Off by default: on camera it did not make Xcape reachable before the first
    # menu open, and without it ui_commit_pending_frame_mode stays stock (the mod loads on the first MENU, as before).
    boot_hook = os.environ.get('XCAPE_BOOT_HOOK') == '1'
    if boot_hook:
        struct.pack_into('<I', ff, MODE_ENTRY, v2.branch(MODE_ENTRY, v2.symbol(lsym, 'mode_entry')))

    # Verify: SET UP, the MOD MENU page, its sub-category pages and their leaves as built.
    setup = v2.rows_of(ff, v2.u64(ff, v2.SETUP_NODE + 0x20))
    assert setup == v2.rows_of(stock, v2.SETUP_CHILDREN)             # SET UP unchanged at build time
    assert v2.u64(ff, v2.T_PAGE + 0x18) == v2.SETUP_NODE             # MOD MENU page parented to SET UP (shadow target)
    assert ff[v2.T_PAGE:v2.T_PAGE + 0x18] == stock[v2.POWER_NODE:v2.POWER_NODE + 0x18]   # MOD MENU header (id 191)
    page_rows = v2.rows_of(ff, v2.u64(ff, v2.T_PAGE + 0x20))
    assert [k for k, _ in page_rows] == list(range(len(cats))) + [v2.END_KEY]
    leaf_nodes = []
    for c, (ckey, cat_node) in enumerate(page_rows[:-1]):
        name, first, count, shared = cats[c]
        assert cat_node == cat_nodes[c]
        assert ff[cat_node:cat_node + 0x18] == stock[CATEGORY_NODE:CATEGORY_NODE + 0x18]   # category header (id 192)
        assert v2.u64(ff, cat_node + 0x18) == v2.T_PAGE                                     # parent = MOD MENU
        cat_rows = v2.rows_of(ff, v2.u64(ff, cat_node + 0x20))
        assert [k for k, _ in cat_rows] == list(range(count)) + [v2.END_KEY], name
        if shared:
            # each slot row has its own arena leaf (runtime-filled, so zero in the image here); check the
            # rows target distinct picker_leaves slots in order. The mod sets setting/parent/children.
            leaves = [leaf for _, leaf in cat_rows[:-1]]
            assert leaves == [picker_leaves_base + pos * v2.NODE for pos in range(count)], \
                f'{name}: slot rows must target picker_leaves in order'
            for pos, leaf in enumerate(leaves):
                leaf_nodes.append((first + pos, leaf))
        else:
            for pos, (lkey, leaf) in enumerate(cat_rows[:-1]):
                i = first + pos
                index, _, setting = struct.unpack_from('<iii', ff, leaf)
                assert (index, setting, v2.u64(ff, leaf + 0x18)) == (CATEGORY_ID, FIRST_SETTING + i, cat_node)
                assert [k for k, _ in v2.rows_of(ff, v2.u64(ff, leaf + 0x20))] == list(range(len(items[i][2]))) + [v2.END_KEY]
                leaf_nodes.append((i, leaf))
    spans = [(v2.T_SETUP_ROWS, end), (v2.SETUP_NODE + 0x20, v2.SETUP_NODE + 0x30), (base, base + len(region)),
             (WORDS, WORDS + len(table)), (v2.CODE_BASE, v2.CODE_BASE + len(loader)), (LOOKUP_ENTRY, LOOKUP_ENTRY + 4),
             ] + ([(MODE_ENTRY, MODE_ENTRY + 4)] if boot_hook else [])
    spans += [(w['address'], w['address'] + 4) for w in static] + entries + film_spans
    rewritten = {PAGE_ORDINAL: v2.T_PAGE, CATEGORY_ORDINALS[0]: cat_nodes[0]}
    # Arena-resident slot leaves (picker_leaves, >= 0x400000) carry their ordinal only at runtime, so skip
    # the baked-ordinal check for them; their node_by_ordinal entries are left stock (resume never lands).
    checks = [(PAGE_ORDINAL, v2.T_PAGE)] + list(zip(CATEGORY_ORDINALS, cat_nodes)) \
        + [(ORDINALS[i], leaf) for i, leaf in leaf_nodes if leaf < 0x400000]
    for ordinal, node in checks:
        assert struct.unpack_from('<H', ff, node + 0x30)[0] == ordinal, ordinal
        expected = rewritten.get(ordinal, v2.u64(stock, NODE_BY_ORDINAL + 8 * ordinal))
        assert v2.u64(ff, NODE_BY_ORDINAL + 8 * ordinal) == expected, ordinal
    changed = [i for i in range(0, len(ff), 4096) if ff[i:i + 4096] != stock[i:i + 4096]]
    for page in changed:
        bad = [a for a in range(page, page + 4096) if ff[a] != stock[a] and not any(s <= a < e for s, e in spans)]
        assert not bad, f'unexpected change at {bad[0]:#x}'

    # FujiMod XP5 loader request ABI 3 (current card loaders): the loader fills the listed zero runs of the
    # image instead of reading them. A run must stay all zero in OUR image, or the change would be wiped at
    # boot: drop every 64 KiB block we changed from the runs (keeping at most 16, longest first).
    req = crc_off - 8
    # LEAN card (XCAPE_LEAN=1): with the stock selector (selector 1) the X-T5 reset stage loads the section table
    # and section 0 from the installed flash and the running firmware loads the later sections from it (FujiMod
    # recipe xt5-431 stock_selector; overlays are already cleared for the same reason). Only section 4 is kept
    # from the card (its flash decode goes to scratch). So sections 1, 2 and 5 on the card are overwritten:
    # blank them (none of our changes may be in them) and let the loader fill zeros instead of reading
    # ~23 MB. Camera: boot 15 s -> 5-6 s (FujiMod sd-boot-v1-startup card, divider 4).
    lean = os.environ.get('XCAPE_LEAN') == '1'
    if lean:
        for name, a, l in (('section1', 0x580000, 7336440), ('section2', 0xEA0000, 688086), ('section5', 0x28EB000, 15446016)):
            assert ff[a:a + l] == stock[a:a + l], f'lean: our image changes {name}'
            ff[a:a + l] = bytes(l)
            print(f'lean: {name} {a:#x}+{l:#x} blanked (reloaded from flash)')
    if v2.u64(mi, req) == 3 and lean:          # recompute the runs over the whole image: the 16 longest
        allz = [not any(ff[b:b + 0x10000]) for b in range(0, len(ff), 0x10000)]
        runs, i = [], 0
        while i < len(allz):
            if allz[i]:
                j = i
                while j < len(allz) and allz[j]:
                    j += 1
                end = min(j * 0x10000, len(ff))
                runs.append((i * 0x10000, end - i * 0x10000))
                i = j
            else:
                i += 1
        kept = sorted(sorted(runs, key=lambda r: -r[1])[:16])
        for a, l in kept:
            assert not any(ff[a:a + l]), f'zero run {a:#x} not zero'
        struct.pack_into('<Q', mi, req + 48, len(kept))
        for i in range(16):
            a, l = kept[i] if i < len(kept) else (0, 0)
            struct.pack_into('<QQ', mi, req + 56 + 16 * i, a, l)
        filled = sum(l for _, l in kept)
        print(f'lean loader runs: {len(kept)}, filled {filled / 1e6:.1f} MB, read {(len(ff) - filled) / 1e6:.1f} MB')
    elif v2.u64(mi, req) == 3:
        n = v2.u64(mi, req + 48)
        assert n <= 16, n
        runs = [(v2.u64(mi, req + 56 + 16 * i), v2.u64(mi, req + 64 + 16 * i)) for i in range(n)]
        kept = []
        for a, l in runs:
            start = a
            for b in range(a, a + l, 0x10000):
                if any(ff[b:b + 0x10000]):
                    if b > start:
                        kept.append((start, b - start))
                    start = b + 0x10000
            if a + l > start:
                kept.append((start, a + l - start))
        kept = sorted(sorted(kept, key=lambda r: -r[1])[:16])
        for a, l in kept:
            assert not any(ff[a:a + l]), f'zero run {a:#x} not zero'
        struct.pack_into('<Q', mi, req + 48, len(kept))
        for i in range(16):
            a, l = kept[i] if i < len(kept) else (0, 0)
            struct.pack_into('<QQ', mi, req + 56 + 16 * i, a, l)
        print(f'loader zero runs: {n} -> {len(kept)}' + ('' if kept == runs else ' (trimmed around our changes)'))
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
