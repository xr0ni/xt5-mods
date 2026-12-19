#!/usr/bin/env python3
"""Run the MOD MENU mod of a built card under Unicorn and check what the menu would read.

Maps the card's APP_A (mod region, card tables, menu_registry, card_bss), the runtime text slot RAM
and menu_cursor; stubs the stock file wrappers (open fails, mkdir succeeds: no card file); then:
  1. cursor on the MOD MENU page: lookup(191) -> page; slots hold "MOD MENU", the labels, and each
     row's current (initial) value; every leaf record names a filled slot or a stock id;
  2. cursor on each leaf: lookup(191) -> page; that leaf's records name its choices' texts;
  3. apply/value/valid through the stock entry words (the hooks): value follows apply; a stock
     setting replays the stock entry;
  4. cursor on SET UP: lookup(191) and lookup(128) give the stock nodes.
With CORE_BUILD_DIR (v8 SD cards): the core loads CARD_DIR/FUJIMOD/XCAPE.BIN into the arena through
emulated file wrappers (index check and refusal tested), then every check runs on what it loaded.
usage: python emu_mod_menu.py CARD_DIR MOD_BUILD_DIR [CORE_BUILD_DIR]   (needs `pip install unicorn`)
"""
import json
import os
import struct
import sys

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UcError
from unicorn.arm64_const import UC_ARM64_REG_SP, UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_X0, UC_ARM64_REG_X1, \
    UC_ARM64_REG_X2, UC_ARM64_REG_X3, UC_ARM64_REG_X4, UC_ARM64_REG_X5, UC_ARM64_REG_X6, UC_ARM64_REG_X7

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_mod_menu_v7 as v7
import build_card_v8 as v8
import emu_ports
from emu_target import fw

APP = (0x1100000, 0x1C40000)
SLOT_RAM, CURSOR = 0xBC3000, 0x23AA718
STACK, STOP = 0x7F000000, 0x7FF00000
SETUP_NODE, POWER_NODE = 0x1BC7340, 0x1BC5E40
CATEGORY_NODE = 0x1BC61F8          # SET UP section 192 (the sub-category stock node)
RET_FAIL, RET_OK = 0x52800260, 0x52800000          # mov w0, #0x13 / mov w0, #0
RET = 0xD65F03C0
STUBS = {0x1122a60: RET_FAIL, 0x1122748: RET_OK, 0x1122ba4: RET_FAIL, 0x1122bd8: RET_OK, 0x1122b70: RET_FAIL,
         0x1122c50: RET_FAIL}
APPLY, VALUE, VALID, AVAIL = 0x2BC8618, 0x2BD5CB8, 0x2BD3678, 0x2BDCBFC


def slot_text(uc, text_id):
    raw = uc.mem_read(0xBC35F8 + (text_id - 0x141D) * 0x42, 0x38)
    return raw.decode('utf-16le').split('\0')[0]


def main():
    card, mod_dir = sys.argv[1:3]
    core_dir = sys.argv[3] if len(sys.argv) > 3 else None
    ff = open(os.path.join(card, 'ffboot.bin'), 'rb').read()
    if core_dir:                                     # v8: the mod is an image-mode build at the arena
        manifest = json.load(open(os.path.join(mod_dir, 'manifest.json')))
        patches = {'words': [{'address': int(w['address'], 16), 'old': int(w['old'], 16), 'new': int(w['new'], 16),
                              'name': w.get('name')}
                             for w in manifest['words']]}
        mod_base = int(manifest['regions'][0]['address'], 16)
    else:
        patches = json.load(open(os.path.join(mod_dir, 'ram-patches.json')))
        mod_base = 0x1B98000
    sym = v7.symbols(os.path.join(mod_dir, 'mods.sym.txt'))
    uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    from unicorn import UC_HOOK_MEM_UNMAPPED
    uc.hook_add(UC_HOOK_MEM_UNMAPPED, lambda uc_, access, address, size, value, data:
                print(f'  unmapped access {access} at {address:#x} size {size} (pc {uc_.reg_read(UC_ARM64_REG_PC):#x})') and False)
    uc.mem_map(APP[0], APP[1] - APP[0])
    uc.mem_write(APP[0], ff[APP[0]:APP[1]])
    from unicorn import UC_HOOK_CODE

    def rtc(uc_, address, size, data):                # fuji_native_rtc_read: 2026-11-29 10:07:00
        uc.mem_write(uc.reg_read(UC_ARM64_REG_X0), bytes([26, 11, 29, 10, 7, 0]))
        uc.reg_write(UC_ARM64_REG_X0, 0)
        uc.reg_write(UC_ARM64_REG_PC, uc.reg_read(UC_ARM64_REG_LR))
    uc.hook_add(UC_HOOK_CODE, rtc, begin=0x13DC8CC, end=0x13DC8CC)
    for address, word in STUBS.items():
        uc.mem_write(address, struct.pack('<II', word, RET))
    # APP_B entries of the hooked stock functions: the runtime words, then a recognisable body.
    uc.mem_map(0x2BC8000, 0x15000)
    for site in (APPLY, VALUE, VALID, AVAIL):
        uc.mem_write(site + 4, struct.pack('<II', 0x52800f00 | 0, RET))   # mov w0, #0x78 (stock marker)
    mapped = [(APP[0], APP[1]), (0x2BC8000, 0x2BDD000)]
    # LUT FILM (lutfilm.c): NOSTALGIC NEG's seven colour-selector words, section 5 data (not in the card
    # image), at their stock 4.31 values.
    for address, word in emu_ports.LUTFILM_WORDS.items():
        try:
            uc.mem_map(address & ~0xFFF, 0x1000)
        except UcError:
            pass
        uc.mem_write(address, struct.pack('<I', word))
    for w in patches['words']:                       # any other hook word's page (APP_B: not in the image)
        page = w['address'] & ~0xFFF
        if not any(lo <= page < hi for lo, hi in mapped):
            try:
                uc.mem_map(page, 0x1000)
            except UcError:
                pass                                 # mapped above (NOSTALGIC NEG's selector words' pages)
            mapped.append((page, page + 0x1000))
    for w in ([] if core_dir else patches['words']):  # as the loader writes them (lookup: called directly)
        if w['address'] != v7.LOOKUP_ENTRY:
            assert struct.unpack('<I', uc.mem_read(w['address'], 4))[0] in (w['old'], 0), hex(w['address'])   # APP_B is not in the card image
            uc.mem_write(w['address'], struct.pack('<I', w['new']))
    if 'fm_jpeg_apply' in sym:                       # JPEG limits tables (lazy-stream RAM): not built yet
        uc.mem_map(0x4D9C000, 0x4000)
    uc.mem_map(SLOT_RAM, 0x2000)
    for page in (0x5F000, 0x2528000):               # trace.c save watcher reads: ThreadX task list, slot-1 card record
        try:
            uc.mem_map(page, 0x1000)                  # zeros: no tasks found, the watcher just runs
        except UcError:
            pass                                      # already mapped by an earlier region
    uc.mem_map(0x257C000, 0x2000)   # dot-LCD body-state cache (shutter/aperture/ISO/frames) for live_rd
    uc.mem_map(0x25BC000, 0x2000)   # body-state mirror (exposure mode/comp/metering) for live_rd
    # OPEN GATE (og_words.c): the display-rect hook calls two stock live-view helpers. The emulator maps
    # their pages but has no code there, so stub them: row_to_readout does nothing, readout_aspect fills the
    # output pair with (2, 3) -- the 3:2 aspect the real function returns for a patched readout. That makes
    # the hook take its override path here instead of faulting, so the emulator exercises it.
    for page in (0x2EBD000, 0x2EC0000):
        try:
            uc.mem_map(page, 0x1000)
        except UcError:
            pass
    uc.mem_write(fw(0x2EBDAD0), struct.pack('<I', 0xD65F03C0))                 # row_to_readout: ret
    uc.mem_write(fw(0x2EC06DC), struct.pack('<4I',                            # readout_aspect(w0, x1):
                                        0x52800042,                        #   mov w2, #2
                                        0x79000022,                        #   strh w2, [x1]
                                        0x52800062,                        #   mov w2, #3
                                        0xD65F03C0))                       #   ret
    for k in range(13):
        uc.mem_write(0xBC35F8 + k * 0x42, '?MSG_PLACEHOLDER'.encode('utf-16le'))
    uc.mem_map(CURSOR & ~0xFFF, 0x3000)
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 1))
    uc.mem_map(STACK - 0x10000, 0x10000)
    uc.mem_map(STOP, 0x1000)

    def call(address, *args, count=2_000_000):
        assert len(args) <= 8
        for reg, value in zip((UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3,
                               UC_ARM64_REG_X4, UC_ARM64_REG_X5, UC_ARM64_REG_X6, UC_ARM64_REG_X7), args):
            uc.reg_write(reg, value)
        uc.reg_write(UC_ARM64_REG_SP, STACK - 0x100)
        uc.reg_write(UC_ARM64_REG_LR, STOP)
        try:
            uc.emu_start(address, STOP, count=count)
        except UcError as e:
            raise SystemExit(f'fault at {uc.reg_read(UC_ARM64_REG_PC):#x}: {e}')
        return uc.reg_read(UC_ARM64_REG_X0)

    def cursor(node):
        uc.mem_write(CURSOR, struct.pack('<Q', node))

    lookup = sym['menu_registry_lookup'][0]            # the mod's override (the loader is linked to it)
    if core_dir:
        lookup = core_load_check(uc, call, card, mod_dir, core_dir, patches, cursor)
        if 'fm_halo_mem' in sym:                    # HALATION's block: the camera takes it from the heap (halo.c)
            HALO_HEAP = 0x7D000000
            uc.mem_map(HALO_HEAP, 0x40000)
            uc.mem_write(sym['fm_halo_mem'][0], struct.pack('<Q', HALO_HEAP))
        try:                                        # FM_MOVIE_FLAG_ADDR's page: 0 = not in MOVIE (badge, OPEN GATE)
            uc.mem_map(0x4AB7000, 0x1000)
        except UcError:
            pass
        uc.mem_write(0x04AB717C, struct.pack('<I', 0))

    # OPEN GATE 3:2 label (og_label.c). Its four sites are section 6 / the icon table, which ffboot.bin
    # does not carry, so the emulator supplies his 4.31 stock words there; the GVFF resources ARE in the
    # image, so build_icons() runs for real and must reproduce his 2252 / 2236 byte icons.
    if all(k in sym for k in ('fm_og_label_set', 'open_gate_crop_index', 'og_icon_shoot', 'og_icon_q')):
        for pg, n in ((0x58C000, 0x1000),             # the icon table
                      (0x58E000, 0x1000), (0x597000, 0x1000),   # the two row words we repoint
                      (0x5DB000, 0x2000), (0x5DF000, 0x2000), (0x5A2000, 0x1000),   # the stock GVFF resources
                      (0x992000, 0x2000), (0x98F000, 0x2000),
                      (0x4EBB000, 0x1000), (0x4EC4000, 0x1000),  # crop-index getter, movie-size test
                      (0x5186000, 0x1000), (0x5189000, 0x1000),  # LCD / EVF shooting panels
                      (0x5B000, 0x1000)):                        # FM_ICACHE_SYNC_ADDR
            try:
                uc.mem_map(pg, n)
            except UcError:
                pass
            # a lean card blanks section 1 (the camera reloads it from flash): read the stock firmware
            src = open(os.environ['EMU_STOCK_FFBOOT'], 'rb').read() if os.environ.get('EMU_STOCK_FFBOOT') else ff
            uc.mem_write(pg, src[pg:pg + n])
        for stub in (fw(0x14C9A18), fw(0x14C9780)):          # FM_MAPPER_ADDR (ok), FM_DCACHE_CLEAN_ADDR
            uc.mem_write(stub, struct.pack('<2I', 0x52800000, RET))   # mov w0,#0; ret
        uc.mem_write(0x5B890, struct.pack('<I', RET))                 # FM_ICACHE_SYNC_ADDR
        uc.mem_write(0x4EBB834, struct.pack('<I', 0xA9BF7BFD))        # his 4.31 words: the setup check
        uc.mem_write(0x4EBB83C, struct.pack('<I', 0x5280B1C0))
        uc.mem_write(0x4EC4518, struct.pack('<I', 0xA9BE7BFD))
        uc.mem_write(0x4EC4528, struct.pack('<I', 0x5280C6A0))
        SITES = ((0x51864BC, 0x97F4D4DE), (0x5189960, 0x97F4C7B5),
                 (0x58EA28, 0x005DBF20), (0x5975A8, 0x0098FF98),
                 (0x58E9E8, 0x005DFA38))
        for site, word in SITES:
            uc.mem_write(site, struct.pack('<I', word))
        uc.mem_write(sym['fm_og4k_on'][0], struct.pack('<I', 1))      # the label rides on OPEN GATE 4K
        if 'fm_xc_live' in sym:                                       # no card to write OGLBL.TXT to
            uc.mem_write(sym['fm_xc_live'][0], struct.pack('<I', 0))
        crop = sym['open_gate_crop_index'][0]

        # FIRST: with section 6 not loaded (its stock helper words read 0), the icon half must still land
        # -- that is the whole point of the split, since the shooting panel builds its sprites before any
        # menu interaction can run. The crop BLs must stay stock.
        uc.mem_write(0x4EBB834, struct.pack('<I', 0))
        uc.mem_write(0x4EC4518, struct.pack('<I', 0))
        assert call(sym['fm_og_label_set'][0], 1) == 0, 'without section 6 the set is partial'
        assert struct.unpack('<I', uc.mem_read(0x58EA28, 4))[0] == sym['og_icon_shoot'][0], \
            'the icon word must land with no section 6'
        assert struct.unpack('<I', uc.mem_read(0x51864BC, 4))[0] == 0x97F4D4DE, 'a BL must not land early'
        assert struct.unpack('<I', uc.mem_read(sym['fm_og_label_applied'][0], 4))[0] == 2, 'icons only'
        uc.mem_write(0x4EBB834, struct.pack('<I', 0xA9BF7BFD))       # section 6 arrives
        uc.mem_write(0x4EC4518, struct.pack('<I', 0xA9BE7BFD))
        assert call(sym['fm_og_label_set'][0], 1) == 1, 'fm_og_label_set(1) refused'
        assert struct.unpack('<I', uc.mem_read(sym['fm_og_label_applied'][0], 4))[0] == 4, 'all four applied'

        def blw(site):                                # decode a BL back to its target
            w = struct.unpack('<I', uc.mem_read(site, 4))[0]
            assert w >> 26 == 0x25, hex(w)
            d = w & 0x03FFFFFF
            if d & 0x02000000:
                d -= 0x04000000
            return site + d * 4

        assert blw(0x51864BC) == crop and blw(0x5189960) == crop, 'crop BLs do not reach open_gate_crop_index'
        assert struct.unpack('<I', uc.mem_read(0x58EA28, 4))[0] == sym['og_icon_shoot'][0], 'shoot icon row'
        assert struct.unpack('<I', uc.mem_read(0x5975A8, 4))[0] == sym['og_icon_q'][0], 'Q icon row'
        sizes = struct.unpack('<3I', uc.mem_read(sym['fm_og_label_icon_bytes'][0], 12))
        assert sizes == (2252, 2236, 3112), f'icon sizes {sizes}'
        # the crop text: the stock getter answers 6 and the size is 4K HQ -> the panel draws no crop text
        uc.mem_write(0x4EBB834, struct.pack('<2I', 0x528000C0, RET))   # mov w0,#6; ret
        uc.mem_write(0x4EC4518, struct.pack('<2I', 0x52800020, RET))   # mov w0,#1; ret
        assert call(crop) == 0, 'the 4K HQ crop index must be suppressed'
        assert struct.unpack('<I', uc.mem_read(sym['fm_og_label_hidden'][0], 4))[0] == 1, 'hidden counter'
        assert call(sym['fm_og_label_set'][0], 0) == 1, 'fm_og_label_set(0) refused'
        for site, word in SITES:
            assert struct.unpack('<I', uc.mem_read(site, 4))[0] == word, f'0x{site:x} not restored'
        # The label follows OPEN GATE 4K and nothing else: poll() is the only driver, so turning the
        # capture patch off must revert the label by itself, and turning it on must bring it back.
        uc.mem_write(sym['fm_og4k_on'][0], struct.pack('<I', 0))
        call(sym['fm_og_label_poll'][0])
        for site, word in SITES:
            assert struct.unpack('<I', uc.mem_read(site, 4))[0] == word, f'0x{site:x} not reverted by poll'
        assert struct.unpack('<I', uc.mem_read(sym['fm_og_label_on'][0], 4))[0] == 0, 'label still on'
        uc.mem_write(sym['fm_og4k_on'][0], struct.pack('<I', 1))
        call(sym['fm_og_label_poll'][0])
        assert struct.unpack('<I', uc.mem_read(sym['fm_og_label_applied'][0], 4))[0] == 4, 'poll did not reapply'
        assert struct.unpack('<I', uc.mem_read(sym['fm_og_label_on'][0], 4))[0] == 1, 'label not on'
        # fail-closed: one foreign word and nothing at all is written
        before = struct.unpack('<I', uc.mem_read(0x51864BC, 4))[0]
        uc.mem_write(0x5189960, struct.pack('<I', 0xDEADBEEF))
        assert call(sym['fm_og_label_set'][0], 1) == 0, 'a foreign word must refuse the table'
        assert struct.unpack('<I', uc.mem_read(0x51864BC, 4))[0] == before, 'refused set wrote anyway'
        assert struct.unpack('<I', uc.mem_read(sym['fm_og_label_fault_site'][0], 4))[0] == 0x5189960, 'fault site'
        uc.mem_write(0x5189960, struct.pack('<I', 0x97F4C7B5))
        uc.mem_write(sym['fm_og4k_on'][0], struct.pack('<I', 0))       # restore: OPEN GATE 4K off
        call(sym['fm_og_label_poll'][0])                                # ...and the label with it
        print('open gate label ok: 5 words, follows OPEN GATE 4K, icons %d + %d + %d B' % sizes)

    # LUT FILMS icons (filmicon.c): 4 getter gates and 10 icon-id bounds in section 6 (not in the card: seeded
    # with the stock words, the same on 4.31 and 4.32), icons built from the stock ETERNA icons in the image
    # and compared byte for byte with tools/film_icons.py. The words are left on for lutfilm_check.
    if 'fm_film_icons_build' in sym:
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
        import film_icons
        src = open(os.environ['EMU_STOCK_FFBOOT'], 'rb').read() if os.environ.get('EMU_STOCK_FFBOOT') else ff
        lay, glyphs = film_icons.parse_header()
        pages = set(range(0x58C000, 0x59E000, 0x1000))
        for t in lay:
            at = struct.unpack_from('<Q', src, film_icons.ICON_TABLE + 16 * t['icon'] + 8)[0]
            pages |= set(range(at & ~0xFFF, at + t['bytes'] + 0x1000, 0x1000))
        for pg in sorted(pages):
            try:
                uc.mem_map(pg, 0x1000)
            except UcError:
                pass
            uc.mem_write(pg, src[pg:pg + 0x1000])
        for pg in (0x4E70000, 0x4E72000, 0x5250000, 0x5255000, 0x5B000):
            try:
                uc.mem_map(pg, 0x1000)
            except UcError:
                pass
        for stub in (fw(0x14C9A18), fw(0x14C9780)):          # FM_MAPPER_ADDR (ok), FM_DCACHE_CLEAN_ADDR
            uc.mem_write(stub, struct.pack('<2I', 0x52800000, RET))
        uc.mem_write(0x5B890, struct.pack('<I', RET))                 # FM_ICACHE_SYNC_ADDR
        GETTERS = (0x5255374, 0x52553C4, 0x5255414, 0x5255464)
        BOUNDS = ((0x4E70214, 0xD2822341), (0x4E72090, 0xD2822340), (0x4E723EC, 0xD2822341),
                  (0x4E7264C, 0xD2822341), (0x4E72D38, 0xD2822341), (0x525013C, 0xD2822343),
                  (0x5250210, 0xD2822341), (0x525512C, 0xD2822342), (0x52555BC, 0xD2822341),
                  (0x52556C4, 0xD2822341))
        w32 = lambda a: struct.unpack('<I', uc.mem_read(a, 4))[0]
        r32 = lambda name: w32(sym[name][0])
        MEM, LETTERS = 0x7E400000, 0x7E410000
        uc.mem_map(MEM, 0x20000)
        letters = 'R1KAMW29'
        uc.mem_write(LETTERS, letters.encode())
        assert call(sym['fm_film_icons_build'][0], LETTERS, MEM) == 1, 'templates refused'
        # section 6 not loaded (zeros): nothing written
        assert call(sym['fm_film_icons_write'][0], 1) == 0 and w32(GETTERS[0]) == 0, 'wrote without section 6'
        for a in GETTERS:
            uc.mem_write(a, struct.pack('<I', 0x929FFFE1))
        for a, w in BOUNDS:
            uc.mem_write(a, struct.pack('<I', w))
        assert call(sym['fm_film_icons_write'][0], 1) == 1 and r32('fm_icon_applied') == 1, 'words refused'
        for k, a in enumerate(GETTERS):
            w = w32(a)
            assert w >> 26 == 0x05, hex(w)
            d = w & 0x3FFFFFF
            d = d - (1 << 26) if d & (1 << 25) else d
            assert a + 4 * d == sym['fm_icon_gate%d' % k][0], 'gate %d' % k
        for a, w in BOUNDS:
            assert w32(a) == (w & ~(0xFFFF << 5)) | (0x1132 << 5), hex(a)
        for k, ch in enumerate(letters):
            for z, t in enumerate(lay):
                i = 3 * k + z
                ident = 0xFF000000 + 0x111B + i
                at = film_icons.struct.unpack_from('<Q', src, film_icons.ICON_TABLE + 16 * t['icon'] + 8)[0]
                tpl = src[at:at + t['bytes']]
                ref = film_icons.build(tpl, t, *glyphs[ch])
                size = struct.unpack('<I', uc.mem_read(sym['fm_icon_bytes'][0] + 4 * i, 4))[0]
                assert size == len(ref), (ch, z, size, len(ref))
                assert call(sym['fm_icon_gate3'][0], ident) == MEM + 2048 * i, 'gate data'
                assert bytes(uc.mem_read(MEM + 2048 * i, size)) == ref, f'icon {ch} size {z} differs from tools/film_icons.py'
                ww, hh = struct.unpack_from('<HH', src, film_icons.ICON_TABLE + 16 * t['icon'])
                assert call(sym['fm_icon_gate0'][0], ident) == ww and call(sym['fm_icon_gate1'][0], ident) == hh
                assert call(sym['fm_icon_gate2'][0], ident) == 1, 'gate kind'
        assert call(sym['fm_film_icons_write'][0], 0) == 1 and w32(GETTERS[2]) == 0x929FFFE1 and \
            w32(BOUNDS[3][0]) == BOUNDS[3][1], 'off did not restore stock'
        uc.mem_write(BOUNDS[5][0], struct.pack('<I', 0xD503201F))   # a foreign word: refuse everything
        assert call(sym['fm_film_icons_write'][0], 1) == 0 and w32(GETTERS[0]) == 0x929FFFE1 and \
            r32('fm_icon_fault_site') == BOUNDS[5][0], 'a foreign word must refuse the set'
        uc.mem_write(BOUNDS[5][0], struct.pack('<I', BOUNDS[5][1]))
        assert call(sym['fm_film_icons_write'][0], 1) == 1
        print('film icons ok: 24 icons (3 sizes x 8 letters) = tools/film_icons.py byte for byte, 4 gates + 10 '
              'bounds, nothing without section 6, stock back on off, a foreign word refuses')

    # OPEN GATE (og_words.c): one switch, 51 words -- the capture words, the 6.2K live-view set, both 4K
    # HQ frame-rate halves and the 6.2K container height cell. Section 5 (0x28eb000..0x37a6000) holds most
    # of them and is not in the emulator, so seed every word with its stock value and give the rect hook's
    # helpers theirs. The playback table is section 6 (the lazy UI stream), so it is seeded here too.
    if 'fm_og4k_set' in sym:
        for _pg in (0x57DB000,):                     # the player's two size tables, one page
            try:
                uc.mem_map(_pg, 0x1000)
            except UcError:
                pass
        for _at, _st in ((0x057DBEE8, 0x00F00140), (0x057DBEEC, 0x00000001),
                         (0x057DB000, 0x00700140), (0x057DB004, 0x00000001)):
            uc.mem_write(_at, struct.pack('<I', _st))
    if 'fm_og4k_set' in sym:
        _base, _size = sym['og4k']
        assert _size == 51 * 12, _size
        _words = []
        for _i in range(51):
            _a, _s, _p = struct.unpack('<3I', uc.mem_read(_base + _i * 12, 12))
            _words.append((_a, _s))
        for a, stock in _words:                      # every word stock, so the fail-closed check passes
            pg = a & ~0xFFF
            try:
                uc.mem_map(pg, 0x1000)               # zeros; the stock word below is what matters
            except UcError:
                pass
            uc.mem_write(a, struct.pack('<I', stock))
        for _at, _w in ((fw(0x015778A0), 0xAA0003E3), (fw(0x02EBDAD0), 0x90002622), (fw(0x02EC06DC), 0x7100241F)):
            try:
                uc.mem_map(_at & ~0xFFF, 0x1000)     # the rect hook's helpers, checked before it writes
            except UcError:
                pass
            uc.mem_write(_at, struct.pack('<I', _w))
        cell, reread = 0x01ACF2D0, 0x03381F90
        assert struct.unpack('<I', uc.mem_read(cell, 4))[0] == 3510, 'stock 6.2K cell'
        assert call(sym['fm_og4k_set'][0], 1) == 1, 'open gate refused (fault %s word %s)' % (
            hex(struct.unpack('<I', uc.mem_read(sym['fm_og4k_fault_site'][0], 4))[0]),
            hex(struct.unpack('<I', uc.mem_read(sym['fm_og4k_fault_word'][0], 4))[0]))
        assert struct.unpack('<I', uc.mem_read(cell, 4))[0] == 4160, 'the 6.2K cell must come with open gate'
        assert struct.unpack('<I', uc.mem_read(reread, 4))[0] == 0x10401860, 'the readout height must be patched'
        assert struct.unpack('<I', uc.mem_read(sym['fm_og6k_on'][0], 4))[0] == 1, '6K flag mirrors open gate'
        # the 6.2K live-view set: the 16:9 override becomes tst/b.ne and the 6.2K standby pairs 157-160
        # move onto the record rows 207-210.
        assert struct.unpack('<I', uc.mem_read(fw(0x02EC06E8), 4))[0] == 0x721E781F, 'override: tst'
        assert struct.unpack('<I', uc.mem_read(fw(0x02EC06EC), 4))[0] == 0x540000A1, 'override: b.ne'
        for _i, _row in enumerate((207, 208, 209, 210)):
            for _slot in (0, 1):
                _at = 0x033936E8 + _i * 8 + _slot * 4
                assert struct.unpack('<I', uc.mem_read(_at, 4))[0] == _row, \
                    'pair %d slot %d must name row %d' % (157 + _i, _slot, _row)
        # both 4K HQ frame-rate halves: 25p / 29.97p must leave the 16:9 standby rows too
        for _i, _row in enumerate((211, 212)):
            for _slot in (0, 1):
                _at = 0x03393948 + _i * 8 + _slot * 4
                assert struct.unpack('<I', uc.mem_read(_at, 4))[0] == _row, \
                    'pair %d slot %d must name row %d' % (233 + _i, _slot, _row)
        # playback: the player's two size tables must accept 3264x2160
        for _at, _v, _what in ((0x057DBEE8, 0x08700CC0, 'play row 1 = 3264x2160'),
                               (0x057DBEEC, 0x00000009, 'play row 1 code 9'),
                               (0x057DB000, 0x08700CC0, 'class row 4 = 3264x2160'),
                               (0x057DB004, 0x00000006, 'class row 4 = class 6')):
            assert struct.unpack('<I', uc.mem_read(_at, 4))[0] == _v, _what
        assert struct.unpack('<I', uc.mem_read(sym['fm_og_play_applied'][0], 4))[0] == 4, '4 play words'
        # the 6.2K icon becomes [6.2K]3:2 with the same single switch
        if 'fm_og_label_poll' in sym and 'og_icon_62k' in sym:
            call(sym['fm_og_label_poll'][0])
            assert struct.unpack('<I', uc.mem_read(0x58E9E8, 4))[0] == sym['og_icon_62k'][0], \
                'the 6.2K icon must become 3:2 with open gate on'
            assert struct.unpack('<I', uc.mem_read(sym['fm_og_label_applied'][0], 4))[0] == 5, 'five words'
        assert call(sym['fm_og4k_set'][0], 0) == 1, 'open gate off refused'
        assert struct.unpack('<I', uc.mem_read(cell, 4))[0] == 3510, 'the 6.2K cell must revert with open gate'
        assert struct.unpack('<I', uc.mem_read(reread, 4))[0] == 0x0DB81860, 'readout height not restored'
        assert struct.unpack('<I', uc.mem_read(sym['fm_og6k_on'][0], 4))[0] == 0, '6K flag must clear'
        # playback words revert with it, and a playback fault must NOT disable open gate: the two tables
        # are independent because the playback stock words are section 6 and cannot be re-derived here.
        assert struct.unpack('<I', uc.mem_read(0x057DBEE8, 4))[0] == 0x00F00140, 'play row 1 not restored'
        assert struct.unpack('<I', uc.mem_read(0x057DB000, 4))[0] == 0x00700140, 'class row 4 not restored'
        assert struct.unpack('<I', uc.mem_read(sym['fm_og_play_applied'][0], 4))[0] == 0, 'play words not cleared'
        uc.mem_write(0x057DBEE8, struct.pack('<I', 0xDEADBEEF))        # a foreign playback word
        assert call(sym['fm_og4k_set'][0], 1) == 1, 'a playback mismatch must not refuse open gate'
        assert struct.unpack('<I', uc.mem_read(0x03381F90, 4))[0] == 0x10401860, 'open gate words must apply'
        assert struct.unpack('<I', uc.mem_read(sym['fm_og_play_fault_site'][0], 4))[0] == 0x057DBEE8, \
            'the playback fault site must be recorded'
        assert struct.unpack('<I', uc.mem_read(sym['fm_og_play_applied'][0], 4))[0] == 0, 'play words refused'
        assert struct.unpack('<I', uc.mem_read(0x057DB000, 4))[0] == 0x00700140, 'a refused table writes nothing'
        uc.mem_write(0x057DBEE8, struct.pack('<I', 0x00F00140))
        assert call(sym['fm_og4k_set'][0], 0) == 1, 'open gate off refused (2)'
        if 'fm_og_label_poll' in sym and 'og_icon_62k' in sym:
            call(sym['fm_og_label_poll'][0])
            assert struct.unpack('<I', uc.mem_read(0x58E9E8, 4))[0] == 0x005DFA38, \
                'the 6.2K icon must go back to stock'
        # XMOD: never under a running movie stream. In MOVIE a change is held; it is written once out of MOVIE
        # (fm_og4k_poll), and so is the re-apply after the section 5 reload.
        if 'fm_og_deferred' in sym:
            MOVIE = 0x04AB717C
            rd = lambda a: struct.unpack('<I', uc.mem_read(a, 4))[0]
            uc.mem_write(MOVIE, struct.pack('<I', 1))
            assert call(sym['fm_og4k_set'][0], 1) == 1 and rd(reread) == 0x0DB81860, 'ON in MOVIE must be held'
            call(sym['fm_og4k_poll'][0])
            assert rd(reread) == 0x0DB81860 and rd(sym['fm_og4k_on'][0]) == 0, 'still held while in MOVIE'
            uc.mem_write(MOVIE, struct.pack('<I', 0))
            call(sym['fm_og4k_poll'][0])
            assert rd(reread) == 0x10401860 and rd(cell) == 4160 and rd(sym['fm_og4k_on'][0]) == 1, 'applied out of MOVIE'
            uc.mem_write(MOVIE, struct.pack('<I', 1))
            assert call(sym['fm_og4k_set'][0], 0) == 1 and rd(reread) == 0x10401860, 'OFF in MOVIE must be held'
            call(sym['fm_og4k_poll'][0])
            assert rd(reread) == 0x10401860 and rd(cell) == 4160, 'still on while in MOVIE'
            uc.mem_write(MOVIE, struct.pack('<I', 0))
            call(sym['fm_og4k_poll'][0])
            assert rd(reread) == 0x0DB81860 and rd(cell) == 3510 and rd(sym['fm_og4k_on'][0]) == 0, 'reverted out of MOVIE'
            assert call(sym['fm_og4k_set'][0], 1) == 1 and rd(reread) == 0x10401860, 'ON out of MOVIE: at once'
            uc.mem_write(MOVIE, struct.pack('<I', 1))
            for a, stock in _words[:37]:                 # the section 5 reload puts the words back
                uc.mem_write(a, struct.pack('<I', stock))
            call(sym['fm_og4k_poll'][0])
            assert rd(reread) == 0x0DB81860, 'no re-apply under a running movie stream'
            uc.mem_write(MOVIE, struct.pack('<I', 0))
            call(sym['fm_og4k_poll'][0])
            assert rd(reread) == 0x10401860, 're-applied out of MOVIE'
            assert call(sym['fm_og4k_set'][0], 0) == 1 and rd(reread) == 0x0DB81860 and rd(cell) == 3510, 'off again'
            assert rd(sym['fm_og_deferred'][0]) == 2, rd(sym['fm_og_deferred'][0])
            print('open gate movie ok: ON and OFF in MOVIE held until out of it, reload re-apply waits too')
        print('open gate ok: one switch, 51 words, 6.2K cell + live-view set + both 4K fps halves, all reverts')

    # The DISP rect hook (fm_og4k_rect). The stock picker's answer decides which plane the rect is for:
    # column 2 = 960x640 (standby, w2 == 0), column 6 = 960x540 (recording) where column 1 is the 1.19x
    # stretch until the buffer catches up -> OG_LV_SETTLE. The hook must never do card I/O on this path.
    if 'fm_og4k_rect' in sym:
        for pg, n in ((0x3381000, 0x1000), (0x4AB7000, 0x1000), (0x4BA0000, 0x1000)):
            try:
                uc.mem_map(pg, n)
            except UcError:
                pass
        PICK = fw(0x015778A0)
        uc.mem_write(fw(0x02EBDAD0), struct.pack('<I', RET))                # row_to_readout: ret

        def poke(addr, *words):                                         # code write + invalidate the TB
            uc.mem_write(addr, struct.pack('<%dI' % len(words), *words))
            try:
                uc.ctl_flush_tb()                                       # Unicorn caches translations;
            except Exception:                                           # rewriting code needs this
                uc.ctl_remove_cache(addr, addr + 4 * len(words))

        def aspect_fn(w0, w2):                                          # readout_aspect -> (w0, w2)
            poke(fw(0x02EC06DC), w0, w2, 0xB9000022, RET)

        def pick(col):                                                  # the stock picker's answer
            poke(PICK, 0x52800000 | (col << 5), RET)

        pick(2)
        aspect_fn(0x52800042, 0x72A00062)                               # movz w2,#2 / movk w2,#3 -> (2,3)
        uc.mem_write(0x03381F90, struct.pack('<I', 0x10401860))         # open gate sentinel
        uc.mem_write(0x04AB717C, struct.pack('<I', 1))                  # driver running
        uc.mem_write(0x04AB70A0, struct.pack('<I', 0x0D))               # profile: 4K HQ
        uc.mem_write(0x04BA0F78, struct.pack('<I', 100))                # active row in the band
        aspect = 0x7E000000
        uc.mem_map(aspect, 0x1000)
        uc.mem_write(aspect, struct.pack('<2H', 9, 16))                 # a 16:9 request
        rect = sym['fm_og4k_rect'][0]

        def settle(n=64):                                               # n consecutive frames, same row
            for _ in range(n):
                call(rect, aspect, 0, 1)

        # w2 == 0 is the standby plane: answer 3:2 immediately.
        assert call(rect, aspect, 0, 0) == 1, 'standby (column 2) must take the 3:2 rect at once'
        # w2 != 0 is the recording plane: wait for the buffer to follow the row.
        pick(6)                                                         # what the stock picker answers there
        assert call(rect, aspect, 0, 1) == 6, 'column 6 must stay stock until the buffer catches up'
        settle(70)
        assert call(rect, aspect, 0, 1) == 1, 'column 6 must take 3:2 once the row has settled'
        # 6.2K now takes the 3:2 rect too: its standby pairs 157-160 are moved onto the record rows
        # 207-210 (readout 20), so the live-view buffer is sized 960x640 and column 1 fits.
        uc.mem_write(sym['fm_og6k_on'][0], struct.pack('<I', 1))
        uc.mem_write(0x04AB70A0, struct.pack('<I', 0x0F))
        pick(2)
        assert call(rect, aspect, 0, 0) == 1, '6.2K standby must take the 3:2 rect'
        pick(6)
        settle(70)
        assert call(rect, aspect, 0, 1) == 1, '6.2K recording must take the 3:2 rect after the settle'
        # a size that is neither: stock
        uc.mem_write(0x04AB70A0, struct.pack('<I', 0x0C))
        pick(2)
        assert call(rect, aspect, 0, 0) == 2, 'another size must stay stock'
        uc.mem_write(sym['fm_og6k_on'][0], struct.pack('<I', 0))
        uc.mem_write(0x04AB70A0, struct.pack('<I', 0x0D))
        pick(2)                                                         # the guard branches fall through
        # guards
        uc.mem_write(0x03381F90, struct.pack('<I', 0x0DB81860))         # capture patch off
        assert call(rect, aspect, 0, 0) == 2, 'no open gate -> stock'
        uc.mem_write(0x03381F90, struct.pack('<I', 0x10401860))
        uc.mem_write(0x04BA0F78, struct.pack('<I', 400))                # outside the band
        assert call(rect, aspect, 0, 0) == 2, 'a row outside the band must stay stock'
        uc.mem_write(0x04BA0F78, struct.pack('<I', 100))
        uc.mem_write(aspect, struct.pack('<2H', 3, 2))                  # not a 16:9 request
        assert call(rect, aspect, 0, 0) == 2, 'a non-16:9 request must stay stock'
        uc.mem_write(aspect, struct.pack('<2H', 9, 16))
        aspect_fn(0x52800082, 0x72A00062)                              # readout aspect (16, 9): not 3:2
        assert call(rect, aspect, 0, 0) == 2, 'a 16:9 readout must stay stock'
        aspect_fn(0x52800042, 0x72A00062)
        uc.mem_write(0x04AB70A0, struct.pack('<I', 0x0D))

        # The hook runs on the display task: it must never do blocking card I/O there. Point write_file at
        # a trap and drive every branch; an I/O call would fault the test.
        if 'write_file' in sym:
            _wf = struct.unpack('<I', uc.mem_read(sym['write_file'][0], 4))[0]
            poke(sym['write_file'][0], 0xD4200000)                     # brk #0
            for _w2, _row, _prof in ((0, 100, 0x0D), (1, 100, 0x0D), (1, 207, 0x0F), (0, 400, 0x0F)):
                uc.mem_write(0x04BA0F78, struct.pack('<I', _row))
                uc.mem_write(0x04AB70A0, struct.pack('<I', _prof))
                call(rect, aspect, 0, _w2)                              # must return, not fault
            poke(sym['write_file'][0], _wf)                            # the menu path may write again
            print('open gate rect ok: no card I/O on the display path')
        uc.mem_write(0x04AB717C, struct.pack('<I', 0))                  # back to stills for what follows
        uc.mem_write(0x03381F90, struct.pack('<I', 0x0DB81860))         # and the sentinel to stock
        print('open gate rect ok: column 2 immediate, column 6 after settle, 4K HQ + 6.2K, guards stock')

    page = v7.v2.T_PAGE
    records = sym['leaf_records'][0]
    items, cats = v8.items_of(open(os.path.join(mod_dir, 'region.bin'), 'rb').read(), mod_base, sym)

    def record_text(i, k):                       # leaf_records[i][k] (per global item i)
        r = struct.unpack_from('<4Q', uc.mem_read(records + (i * (v8.MAX_CHOICES + 1) + k) * 0x60, 32))
        assert r[1] == r[2], (i, k, r)
        return r[1] if r[1] < 0x141D else slot_text(uc, r[1])

    def node_rows(node):                         # [(key, child)] of a node's children
        return v7.v2.rows_of(ff, v7.v2.u64(ff, node + 0x20))

    END = v7.v2.END_KEY
    cat_nodes = [child for k, child in node_rows(page) if k != END]    # MOD MENU rows -> category nodes
    assert len(cat_nodes) == len(cats)
    # Xcape gate (fm_xcape_on): OFF by default -> the override is PURE stock (MENU opens the stock menu,
    # not Xcape). Verify id 191 does NOT resolve to the MOD MENU page while off, then turn it ON (what the
    # rear-dial PUSH does on the camera) for the rest of the menu-path checks.
    xcape_on = sym['fm_xcape_on'][0]
    uc.mem_write(xcape_on, struct.pack('<I', 0))
    cursor(page)
    assert call(lookup, 191) != page, 'Xcape OFF: id 191 must resolve to the stock menu, not the MOD MENU page'
    uc.mem_write(xcape_on, struct.pack('<I', 1))
    # MOD MENU page: the cursor on it resolves id 191 to the page and shows the sub-category names.
    cursor(page)
    assert call(lookup, 191) == page
    assert slot_text(uc, 0x1425) == 'MOD MENU'
    for c, (name, first, count, _sc) in enumerate(cats):
        assert slot_text(uc, v8.pool_slot(c)) == name, (c, slot_text(uc, v8.pool_slot(c)))
    print('MOD MENU page ok:', [cats[c][0] for c in range(len(cats))])
    page_rec = v7.v2.u64(ff, page + 0x28)
    for c in range(len(cats)):
        title, l0, l1, l2 = struct.unpack_from('<4Q', ff, page_rec + c * 0x60)
        assert title == 0x35A and l1 == v8.pool_slot(c), ('category record must be a settings row naming labels[1]', c, hex(title), hex(l1))
    # Each sub-category page: id 192 resolves to that category; it shows its items' labels and values.
    for c, (name, first, count, shared) in enumerate(cats):
        cat = cat_nodes[c]
        cursor(cat)
        assert call(lookup, 192) == cat, (name, 'id 192 -> category')
        assert call(lookup, 191) == page, (name, 'id 191 -> MOD MENU')
        leaf_nodes = [child for k, child in node_rows(cat) if k != END]
        assert len(leaf_nodes) == count
        if shared:
            # RECIPES: each slot row has its OWN leaf (distinct setting/ordinal), all pointing at the one
            # picker rows/records arena filled at runtime from the card catalog (not emulated here).
            # Check the per-slot leaves are distinct, their labels, and that each resolves to the category.
            assert len(set(leaf_nodes)) == count, (name, 'each slot needs its own leaf')
            # Closed category page (cursor on cat, rendered above): all slot labels sit at slots 4.. in
            # order. The picker popup (right slots, filled at runtime) is not emulated. Check every label
            # here, then that each slot leaf resolves to the category (that moves the cursor, so do it last).
            for pos in range(count):
                i = first + pos
                label_slot = v8.pool_slot(len(cats) + pos)
                assert slot_text(uc, label_slot) == items[i][0], (name, i, slot_text(uc, label_slot))
            for pos in range(count):
                cursor(leaf_nodes[pos])
                assert call(lookup, 192) == cat, (name, first + pos, 'slot leaf id 192 -> parent category')
            cursor(cat)
            print(f'  {name}: {count} slots -> per-slot picker leaves ok')
            continue
        for pos in range(count):
            i = first + pos
            cursor(cat)                                  # back on the page (the last row left it in a leaf)
            assert call(lookup, 192) == cat
            label_slot = v8.pool_slot(len(cats) + pos)   # item labels sit after the category-name slots
            assert slot_text(uc, label_slot) == items[i][0], (name, i, slot_text(uc, label_slot),
                [(j, slot_text(uc, v8.pool_slot(j))) for j in range(12)])
            assert record_text(i, items[i][1]) == items[i][2][items[i][1]], (i, record_text(i, items[i][1]))
            end = uc.mem_read(records + (i * (v8.MAX_CHOICES + 1) + len(items[i][2])) * 0x60, 0x60)
            assert end == b'\xff' * 0x60, f'item {i} sentinel'
            # a leaf: id 192 resolves to its parent category; its choices fill.
            leaf = leaf_nodes[pos]
            cursor(leaf)
            assert call(lookup, 192) == cat, (i, 'leaf id 192 -> parent category')
            got = [record_text(i, k) for k in range(len(items[i][2]))]
            assert got == items[i][2], (i, got)
            cursor(cat)
        print(f'  {name}: {count} items ok')
    # Gates: by virtual setting, independent of nesting.
    cursor(page)
    shared_items = set()
    for (nm, first, count, shared) in cats:
        if shared:
            shared_items.update(range(first, first + count))
    for i, (name, initial, texts) in enumerate(items):
        setting = 0xE02 + i
        if i in shared_items:
            # RECIPES picker slot: APPLY runs the recipe action (not a value store) so the
            # apply->value round-trip does not hold; just prove the gates answer and never crash.
            call(VALUE, setting); call(APPLY, setting, 9999); call(VALID, 1, setting, 0); call(AVAIL, setting, 0)
            continue
        assert call(VALUE, setting) == initial
        last = len(texts) - 1
        call(APPLY, setting, last)
        assert call(VALUE, setting) == last, i
        assert call(VALID, 1, setting, last) == 1 and call(VALID, 1, setting, last + 1) == 0 and call(VALID, 2, setting, 0) == 0
        assert call(AVAIL, setting, 0) == 0
    for site, args in ((APPLY, (0x14B, 0)), (VALUE, (0x14B,)), (VALID, (1, 0x14B, 0)), (AVAIL, (0x14B, 0))):
        assert call(site, *args) == 0x78, hex(site)
    print('gates ok')
    # Stock lookups: not ours -> the real sections (191 POWER MANAGEMENT, 192 section node, 128 SET UP).
    cursor(SETUP_NODE)
    assert call(lookup, 191) == POWER_NODE and call(lookup, 192) == CATEGORY_NODE
    assert call(lookup, 128) == SETUP_NODE and call(lookup, 99999) == 0
    # MENU reopening: stock calls the lookup before the cursor holds a node (framing_v1..v1d went
    # black here by reading through it). Unmapped / small cursor values must never be read.
    for stale in (0x19, 0xDEAD0000, 0xFFFFFFFFFFFFFFF0):
        cursor(stale)
        for active in (0, 1):
            uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', active))
            assert call(lookup, 191) == POWER_NODE and call(lookup, 192) == CATEGORY_NODE and call(lookup, 128) == SETUP_NODE, hex(stale)
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 1))
    print('stock lookups ok (including stale cursor values)')
    # The MOD MENU page (its category-name rows) is drawn while the cursor is still on SET UP, before
    # it is one of ours: the category names must be written on that lookup too (camera: they were blank).
    for c in range(len(cats)):
        uc.mem_write(0xBC35F8 + (v8.pool_slot(c) - 0x141D) * 0x42, bytes(2))   # clear the slot
    cursor(SETUP_NODE)
    call(lookup, 191)
    for c, (name, _, _, _) in enumerate(cats):
        assert slot_text(uc, v8.pool_slot(c)) == name, ('names not written off our nodes', c, slot_text(uc, v8.pool_slot(c)))
    print('category names written with the cursor off our nodes ok')
    if 'fm_focal_on' in sym:
        uc.mem_write(sym['fm_focal_on'][0], b'\x00\x00\x00\x00')   # Focal marker off: leave osd_check's plane assertions stock
    if 'fm_xcape_on' in sym:
        uc.mem_write(sym['fm_xcape_on'][0], b'\x00\x00\x00\x00')   # Xcape takeover off: osd_check tests the credits/guides path
    osd_check(uc, call, sym, items)
    if 'fm_xcape_draw' in sym:
        xcape_check(uc, call, sym)
    park_check(uc, call, sym, ff)
    if 'fm_still_probe_encode' in sym:
        still_probe_check(uc, call, sym, items)
    if 'fm_xpan_profile' in sym:
        xpan_check(uc, call, sym, items)
    if 'fm_shot_geometry' in sym:                 # x70 ports: DIGITAL CROP/MATTE/TONE geometry, Exif, sidecars
        emu_ports.HOOK_WORDS = patches['words']
        emu_ports.ports_check(uc, call, sym, items, APPLY)
    if 'fm_tone_apply' in sym:                    # TONE/MATTE pixel effects
        emu_ports.ports_pixels_check(uc, call, sym, items, APPLY)
    if 'fm_trace_log' in sym:                     # hang trace + card guard
        opens = [0]

        def count_open(uc_, address, size, data):
            opens[0] += 1
        uc.hook_add(UC_HOOK_CODE, count_open, begin=0x1122a60, end=0x1122a60)   # stub fs_file_open
        emu_ports.trace_check(uc, call, sym, lambda: opens[0])
        emu_ports.card_signal_check(uc, call, sym)
    if 'fm_hang_build' in sym:                    # hang dump to the card
        hang_check(uc, call, sym)
    if 'fm_desqueeze_resample' in sym:
        desqueeze_check(uc, call, sym)
    if 'fm_focal_marker' in sym:
        focal_check(uc, call, sym)
    if 'fm_nr_cfg_read' in sym:
        nr_check(uc, call, sym, items)
    if 'fm_stamp_apply' in sym:
        stamp_check(uc, call, sym, items)
    if 'fm_borders_apply' in sym:
        borders_check(uc, call, sym, items)
    if 'fm_halation_apply' in sym:
        halation_check(uc, call, sym, items)
    if 'fm_jpeg_apply' in sym:
        jpeg_check(uc, call, sym, items)
    if not core_dir:
        loader_check(uc, call, patches)
    else:
        reload_check(uc, call, sym, patches, lookup)
    if 'fm_airdrop_boot' in sym:
        airdrop_check(uc, call, sym)


def reload_check(uc, call, sym, patches, core_lookup):
    """The section 5 reload (core.c rehook): the camera puts APP_B back from flash ~21.5-25 s after power-on.
    With every hook word back at stock, MENU closed: one OSD frame only notes it, the second installs every
    word again (DIAG counter, REHOOK trace). A word that is neither stock nor ours (a reload caught mid-copy)
    makes the install refuse and write nothing until it reads stock again. The UI mode tick re-checks too."""
    word = lambda a: struct.unpack('<I', uc.mem_read(a, 4))[0]
    u32 = lambda name: word(sym[name][0])
    hooks = [w for w in patches['words'] if w['address'] != v7.LOOKUP_ENTRY]
    reloaded = [w for w in hooks if 0x28EB000 <= w['address'] < 0x3400000]
    kept = [w for w in hooks if w not in reloaded]   # APP_A (section 4), never reloaded: OSD install, OPEN GATE rect
    # LUT FILMS: index 14's 3D table type word, section 5 data past the reloaded APP_B (rehook covers it too)
    kept = [w for w in kept if w['address'] != 0x378D780]
    assert all(APP[0] <= w['address'] < APP[1] for w in kept) and len(kept) <= 2, \
        'every hook but the OSD and OPEN GATE rect ones is in section 5'
    assert struct.unpack('<Q', uc.mem_read(sym['fm_core_rehook'][0], 8))[0], 'core wrote the rehook slot'
    target, row = sym['fm_osd_install'][0], 0x61100000
    uc.mem_write(fw(0x1478DC8), struct.pack('<II', 0x52800540, RET))     # osd_install_plane stub
    uc.mem_write(row, struct.pack('<HH', 0, 0))                      # no plane to draw
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 0))              # MENU closed: the old path never ran here

    def frame():
        assert call(target, 0, row, 0, 0, 0, 7) == 42

    def reload():
        for w in reloaded:
            uc.mem_write(w['address'], struct.pack('<I', w['old']))

    def ours():
        return all(word(w['address']) == w['new'] for w in hooks)

    assert ours()
    frame()
    assert ours() and u32('fm_rehooks') == 0, 'nothing to do while every word is ours'
    done = u32('fm_rehooks')
    reload()
    frame()
    assert all(word(w['address']) == w['old'] for w in reloaded), 'one stock sighting waits for the next check'
    frame()
    assert ours() and u32('fm_rehooks') == done + 1, 'second frame: every word installed again'
    # Caught mid-copy: one word is neither stock nor ours -> nothing is written, the next good read installs.
    reload()
    odd = reloaded[len(reloaded) // 2]
    uc.mem_write(odd['address'], struct.pack('<I', 0xD503201F))      # nop
    frame(), frame(), frame()
    assert all(word(w['address']) == (0xD503201F if w is odd else w['old']) for w in reloaded), 'refused: no writes'
    assert u32('fm_rehook_refused') >= 1
    uc.mem_write(odd['address'], struct.pack('<I', odd['old']))
    frame(), frame()
    assert ours() and u32('fm_rehooks') == done + 2
    # The UI mode tick (loader.S mode_entry, id -1) checks as well: playback and back, no OSD frame needed.
    reload()
    call(core_lookup, 0xFFFFFFFF, 0, count=50_000_000)
    call(core_lookup, 0xFFFFFFFF, 0, count=50_000_000)
    assert ours(), 'mode tick reinstalled'
    print(f'reload ok: {len(reloaded)} section 5 hook words put back to stock are installed again on the second OSD '
          f'frame with MENU closed, nothing is written while one word is unknown, and the mode tick re-checks too')


def jpeg_check(uc, call, sym, items):
    """JPEG MAX at the resize hook: with the limits tables built (guard set; FINE 31, NORMAL 80, SUPER
    FINE slot 5), ON sets every profile's FINE quality to 16 in both tables and nothing else; OFF
    restores exactly those; before the tables are built nothing is written."""
    names = [name for name, _, _ in items]
    row = names.index('JPEG ULTRAFINE')
    for name in ('LIGHT LEAKS', 'DATE STAMP', 'FILM BORDERS', 'HALATION'):
        call(APPLY, 0xE02 + names.index(name), 0)
    tables = (0x4D9D688, 0x4D9E8E8)
    stock = b''.join(struct.pack('<5I', q, 0, 2560, 0, 0) for _ in range(55) for q in (31, 80, 5))
    def shoot(value):
        call(APPLY, 0xE02 + row, value)
        call(sym['fm_still_probe_resize'][0], 1, 0x61400000 + 0x400, 2, 3, count=800_000_000)
        return [bytes(uc.mem_read(t, len(stock))) for t in tables]
    for t in tables:
        uc.mem_write(t, stock)
    uc.mem_write(0x4D9C7F1, bytes([0]))
    assert shoot(1) == [stock, stock], 'written before the tables were built'
    uc.mem_write(0x4D9C7F1, bytes([1]))
    on = shoot(1)
    expect = bytearray(stock)
    for p in range(55):
        struct.pack_into('<I', expect, p * 60, 16)
    assert on == [bytes(expect)] * 2, 'ON'
    assert shoot(0) == [stock, stock], 'OFF restores'
    print('jpeg ok: ON sets FINE to 16 in all 55 profiles of both tables (NORMAL/SUPER FINE untouched), OFF restores, nothing before the tables exist')


def halation_check(uc, call, sym, items):
    """HALATION at the resize hook (other effects OFF): a preset with a clipped highlight runs
    (status 0, lit cells > 0) and adds luma around the highlight but not in a far dark corner; OFF
    leaves the plane alone. EMU_DUMP_DIR renders OFF and each preset."""
    names = [name for name, _, _ in items]
    row = names.index('HALATION')
    for name in ('LIGHT LEAKS', 'DATE STAMP', 'FILM BORDERS', 'HALATION'):
        call(APPLY, 0xE02 + names.index(name), 0)
    uc.mem_write(fw(0x2D1D914), struct.pack('<II', 0x52800CC0, RET))      # still_plane_resize: w0 = 0x66
    plane, pitch, width_b, height = 0x60000000, 2048, 1024, 640       # 512 x 640
    width = width_b // 2
    args = 0x61400000
    uc.mem_write(args + 0x400, struct.pack('<12I', 0, 0, plane, 0, 0, 0, pitch * height, 0, pitch, width_b, height, 0x3100402))
    # Dark field (Y=40), neutral chroma, with a clipped white block near the centre.
    base = bytearray()
    for y in range(height):
        for x in range(0, width, 2):
            bright = 220 < x < 300 and 300 < y < 380
            Y = 252 if bright else 40
            base += bytes([Y, Y, 128, 128])
        base += bytes(pitch - width_b)
    base = bytes(base)
    corner = (10 * pitch) + 0           # a dark pixel far from the block
    # Library, then the RED tiers (cine.c, whose map overwrites the library's tables), then the library
    # again: the MIST presets show the tables are built again after a RED shot.
    presets = ['SUBTLE', 'MEDIUM', 'STRONG', 'RED LIGHT', 'RED MEDIUM', 'RED STRONG', 'MIST', 'MIST STRONG']
    results = {}
    for value in range(len(presets) + 1):
        call(APPLY, 0xE02 + row, value)
        uc.mem_write(plane, base)
        assert call(sym['fm_still_probe_resize'][0], 1, args + 0x400, 2, 3, count=2_000_000_000) == 0x66
        raw = bytes(uc.mem_read(plane, pitch * height))
        status = struct.unpack('<I', uc.mem_read(sym['fm_halo_status'][0], 4))[0]
        if value and 'fm_smp_emulate' in sym:        # tile rows split into lanes, last to first: same pixels
            uc.mem_write(sym['fm_smp_emulate'][0], struct.pack('<I', 1))
            uc.mem_write(plane, base)
            assert call(sym['fm_still_probe_resize'][0], 1, args + 0x400, 2, 3, count=2_000_000_000) == 0x66
            uc.mem_write(sym['fm_smp_emulate'][0], bytes(4))
            assert bytes(uc.mem_read(plane, pitch * height)) == raw, (presets[value - 1], 'halation in lanes != one lane')
        if not value:
            assert raw == base and status == 1, 'OFF changed the plane'
        else:
            lit, cells = (struct.unpack('<I', uc.mem_read(sym[n][0], 4))[0] for n in ('fm_halo_lit', 'fm_halo_cells'))
            assert status == 0, (presets[value - 1], 'status', status)
            assert lit > 0, (presets[value - 1], 'no lit cells', cells)
            # Luma rose in a ring around the block (sample just outside it) ...
            ring = (340 * pitch) + 260 * 2          # below the block
            assert raw[ring] > base[ring], (presets[value - 1], 'no glow near highlight')
            # ... and is concentrated there: the ring gains more than a far corner (on this tiny test
            # plane a wide preset can still just reach the corner; on a 40 MP frame the radii are tiny).
            assert raw[ring] - base[ring] >= raw[corner] - base[corner], (presets[value - 1], 'glow not concentrated at the highlight')
            if presets[value - 1].startswith('RED'):    # a red disc: Cr up beside the block, nothing far away
                side = (340 * pitch) + 304 * 2 + 3
                assert raw[side] > base[side] and raw[corner + 3] == base[corner + 3], (presets[value - 1], 'no red disc')
            results[presets[value - 1]] = (lit, cells)
        if os.environ.get('EMU_DUMP_DIR'):
            from PIL import Image
            ycc = bytearray()
            for y in range(height):
                line = raw[y * pitch:y * pitch + width_b]
                for i in range(0, width_b, 4):
                    y0, y1, cb, cr = line[i:i + 4]
                    ycc += bytes([y0, cb, cr, y1, cb, cr])
            name = 'off' if not value else presets[value - 1].lower()
            Image.frombytes('YCbCr', (width, height), bytes(ycc)).convert('RGB').save(
                os.path.join(os.environ['EMU_DUMP_DIR'], 'halo-' + name + '.png'))
    call(APPLY, 0xE02 + row, 0)
    print('halation ok: presets add a local glow (lit, cells), tile rows in lanes identical, OFF untouched:', results)


def borders_check(uc, call, sym, items):
    """FILM BORDERS at the resize hook (other effects OFF): each style writes only its bands and side
    columns (the library's contract, layout read back from the mod), never the picture interior; OFF
    leaves the plane alone. EMU_DUMP_DIR renders every style."""
    names = [name for name, _, _ in items]
    row = names.index('FILM BORDERS')
    for name in ('LIGHT LEAKS', 'DATE STAMP', 'HALATION'):
        call(APPLY, 0xE02 + names.index(name), 0)
    uc.mem_write(fw(0x2D1D914), struct.pack('<II', 0x52800CC0, RET))      # still_plane_resize: w0 = 0x66
    plane, pitch, width_b, height = 0x60000000, 4096, 3000, 1000      # 1500 x 1000 (3:2)
    args = 0x61400000
    uc.mem_write(args + 0x400, struct.pack('<12I', 0, 0, plane, 0, 0, 0, pitch * height, 0, pitch, width_b, height, 0x3100402))
    picture = bytes([120, 140, 100, 160]) * (pitch // 4)
    layout = sym['layout'][0]
    styles = ['35MM NEGATIVE', '35MM SLIDE', 'INSTANT', 'THIN BLACK', '35-TO-120']
    results = {}
    for value in range(len(styles) + 1):
        call(APPLY, 0xE02 + row, value)
        uc.mem_write(plane, picture * height)
        assert call(sym['fm_still_probe_resize'][0], 1, args + 0x400, 2, 3, count=800_000_000) == 0x66
        raw = bytes(uc.mem_read(plane, pitch * height))
        status = struct.unpack('<I', uc.mem_read(sym['fm_borders_status'][0], 4))[0]
        if not value:
            assert raw == picture * height and status == 1, 'OFF changed the plane'
            continue
        assert status == 0, (styles[value - 1], status)
        top, bottom, left, right = struct.unpack('<IIII', uc.mem_read(layout + 12, 16))
        outside = 0
        for y in range(height):
            line = raw[y * pitch:(y + 1) * pitch]
            assert line[width_b:] == picture[width_b:], 'padding written'
            if top <= y < height - bottom and line[left * 2:width_b - right * 2] != picture[left * 2:width_b - right * 2]:
                outside += 1
        assert outside == 0, (styles[value - 1], 'interior written', outside)
        changed = sum(raw[y * pitch:y * pitch + width_b] != picture[:width_b] for y in range(height))
        assert changed, styles[value - 1]
        results[styles[value - 1]] = (top, bottom, left, right)
        if os.environ.get('EMU_DUMP_DIR'):
            from PIL import Image
            ycc = bytearray()
            for y in range(height):
                line = raw[y * pitch:y * pitch + width_b]
                for i in range(0, width_b, 4):
                    y0, y1, cb, cr = line[i:i + 4]
                    ycc += bytes([y0, cb, cr, y1, cb, cr])
            Image.frombytes('YCbCr', (width_b // 2, height), bytes(ycc)).convert('RGB').save(
                os.path.join(os.environ['EMU_DUMP_DIR'], 'border-' + styles[value - 1].lower().replace(' ', '-') + '.png'))
    call(APPLY, 0xE02 + row, 0)
    print('borders ok: every style draws only its bands/columns (top, bottom, left, right):', results)


def stamp_check(uc, call, sym, items):
    """DATE STAMP at the resize hook (LIGHT LEAKS off): the clock (fuji_native_rtc_read, emulated: 2026-11-29
    10:07) is drawn in the bottom-right corner only; OFF leaves the plane alone. EMU_DUMP_DIR renders it."""
    names = [name for name, _, _ in items]
    leaks, stamp = names.index('LIGHT LEAKS'), names.index('DATE STAMP')

    uc.mem_write(fw(0x2D1D914), struct.pack('<II', 0x52800CC0, RET))      # still_plane_resize: w0 = 0x66
    plane, pitch, width_b, height = 0x60000000, 4096, 4000, 600
    args = 0x61400000
    uc.mem_write(args + 0x300, struct.pack('<12I', 0, 0, plane, 0, 0, 0, pitch * height, 0, pitch, width_b, height, 0x3100402))
    gray = bytes([90, 90, 128, 128]) * (pitch // 4)

    def shoot(value):                          # DATE STAMP row: format * 3 + style + 1 (1 = ORANGE DATE)
        for item, v in ((leaks, 0), (stamp, value)):
            call(APPLY, 0xE02 + item, v)
        if 'FILM BORDERS' in names:
            call(APPLY, 0xE02 + names.index('FILM BORDERS'), 0)
        uc.mem_write(plane, gray * height)
        assert call(sym['fm_still_probe_resize'][0], 1, args + 0x300, 2, 3, count=400_000_000) == 0x66
        raw = bytes(uc.mem_read(plane, pitch * height))
        changed = [(y, x) for y in range(height) for x in range(0, width_b, 4)
                   if raw[y * pitch + x:y * pitch + x + 4] != gray[x:x + 4]]
        return raw, changed
    _, none = shoot(0)
    assert not none, 'OFF changed the plane'
    raw, changed = shoot(1)
    ys, xs = [y for y, _ in changed], [x // 2 for _, x in changed]
    assert changed and min(ys) > height * 3 // 4 and min(xs) > (width_b // 2) // 2, (min(ys), min(xs))
    status = struct.unpack('<I', uc.mem_read(sym['fm_stamp_status'][0], 4))[0]
    assert status == 0, status
    if os.environ.get('EMU_DUMP_DIR'):
        from PIL import Image
        ycc = bytearray()
        for y in range(height):
            row = raw[y * pitch:y * pitch + width_b]
            for i in range(0, width_b, 4):
                y0, y1, cb, cr = row[i:i + 4]
                ycc += bytes([y0, cb, cr, y1, cb, cr])
        Image.frombytes('YCbCr', (width_b // 2, height), bytes(ycc)).convert('RGB').crop(
            (width_b // 2 - 700, height - 150, width_b // 2, height)).save(
            os.path.join(os.environ['EMU_DUMP_DIR'], 'date-stamp-orange.png'))
    call(APPLY, 0xE02 + stamp, 0)
    print(f'stamp ok: drawn bottom right ({len(changed)} words, rows {min(ys)}..{max(ys)}); OFF leaves the plane alone')


def hang_check(uc, call, sym):
    r"""Hang dump (hangdump.c): the dump of a fake ThreadX task list decodes back exactly (tools/trace/fmhang.py),
    and BACK x5 writes FUJIMOD\HANG.BIN only when no still is being saved, at most every 15 s (the automatic dump once a minute)."""
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools', 'trace'))
    import fmhang
    from unicorn import UC_HOOK_CODE
    for page, size in ((0x5F000, 0x1000), (0x63000, 0x1000), (0x2528000, 0x1000), (0x25E3000, 0x2000),
                       (0x25F4000, 0x1000), (0x25F5000, 0x1000), (0x25BB000, 0x1000), (0x3780000, 0x1000),
                       (0x2602000, 0x1000), (0x3AE1000, 0x1000), (0x3B3E000, 0x1000), (0x25E8000, 0x1000), (0xF000000, 0x40000)):
        try:
            uc.mem_map(page, size)
        except UcError:
            pass
    saved = {a: bytes(uc.mem_read(a, n)) for a, n in ((0x5F338, 8), (0x5F348, 4), (0x630B0, 0x200), (0x2528000, 0xD0))}
    base, names = 0xF000000, ['ui       ', 'reccont  ', 'rmbMedia ']
    threads = [base + i * 0x200 for i in range(3)]
    for i, t in enumerate(threads):
        name, stack = base + 0x1000 + i * 0x20, base + 0x2000 + i * 0x1000
        sp, end = stack + 0x800, stack + 0xFFF
        tcb = bytearray(0x158)
        struct.pack_into('<Q', tcb, 8, sp); struct.pack_into('<Q', tcb, 24, end)
        struct.pack_into('<Q', tcb, 64, name); struct.pack_into('<II', tcb, 72, 6, 3)
        struct.pack_into('<Q', tcb, 240, threads[(i + 1) % 3])
        uc.mem_write(t, bytes(tcb)); uc.mem_write(name, names[i].encode() + b'\0')
        uc.mem_write(sp, struct.pack('<QQ', fw(0x2C78FD4), fw(0x14C71DC)) + bytes([i]) * 0x7F0)
    uc.mem_write(0x5F338, struct.pack('<Q', threads[0])); uc.mem_write(0x5F348, struct.pack('<I', 3))
    uc.mem_write(0x630B0, struct.pack('<Q', base + 0xA000) + bytes(0x1F8))
    uc.mem_write(base + 0xA000, bytes(0x28) + struct.pack('<Q', threads[0] + 0x1D8) + bytes(8))
    media = bytearray(0xD0)
    struct.pack_into('<III', media, 0x48, 4, 0x41, 1); struct.pack_into('<I', media, 0x60, 0x070B37C0)
    struct.pack_into('<III', media, 0x68 + 0x48, 1, 0x42, 2)
    uc.mem_write(0x2528000, bytes(media))
    uc.mem_write(0x25F4F18, struct.pack('<I', 3)); uc.mem_write(0x25F4F24, struct.pack('<I', 4))
    uc.mem_write(0x25F4F1C, struct.pack('<I', 4)); uc.mem_write(0x25F4F2C, struct.pack('<I', 6))
    uc.mem_write(0x378046C, struct.pack('<I', 1)); uc.mem_write(0x25E3760, struct.pack('<I', 0x804D))
    uc.mem_write(0x3AE1988, struct.pack('<H', 3)); uc.mem_write(0x3B3E808, struct.pack('<H', 75))
    uc.mem_write(0x25E8FB4, b'\x01'); uc.mem_write(0x2602AE8, struct.pack('<I', 0xFFFFFFCE))

    out, cap = base + 0x10000, 0x30000
    size = call(sym['fm_hang_build'][0], out, cap, 2) & 0xFFFFFFFF
    assert 0 < size <= cap, size
    dump = fmhang.Dump(bytes(uc.mem_read(out, size)))
    assert not dump.truncated and dump.header[0] == b'FMHANG\x00\x01' and dump.header[2] == 2, dump.header
    got = dump.threads()
    assert [t['name'] for t in got] == [n.strip() for n in names], got
    for i, t in enumerate(got):
        stack = next(d for a, d, tag in dump.regions if tag == 5 and a == t['sp'])
        assert len(stack) == 0x600 and stack[16:] == bytes([i]) * 0x5F0, (i, len(stack))
    assert dump.read(base + 0xA000 + 0x28, 8) == struct.pack('<Q', threads[0] + 0x1D8), 'box 1 not saved'
    assert dump.u32(0x25F4F24) == 4 and dump.u32(0x2528000 + 0x60) == 0x070B37C0
    trace = next(d for a, d, tag in dump.regions if tag == 1)
    assert trace[:7] == b'FMTRACE', trace[:8]
    lines = []
    fmhang.report(dump, fmhang.Symbols(fmhang.SYMBOLS, None), 'all', out=lines.append, trace=False)
    text = '\n'.join(lines)
    assert 'card slot 1: drive A state 4 (60.5 GB)' in text and 'pending request 4' in text, text[:600]
    assert 'previous 4' in text and 'target 6' in text and 'commit flag 0x378046c = 1' in text, text[:600]
    assert 'last ui message 0x804d' in text, text[:600]
    assert 'ui machine 0: state 3, last event 75; defer-mode byte 1; last 0xa005 post status 0xffffffce' in text, text[:900]
    assert '== ui (sp' in text and hex(fw(0x2C78FD4)) in text, text

    # Trigger: BACK x5. Opens are stubbed to fail, so the dump stops at the open (result 2). The path is
    # read at our fm_fs_open wrapper's entry (at the stock stub, x0 already holds its result).
    paths = []

    def on_open(uc_, address, size_, data):
        x0, text = uc_.reg_read(UC_ARM64_REG_X0), b''
        while len(text) < 64:
            c = bytes(uc_.mem_read(x0 + len(text), 1))
            if c == b'\0':
                break
            text += c
        paths.append(text.decode('latin1'))
    hook = uc.hook_add(UC_HOOK_CODE, on_open, begin=sym['fm_fs_open'][0], end=sym['fm_fs_open'][0])
    uc.mem_write(0x25F4F24, struct.pack('<I', 0))

    def key(code):
        uc.mem_write(0x25E3760, struct.pack('<I', code)); uc.mem_write(0x25E3768, struct.pack('<H', 0))
        call(sym['fm_input_hook'][0])
    dumps = lambda: struct.unpack('<I', uc.mem_read(sym['fm_hang_dumps'][0], 4))[0]
    trace_base = sym['fm_trace_log'][0]
    def fresh():                                         # forget earlier checks' BACK presses and dumps
        for nm in ('fm_hang_key.last_dump', 'fm_hang_key.presses', 'fm_hang_key.pending_since'):
            uc.mem_write(sym[nm][0], bytes(sym[nm][1]))
    fresh()
    d0 = dumps()
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 0)); uc.mem_write(sym['fm_xcape_on'][0], bytes(4))
    call(sym['fm_trace_still_enter'][0], ord('B'), 0)    # a still in progress, entered just now
    for _ in range(5):
        key(0x9)
    assert dumps() == d0 and not any('HANG' in p for p in paths), 'hang dump during a still'
    call(sym['fm_trace_still_leave'][0], ord('B'))
    emu_ports.card_quiet(uc, sym)
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 1))     # stock MENU open: BACK is navigation
    for _ in range(5):
        key(0x9)
    assert dumps() == d0, 'hang dump from BACK presses in the stock MENU'
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 0))
    fresh()
    for _ in range(5):
        key(0x9)
    assert dumps() == d0 + 1 and paths and paths[-1] == 'A:\\FUJIMOD\\HANGB.BIN', (dumps(), paths)
    result = struct.unpack('<I', uc.mem_read(sym['fm_hang_last_result'][0], 4))[0]
    assert result == 2, result                            # the stubbed open fails: nothing written, no crash
    for _ in range(5):
        key(0x9)
    assert dumps() == d0 + 1, 'second BACK x5 dump within 15 s'
    # Automatic: a key press with a stock request pending over 15 s writes HANG.BIN, once per power-on.
    def stuck():                                         # pending since tick 1, no dump yet
        fresh()
        uc.mem_write(sym['fm_hang_key.pending_since'][0], struct.pack('<Q', 1))
    uc.mem_write(0x25F4F24, struct.pack('<I', 4))
    stuck()
    key(0x300E)
    assert dumps() == d0 + 2 and paths[-1] == 'A:\\FUJIMOD\\HANG.BIN', (dumps(), paths)
    stuck()
    key(0x300E)
    assert dumps() == d0 + 2, 'a second automatic dump in one power-on would overwrite the first'
    uc.mem_write(0x25F4F24, struct.pack('<I', 0))
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 1))
    uc.hook_del(hook)
    h, rows = emu_ports.fmtrace.parse(bytes(uc.mem_read(trace_base, sym['fm_trace_log'][1])))
    events = [r['event'] for r in rows]
    assert 'HANG_DUMP' in events and 'HANG_DUMP_DONE' in events, events[-12:]
    last = len(events) - 1 - events[::-1].index('HANG_DUMP')
    assert not any(e.startswith('FS_') for e in events[last:events.index('HANG_DUMP_DONE', last)]), \
        f'the dump traced its own file calls: {events[last:last + 8]}'
    for a, b in saved.items():
        uc.mem_write(a, b)
    print(f'hang dump ok: 3 fake tasks, box, card slots and the trace saved in {size} bytes and decoded '
          '(fmhang.py); BACK x5 writes HANGB.BIN, not during a still, at most every 15 s; a stuck request writes '
          'HANG.BIN once per power-on; the dump traces none of its own file calls')


def nr_check(uc, call, sym, items):
    """HIGH ISO NR BELOW -4: the normal-row group-1 gain keys 0x9621..0x9629 (stock -4..+4) all return
    8/4/0 for -5/-6/-7, so the reduction applies at any stock HIGH ISO NR setting; keys outside that
    range (0x962A other row, 0xC4B8 group 2) and OFF return cfg_read's value (stubbed: 16)."""
    item = [name for name, _, _ in items].index('HIGH ISO NR BELOW -4')
    uc.mem_write(fw(0x149519C), struct.pack('<II', 0x52800200, RET))     # cfg_read stub: w0 = 16
    hook = sym['fm_nr_cfg_read'][0]
    got = {}
    for level in range(4):
        call(APPLY, 0xE02 + item, level)
        # 0x9621 (stock -4), 0x9625 (stock 0), 0x9629 (stock +4) -> our gain; 0x962A, 0xC4B8 -> stock.
        got[level] = (call(hook, 0x9621), call(hook, 0x9625), call(hook, 0x9629), call(hook, 0x962A), call(hook, 0xC4B8))
    assert got == {0: (16, 16, 16, 16, 16), 1: (8, 8, 8, 16, 16), 2: (4, 4, 4, 16, 16), 3: (0, 0, 0, 16, 16)}, got
    call(APPLY, 0xE02 + item, 0)
    print('nr ok: -5/-6/-7 -> 8/4/0 across the whole stock NR range (0x9621..0x9629); other keys + OFF stock')


ASPECTS = {1: (17, 6), 2: (65, 24), 3: (239, 100), 4: (47, 20), 5: (37, 20), 6: (7, 6), 7: (220, 100)}   # items.c order; 7 CUSTOM (default 2.2:1)
XPAN = 2                                                     # ASPECT RATIO value of 65:24


def aspect_rect(value, w, h):
    """Reference for xpan.c fm_aspect_rect: (left, top, width, height) kept of a w x h frame."""
    if not value:
        return 0, 0, w, h
    rw, rh = ASPECTS[value]
    plane = h >= 1000
    nearest = lambda num, den, step: (num * 2 + den * step) // (den * step * 2) * step
    left, top, cw, ch = 0, 0, w, h
    if rw * h > rh * w:
        keep = nearest(w * rh, rw, 8 if plane else 2)
        if 0 < keep < h:
            ch, top = keep, ((h - keep) // 2) & ~1
    elif rw * h < rh * w:
        step = 64 if plane else 2
        excess = w * rh - h * rw
        left = -(-excess // (2 * rh * step)) * step
        cw = w - 2 * left
        keep = nearest(cw * rh, rw, 8) if plane else h
        if 0 < keep < h:
            ch, top = keep, ((h - keep) // 2) & ~1
    return left, top, cw, ch


def desqueeze_check(uc, call, sym):
    """DESQUEEZE's in-place row resampler (fm_desqueeze_resample): compress 4 rows to 2, each output row
    the coverage-average of two source rows. Tested directly on a small buffer (a real stock 3:2 plane is
    ~20 MB -- too big to resample under emulation)."""
    buf, stride, width = 0x62000000, 16, 4
    try:
        uc.mem_map(buf, 0x1000)
    except UcError:
        pass
    for r in range(4):
        uc.mem_write(buf + r * stride, bytes([(r + 1) * 10]) * (width * 2))   # rows 10,20,30,40
    call(sym['fm_desqueeze_resample'][0], buf, stride, 0, 0, width, 4, 2)
    row0, row1 = uc.mem_read(buf, width * 2), uc.mem_read(buf + stride, width * 2)
    assert set(row0) == {15} and set(row1) == {35}, (bytes(row0), bytes(row1))   # avg(10,20)=15, avg(30,40)=35
    print('desqueeze ok: 4 rows -> 2, coverage-averaged (10,20->15; 30,40->35)')


def xcape_check(uc, call, sym):
    """XMOD menu (xcape.c): build a mock OSD plane, open the menu, draw every tab, the value list and the tab-bar
    focus, render PNGs, and drive the input hook: front-dial push opens/closes, MENU passes through to stock,
    DOWN moves the row, RIGHT changes the value in the item store, OK opens the list and OK keeps a choice."""
    width, height, stride = 960, 640, 0xF00
    primary, lengths, sdesc = 0x60000000, 0x61000000, 0x61200000
    for base, sz in ((primary, 0x1000000), (lengths, 0x200000), (sdesc & ~0xFFF, 0x1000)):
        try:
            uc.mem_map(base, sz)
        except UcError:
            pass
    uc.mem_write(sdesc, struct.pack('<QQIII', primary, lengths, width, height, stride))
    blank = bytes.fromhex('00000000ff' * 3 + '00000000bf')

    def w32(nm, v):
        uc.mem_write(sym[nm][0], struct.pack('<I', v & 0xffffffff))

    def r32(nm):
        return struct.unpack('<I', uc.mem_read(sym[nm][0], 4))[0]

    def draw():
        for y in range(height):
            uc.mem_write(primary + y * stride, blank)
        uc.mem_write(lengths, struct.pack(f'<{height}H', *([20] * height)))
        call(sym['fm_osd_draw'][0], sdesc, count=120_000_000)

    def save_png(name, scene=None):         # the drawn plane over a mid-gray (live-view sim), or over `scene`
        try:
            from PIL import Image
            import os as _os
            bg = (62, 64, 68)
            img = Image.new('RGB', (width, height), bg)
            if scene:
                img = Image.open(scene).convert('RGB').resize((width, height))
            px = img.load()
            for yy in range(height):
                L = struct.unpack('<H', uc.mem_read(lengths + 2 * yy, 2))[0]
                data = uc.mem_read(primary + yy * stride, min(L, stride))
                x = 0
                for r in range(0, len(data) - 4, 5):
                    v = struct.unpack_from('<I', data, r)[0]
                    a, b, g, rr = v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, (v >> 24) & 0xFF
                    for _ in range(data[r + 4] + 1):
                        if x < width:
                            u = px[x, yy] if scene else bg
                            px[x, yy] = ((rr * a + u[0] * (255 - a)) // 255,
                                         (g * a + u[1] * (255 - a)) // 255,
                                         (b * a + u[2] * (255 - a)) // 255)
                            x += 1
            _os.makedirs('research/xt5-431/design', exist_ok=True)
            img.save('research/xt5-431/design/' + name)
            print(name, 'saved')
        except Exception as _e:
            print('png skip:', _e)

    import os as _os
    atlas_path = _os.environ.get('EMU_CFONT')     # camera-font preview: a FONTATL.BIN-layout atlas (capitals)
    if atlas_path and 'fm_cf_ready' in sym:
        a = open(atlas_path, 'rb').read()
        assert a[:4] == b'CFAT', 'not an atlas'
        h, captop, cap = struct.unpack_from('<3I', a, 4)
        w32('fm_cf_h', h); w32('fm_cf_captop', captop); w32('fm_cf_caph', cap)
        w8 = a[16:80]
        off8 = struct.unpack_from('<64I', a, 80)
        packed, offs, used = bytearray(32768), [], 0
        for i in range(64):
            offs.append(used)
            for k in range(w8[i] * h):
                q = (a[336 + off8[i] + k] * 15 + 127) // 255
                packed[(used + k) >> 1] |= q << (((used + k) & 1) * 4)
            used += w8[i] * h
            used += used & 1
        uc.mem_write(sym['fm_cf_w'][0], w8)
        uc.mem_write(sym['fm_cf_off'][0], struct.pack('<64I', *offs))
        uc.mem_write(sym['fm_cf_px'][0], bytes(packed))
        w32('fm_cf_ready', 1)
        print('camera-font atlas loaded for preview:', atlas_path)

    w32('fm_xc_live', 0)
    w32('fm_xcape_on', 1)
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 1))     # stock MENU open: the menu paints over it

    def tab(t, row=0, focus=1, edit=0, sel=0):
        for nm, v in (('fm_xc_tab', t), ('fm_xc_row', row), ('fm_xc_focus', focus), ('fm_xc_edit', edit),
                      ('fm_xc_sel', sel)):
            w32(nm, v)
        draw()

    tab(0, 1)
    graphite = bone = 0
    for y in range(0, height, 7):
        L = struct.unpack('<H', uc.mem_read(lengths + 2 * y, 2))[0]
        data = uc.mem_read(primary + y * stride, min(L, stride))
        for r in range(0, len(data) - 4, 5):
            a, R = data[r], data[r + 3]
            if a == 0xFF and R < 0x40:
                graphite += 1
            elif a == 0xFF and R > 0x80:
                bone += 1
    assert graphite > 50, ('graphite base thin', graphite)
    assert bone > 20, ('no bone text/bars drawn', bone)
    save_png('emu-mods-film.png')
    for t, row, nm in ((1, 0, 'emu-mods-tone.png'), (2, 0, 'emu-mods-compose.png'), (3, 0, 'emu-mods-image.png'),
                       (4, 0, 'emu-mods-recipe.png')):
        tab(t, row); save_png(nm)
    tab(1, 3, edit=1, sel=7); save_png('emu-mods-list.png')          # SPLIT TONING list, cursor on PARTY FLASH WEAK
    tab(0, 0, focus=0); save_png('emu-mods-tabs.png')                 # tab bar focus

    # input hook
    try:
        uc.mem_map(0x25E3760 & ~0xFFF, 0x2000)
    except UcError:
        pass

    def key(code):
        uc.mem_write(0x25E3760, struct.pack('<I', code)); uc.mem_write(0x25E3768, struct.pack('<H', 0))
        call(sym['fm_input_hook'][0])
        return struct.unpack('<I', uc.mem_read(0x25E3760, 4))[0]

    try:                                              # stock UI state page: ui_mode 0x25F4F18, pending 0x25F4F24
        uc.mem_map(0x25F4000, 0x1000)
    except UcError:
        pass
    uc.mem_write(0x25F4F18, struct.pack('<II', 3, 0) + struct.pack('<I', 0))   # REC, pending 0
    emu_ports.card_quiet(uc, sym)
    w32('fm_xcape_on', 0); w32('fm_osd_frames', 0) if 'fm_osd_frames' in sym else None
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 1))                     # the camera MENU open (REC underneath)
    ev = key(0x44)
    assert ev == 0x44 and r32('fm_xcape_on') == 0, ('XMOD must not open over the camera MENU (froze the camera)', ev)
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 0))                     # the plain shooting screen
    if 'fm_trace_log' in sym:
        trace = sym['fm_trace_log'][0]
        uc.mem_write(0x25F4F24, struct.pack('<I', 4))                       # a stock screen change pending
        ev = key(0x44)
        assert ev == 0x44 and r32('fm_xcape_on') == 0, ('XMOD must not open mid screen change', ev)
        uc.mem_write(0x25F4F24, struct.pack('<I', 0))
        uc.mem_write(trace + emu_ports.fmtrace.OFFSET['still_depth'], struct.pack('<I', 1))   # still in progress
        assert key(0x44) == 0 and r32('fm_xcape_on') == 1, 'XMOD must open during a still'
        uc.mem_write(0x25F4F18, struct.pack('<I', 4))                       # playback while open: XMOD closes
        assert key(0x3) == 3 and r32('fm_xcape_on') == 0, 'leaving live view must close XMOD and pass the key'
        uc.mem_write(0x25F4F18, struct.pack('<I', 3))
        emu_ports.card_quiet(uc, sym)
    uc.mem_write(0x25F4F18, struct.pack('<I', 4))                           # PLAY: the push is stock's
    ev = key(0x44)
    assert ev == 0x44 and r32('fm_xcape_on') == 0, ('XMOD must not open in playback, push passed to stock', ev)
    uc.mem_write(0x25F4F18, struct.pack('<I', 3))
    ev = key(0x44)
    assert r32('fm_xcape_on') == 1 and ev == 0, ('front-dial push must open the menu and be consumed', ev)
    if 'fm_osd_frames' in sym:
        w32('fm_osd_frames', 1)
    ev = key(0x44)
    assert r32('fm_xcape_on') == 0 and ev == 0, ('front-dial push again must close it', ev)
    ev = key(0x1)
    assert r32('fm_xcape_on') == 0 and ev == 1, ('MENU must pass through to the stock menu', ev)
    print('mods menu open ok: front-dial push opens + closes (consumed) with no stock MENU/BACK, also during a '
          'still; left to stock in playback, over the camera MENU and mid screen change; closes when live view is '
          'left; MENU passes through to stock')

    item_value = sym['fm_item_value'][0]
    w32('fm_xcape_on', 1)
    for nm, v in (('fm_xc_tab', 1), ('fm_xc_row', 2), ('fm_xc_focus', 1), ('fm_xc_edit', 0)):
        w32(nm, v)
    assert key(3) == 0 and r32('fm_xc_row') == 3, 'DOWN must move to the next row and be consumed'
    before = call(item_value, 14)                                     # TONE row 3 = HIGHLIGHT ROLLOFF (item 14; rows 0, 1 LUT, LUT FILM)
    key(5)                                                            # RIGHT: next value
    after = call(item_value, 14)
    assert after == (before + 1) % 3, ('RIGHT must step the value', before, after)
    key(1)                                                            # OK: open the list on the current value
    assert r32('fm_xc_edit') == 1 and r32('fm_xc_sel') == after, 'OK must open the list on the current value'
    key(3); key(1)                                                    # DOWN, OK: keep the next choice
    assert r32('fm_xc_edit') == 0 and call(item_value, 14) == (after + 1) % 3, 'OK in the list must keep the choice'
    set_apply = sym['fm_setup_category_apply'][0]
    call(set_apply, 0xe02 + 14, 0)                                    # back to OFF
    w32('fm_xc_row', 0); key(2)                                       # UP from the first row: tab bar
    assert r32('fm_xc_focus') == 0, 'UP from the first row must focus the tab bar'
    key(5)
    assert r32('fm_xc_tab') == 2, 'RIGHT on the tab bar must switch tabs'
    key(0x46)
    assert r32('fm_xc_tab') == 3, 'front dial must switch tabs'
    ev = key(0x9)
    assert r32('fm_xcape_on') == 0 and ev == 0, 'BACK must close XMOD and be consumed (no stock menu under it)'
    print('mods menu input ok: rows, value step, list keep, tab bar, front dial tabs, BACK closes')

    # CUSTOM aspect ratio: list -> Custom opens the digit editor; digits edit; OK stores; BACK cancels.
    scratch = 0x61F00000
    try:
        uc.mem_map(scratch, 0x1000)
    except UcError:
        pass
    def parse(s):
        uc.mem_write(scratch, s.encode() + b'\0'); uc.mem_write(scratch + 0x100, b'\0' * 4)
        ok = call(sym['fm_ratio_parse'][0], scratch, len(s), scratch + 0x100) & 0xFFFFFFFF
        return struct.unpack('<HH', uc.mem_read(scratch + 0x100, 4)) if ok else None
    def fmt(w, h):
        n = call(sym['fm_ratio_format'][0], scratch + 0x200, w, h) & 0xFFFFFFFF
        return bytes(uc.mem_read(scratch + 0x200, n)).decode()
    for s, want in (('2.39:1', (239, 100)), ('65:24', (6500, 2400)), (' 1.85 : 1\r\n', (185, 100)), ('4x5', (400, 500)),
                    ('16/9 note', (1600, 900)), ('2.399:1', (239, 100)), ('0:1', None), ('100:1', None), ('2.39', None),
                    ('', None), ('abc', None)):
        assert parse(s) == want, (s, parse(s), want)
    for (w, h), want in (((239, 100), '2.39:1'), ((6500, 2400), '65:24'), ((220, 100), '2.2:1'), ((50, 100), '0.5:1'),
                         ((9999, 1), '99.99:0.01')):
        assert fmt(w, h) == want, (w, h, fmt(w, h))
    custom = sym['fm_aspect_custom'][0]
    rd = lambda: struct.unpack('<HH', uc.mem_read(custom, 4))
    uc.mem_write(custom, struct.pack('<HH', 220, 100))
    w32('fm_xcape_on', 1)
    for nm, v in (('fm_xc_tab', 2), ('fm_xc_row', 1), ('fm_xc_focus', 1), ('fm_xc_edit', 0), ('fm_xc_ratio', 0)):
        w32(nm, v)                                                    # COMPOSE row 1 = ASPECT RATIO
    call(set_apply, 0xe02 + 8, 0)
    key(1)                                                            # OK: list
    assert r32('fm_xc_edit') == 1
    for _ in range(7): key(3)                                         # DOWN x7: Custom
    assert r32('fm_xc_sel') == 7
    key(1)                                                            # OK: keep Custom -> editor
    assert call(item_value, 8) == 7 and r32('fm_xc_edit') == 0 and r32('fm_xc_ratio') == 1 and r32('fm_xc_rpos') == 1
    draw(); save_png('emu-mods-ratio.png')
    # 02.20:01.00 -> type 02.39:01.00: RIGHT to the first decimal (pos 2), UP once -> 2.3; RIGHT, DOWN x1 -> 2.39
    key(5); key(2); key(5); key(3)
    assert r32('fm_xc_rpos') == 3
    key(1)                                                            # OK: save
    assert r32('fm_xc_ratio') == 0 and rd() == (239, 100) and call(item_value, 8) == 7, rd()
    key(1)                                                            # OK on a Custom row: straight to the digits
    assert r32('fm_xc_ratio') == 1 and r32('fm_xc_edit') == 0
    key(4); key(3)                                                    # LEFT to pos 0, DOWN: 0 -> 9 (92.39)
    key(0x9)                                                          # BACK: cancel, nothing stored
    assert r32('fm_xc_ratio') == 0 and rd() == (239, 100) and r32('fm_xcape_on') == 1
    key(1)                                                            # reopen on 02.39: zero the width
    assert r32('fm_xc_rpos') == 1
    key(3); key(3)                                                    # pos 1: 2 -> 0
    key(5); key(3); key(3); key(3)                                    # pos 2: 3 -> 0
    key(5); key(2)                                                    # pos 3: 9 -> 0 (up wraps)
    key(1)                                                            # OK on 00.00: refused, editor stays open
    assert r32('fm_xc_ratio') == 1 and rd() == (239, 100)
    draw(); save_png('emu-mods-ratio-zero.png')
    key(0x9)
    print('mods custom ratio ok: list -> Custom opens the editor, digits edit, OK stores 2.39:1, BACK cancels;',
          'parse/format round-trip (2.39:1, 65:24, 4x5, 16/9; 0, 100, junk refused)')
    # Q: "All effects off?" -- BACK cancels, OK sets every effect row to 0 (LOAD RECIPE, item 11, untouched).
    on = {0: 2, 4: 3, 6: 1, 8: 7, 9: 1, 13: 2, 15: 4, 17: 1}          # leaks, grain, ultrafine, aspect custom, ...
    for it, v in on.items(): call(set_apply, 0xe02 + it, v)
    vals = lambda: [call(item_value, i) for i in range(18)]
    before = vals()
    w32('fm_xc_tab', 1); w32('fm_xc_row', 0); w32('fm_xc_focus', 1); w32('fm_xc_edit', 1)   # Q from an open list
    ev = key(0x2c)
    assert ev == 0 and r32('fm_xc_alloff') == 1 and r32('fm_xc_edit') == 0, 'Q must open the confirm, consumed'
    draw(); save_png('emu-mods-alloff.png')
    key(0x46); key(0x5)                                               # front dial / RIGHT: ignored while asking
    assert r32('fm_xc_alloff') == 1 and r32('fm_xc_tab') == 1 and vals() == before
    key(0x9)                                                          # BACK: cancel, nothing changes, menu stays
    assert r32('fm_xc_alloff') == 0 and r32('fm_xcape_on') == 1 and vals() == before
    key(0x2c); key(0x1)                                               # Q, OK: all off
    after = vals()
    assert r32('fm_xc_alloff') == 0 and r32('fm_xcape_on') == 1, 'the menu stays open after All off'
    assert all(after[i] == 0 for i in range(18) if i != 11) and after[11] == before[11], after
    assert rd() == (239, 100), 'the custom ratio is kept'
    print('mods all-off ok: Q opens the confirm (from a list too), BACK cancels, OK sets 17 rows Off, ratio kept')
    # LUT slot names from the file headers (the converters' title): menu shows "1: NAME", "LUT n", "LUT n (empty)".
    head = sym['fm_lut'][0]
    def cstr(a):
        b = bytes(uc.mem_read(a, 40)); return b[:b.index(0)].decode()
    def give(slot, title, ok=True):
        h = (b'XLUT' if ok else b'XLUX') + struct.pack('<HHII', 1, 17, 4913, 0) + title.encode()[:31].ljust(32, b'\0')
        uc.mem_write(head, h); call(sym['fm_lut_name_set'][0], slot, head, 48)
    give(1, 'Kodak_Portra 400  warm'); give(2, 'teal-orange'); give(6, 'Presetpro - Kodachrome 64.jpg'); give(3, ''); give(4, 'x', ok=False)
    give(5, 'Fuji Classic Chrome Faded Look 2')
    uc.mem_write(head, bytes(48))
    nm = lambda s_: call(sym['fm_lut_name'][0], s_)
    assert cstr(nm(1)) == 'KODAK PORTRA 400 WARM' and cstr(nm(2)) == 'TEAL-ORANGE', (cstr(nm(1)), cstr(nm(2)))
    assert cstr(nm(6)) == 'KODACHROME 64', cstr(nm(6))      # pack brand and .jpg dropped (xlut.clean_title)
    assert cstr(nm(3)) == '' and nm(4) == 0 and cstr(nm(7)) == '', 'untitled -> "", bad header -> NULL, unread -> ""'
    call(set_apply, 0xe02 + 17, 2)
    w32('fm_xc_tab', 1); w32('fm_xc_row', 0); w32('fm_xc_focus', 1); w32('fm_xc_edit', 0)
    draw(); save_png('emu-mods-lut-name.png')
    key(1); assert r32('fm_xc_edit') == 1
    draw(); save_png('emu-mods-lut-list.png')
    key(0x9); call(set_apply, 0xe02 + 17, 0)
    print('mods lut names ok: header titles cleaned (KODAK PORTRA 400 WARM), untitled / bad / unread slots fall back')
    w32('fm_xcape_on', 0)
    # Live view (README image): the XMOD badge with ASPECT RATIO CUSTOM 2.39:1 and SURROUND VIEW semi-transparent.
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 0))               # stock MENU closed
    uc.mem_write(sym['fm_aspect_custom'][0], struct.pack('<HH', 239, 100))
    call(set_apply, 0xe02 + 8, 7); call(set_apply, 0xe02 + 9, 1)
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 1)); w32('fm_xcape_on', 1)
    tab(2, 1); save_png('emu-mods-compose-custom.png')               # COMPOSE: ASPECT RATIO = Custom 2.39:1
    w32('fm_xcape_on', 0); uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 0))
    draw(); save_png('emu-mods-liveview.png', _os.environ.get('EMU_SCENE'))
    call(set_apply, 0xe02 + 8, 0); call(set_apply, 0xe02 + 9, 0)
    uc.mem_write(sym['fm_aspect_custom'][0], struct.pack('<HH', 220, 100))
    if 'fm_card_busy_phase' in sym:                  # saving spinner: right of the badge text, only while busy
        def badge_cols():                              # x of every painted pixel in the badge rows
            cols = set()
            for yy in range(8, 80):
                L = struct.unpack('<H', uc.mem_read(lengths + 2 * yy, 2))[0]
                for x, v in enumerate(decode(bytes(uc.mem_read(primary + yy * stride, L)), L)):
                    if v & 0xFF:
                        cols.add(x)
            return cols
        emu_ports.card_quiet(uc, sym)
        draw(); quiet = badge_cols()
        trace = sym['fm_trace_log'][0]
        uc.mem_write(trace + emu_ports.fmtrace.OFFSET['still_depth'], struct.pack('<I', 1))
        draw(); busy = badge_cols(); save_png('emu-mods-liveview-saving.png')
        emu_ports.card_quiet(uc, sym)
        assert quiet and busy > quiet, 'the spinner must add pixels to the badge while a still is saved'
        right = max(quiet)
        extra = [x for x in busy if x > right + 4]
        assert extra and max(extra) < 300, ('the spinner sits just right of the badge', right, extra[:3], extra[-3:])
        print(f'saving spinner ok: plate {min(quiet)}..{right} quiet, ring to x {max(extra)} while a still is in '
              'progress, gone once quiet')
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 1))
    print(f'xcape ok: XMOD menu (graphite {graphite} + bone {bone}), 5 tabs + list + tab focus paint')


def focal_check(uc, call, sym):
    """Focal UI software renderer: run fm_focal_marker end to end (Focal layer tree -> display list ->
    portable quad batch -> CPU rasterize) under emulation and confirm the rasterizer actually fills the
    16x16 RGBA buffer. Proves the vendored lib/focal pipeline RUNS on the target ISA, not just links."""
    ok = call(sym['fm_focal_marker'][0]) & 0xFFFFFFFF
    assert ok == 1, ('fm_focal_marker returned', ok)
    rgba = bytes(uc.mem_read(sym['fm_focal_rgba'][0], 16 * 16 * 4))
    written = sum(1 for b in rgba if b)
    assert written, 'software renderer wrote no pixels'
    center = rgba[(8 * 16 + 8) * 4: (8 * 16 + 8) * 4 + 4]
    print(f'focal ok: software renderer ran, {written}/{len(rgba)} buffer bytes nonzero, center px {center.hex()}')


def xpan_check(uc, call, sym, items):
    """XPAN 65:24 at hook A. Stubs: still_jpeg_encode_start saves the descriptor pointer it is given, then
    calls fm_xpan_profile (standing in for its BL 0x2d14ce4) with the descriptor's size and a stack-passed
    ninth argument; jpeg_profile_select (first word stp x29, x30, [sp, #-0x50]!) saves width, height and
    the ninth argument. The main plane points at UNMAPPED memory: a crop that touched its pixels faults."""
    def mapped(base, size):
        try:
            uc.mem_map(base, size)
        except UcError:
            pass
    capture, shot, thumb, preview, descs = 0x61500000, 0x61600000, 0x61700000, 0x61800000, 0x61900000
    for base, size in ((capture, 0x1000), (shot, 0x10000), (thumb, 0x10000), (preview, 0x100000), (descs, 0x1000),
                       (0x569E000, 0x1000)):
        mapped(base, size)
    args = 0x61400000                                            # still_probe_check maps it (component, index)
    W = lambda h: bytes.fromhex(h)
    encode = fw(0x2D14A38)
    head = [W('fd7bbfa9'), W('092aacd2'), W('220100f9'), W('412440b9'), W('217c0153'), W('422840b9'), W('20008052'),
            W('23008052'), W('04008052'), W('05008052'), W('e60309aa'), W('e70309aa'), W('ff4300d1'), W('e90300f9')]
    site = encode + 4 * len(head)
    target = sym['fm_xpan_profile'][0]
    bl = struct.pack('<I', 0x94000000 | (((target - site) // 4) & 0x3FFFFFF))
    tail = [W('ff430091'), W('fd7bc1a8'), W('a00a8052'), W('c0035fd6')]
    def code(address, data):                                    # rewrite code; drop Unicorn's cached translation
        uc.mem_write(address, data)
        uc.ctl_remove_cache(address, address + len(data))
    code(encode, b''.join(head) + bl + b''.join(tail))
    lookup_stub = [W('fd7bbba9'), W('092aacd2'), W('210900b9'), W('220d00b9'), W('ea2b40f9'), W('2a0900f9'),
                   W('fd7bc5a8'), W('00008052'), W('c0035fd6')]
    code(0x569EB08, b''.join(lookup_stub))
    names = [name for name, _, _ in items]
    setting = 0xE02 + names.index('ASPECT RATIO')
    for other in ('DIGITAL CROP', 'MATTE', 'DESQUEEZE'):   # isolate ASPECT RATIO (all feed shot_geometry/the crop)
        if other in names:
            call(APPLY, 0xE02 + names.index(other), 0)
    u32 = lambda a: struct.unpack('<I', uc.mem_read(a, 4))[0]
    u64 = lambda a: struct.unpack('<Q', uc.mem_read(a, 8))[0]
    base = 0x40000000                                            # unmapped on purpose

    def descriptor(at, address, width, height, pitch, flags=0x3100402):
        words = [0, 0, address & 0xFFFFFFFF, address >> 32, 0, 0, pitch * height + 1024, 0, pitch, width * 2, height, flags]
        uc.mem_write(at, struct.pack('<12I', *words))
        return words

    def encode_component(component, index, plane):
        uc.mem_write(args, struct.pack('<II', component, index))
        uc.mem_write(capture, bytes(32))
        assert call(sym['fm_still_probe_encode'][0], shot, args, plane) == 0x55
        given = u64(capture)
        return given, struct.unpack('<12I', uc.mem_read(given, 48)), (u32(capture + 8), u32(capture + 12)), u64(capture + 16)

    counters = lambda: tuple(u32(sym[n][0]) for n in ('fm_xpan_crops', 'fm_xpan_lookups', 'fm_xpan_letterboxes', 'fm_xpan_refused'))
    pitch = 15744
    assert aspect_rect(XPAN, 7728, 5152) == (0, 1148, 7728, 2856)           # camera-verified
    crops_seen = {}
    custom = sym['fm_aspect_custom'][0]
    # CUSTOM: its default, then a taller-than-3:2 (4:5), the 3:2 frame itself (no crop), and an extreme 12:1.
    for value, (rw, rh) in list(ASPECTS.items()) + [(7, (80, 100)), (7, (1200, 100))]:
        if value == 7:
            ASPECTS[7] = (rw, rh)
            uc.mem_write(custom, struct.pack('<HH', rw, rh))
        call(APPLY, setting, value)
        for width, height in ((7728, 5152), (5472, 3648), (3888, 2592)):
            left, top, cw, ch = aspect_rect(value, width, height)
            assert ch % 8 == 0 and left % 64 == 0 and cw % 16 == 0 and abs(ch - cw * rh / rw) <= 4, (value, width, cw, ch)
            stock = descriptor(descs, base, width, height, pitch)
            before = counters()
            given, words, size, ninth = encode_component(0, 0, descs)
            assert given != descs, 'primary not cropped'
            expect = list(stock)
            offset = top * pitch + left * 2
            address = base + offset
            expect[2], expect[3], expect[6], expect[9], expect[10] = address & 0xFFFFFFFF, address >> 32, stock[6] - offset, cw * 2, ch
            assert list(words) == expect, (value, width, words, expect)
            assert size == (width, height) and ninth == capture, ('lookup not given the stock size', size, ninth)
            after = counters()
            assert after[0] == before[0] + 1 and after[1] == before[1] + 1 and after[3] == 0, (before, after)
            crops_seen[(value, width)] = (cw, ch)
    ASPECTS[7] = (220, 100)
    uc.mem_write(custom, struct.pack('<HH', 220, 100))
    print('xpan custom ok: CUSTOM ratio crops 2.2:1, 4:5 (sides) and 12:1 at L/M/S like the reference')
    call(APPLY, setting, XPAN)
    # Pass-through: native 16:9 (size gate), RAF/other image index, XPAN OFF; the lookup sees the plane.
    descriptor(descs, base, 7728, 4344, pitch)
    given, _, size, _ = encode_component(0, 0, descs)
    assert given == descs and size == (7728, 4344) and counters()[3] == 2
    descriptor(descs, base, 7728, 5152, pitch)
    given, _, size, _ = encode_component(0, 1, descs)
    assert given == descs and size == (7728, 5152)
    call(APPLY, setting, 0)
    crops = counters()[0]
    given, _, size, _ = encode_component(0, 0, descs)
    assert given == descs and size == (7728, 5152) and counters()[0] == crops and counters()[3] == 1
    # Letterbox: the shot's main plane (S+0x2ee8, S+0x39b8 = 0) is L 3:2; thumbnail and preview canvases.
    # The 3:2 picture fills the width, rows centered (27/40 of the width): black outside the crop in it.
    uc.mem_write(shot + 0x39B8, struct.pack('<I', 0))
    descriptor(shot + 0x2EE8, base, 7728, 5152, pitch)
    black = bytes([0, 0, 0x80, 0x80])
    assert aspect_rect(XPAN, 640, 432)[1:4:2] == (98, 236) and aspect_rect(XPAN, 160, 108)[1:4:2] == (24, 60)
    for value in ASPECTS:
        call(APPLY, setting, value)
        for component, plane, (cw, ch) in ((1, thumb, (160, 120)), (2, preview, (640, 480))):
            picture = cw * 27 // 40
            left, top, kw, kh = aspect_rect(value, cw, picture)
            row0 = (ch - picture) // 2
            uc.mem_write(plane, b'\x55' * (cw * 2 * ch))
            at = descs + 0x100 * component
            descriptor(at, plane, cw, ch, cw * 2, 0x100402)
            boxes = counters()[2]
            given, _, size, _ = encode_component(component, 0, at)
            assert given == at and counters()[2] == boxes + 1
            pixels = bytes(uc.mem_read(plane, cw * 2 * ch))
            for y in range(ch):
                line = pixels[y * cw * 2:(y + 1) * cw * 2]
                row_in = kh == picture or row0 + top <= y < row0 + top + kh
                want = b''.join(b'\x55' * 4 if row_in and left <= x < left + kw else black for x in range(0, cw, 2))
                assert line == want, (value, component, y)
    call(APPLY, setting, XPAN)
    # A 16:9 shot: its canvases are left alone.
    descriptor(shot + 0x2EE8, base, 7728, 4344, pitch)
    uc.mem_write(thumb, b'\x55' * (320 * 120))
    descriptor(descs + 0x100, thumb, 160, 120, 320, 0x100402)
    encode_component(1, 0, descs + 0x100)
    assert bytes(uc.mem_read(thumb, 320 * 120)) == b'\x55' * (320 * 120)
    # Lookup code not as expected: refuse, pass through.
    code(0x569EB08, struct.pack('<I', 0xD503201F) + b''.join(lookup_stub))   # nop first: still a working stub
    descriptor(descs, base, 7728, 5152, pitch)
    crops = counters()[0]
    uc.mem_write(capture, bytes(32))
    uc.mem_write(args, struct.pack('<II', 0, 0))
    assert call(sym['fm_still_probe_encode'][0], shot, args, descs) == 0x55
    assert u64(capture) == descs and counters()[0] == crops and counters()[3] == 4
    code(0x569EB08, b''.join(lookup_stub) + struct.pack('<I', 0))
    xpan_exif_check(uc, call, sym, setting, shot, descs, base, pitch, code, u32, descriptor)
    xpan_effects_check(uc, call, sym, items, setting, code)
    call(APPLY, setting, 0)
    code(encode, struct.pack('<II', 0x52800AA0, RET))           # back to the plain stub (w0 = 0x55)
    print('xpan ok: L/M/S primaries cropped by descriptor only (main plane unmapped), lookup given the stock '
          'size and the stack argument; 16:9, image index 1, OFF and a changed lookup pass through; '
          'thumbnail rows 30..89 and preview rows 122..357 kept, the rest black')


def exif_header(big, short, width, height, soi=True):
    """A JPEG header like the camera's step 0x30 output: [SOI] APP1 Exif, TIFF with IFD0 (3 entries, the
    Exif pointer last) and an Exif IFD (PixelX/Y among other tags)."""
    bo = '>' if big else '<'
    entry = lambda tag, typ, count, value: struct.pack(bo + 'HHI', tag, typ, count) + (
        struct.pack(bo + 'HH', value, 0) if typ == 3 else struct.pack(bo + 'I', value))
    ifd0 = 8
    exif_ifd = ifd0 + 2 + 3 * 12 + 4
    tiff = (b'MM\x00\x2a' if big else b'II\x2a\x00') + struct.pack(bo + 'I', ifd0)
    tiff += struct.pack(bo + 'H', 3) + entry(0x0112, 3, 1, 1) + entry(0x011a, 4, 1, 72) + entry(0x8769, 4, 1, exif_ifd)
    tiff += struct.pack(bo + 'I', 0)
    typ = 3 if short else 4
    tiff += struct.pack(bo + 'H', 4) + entry(0x9000, 7, 4, 0x30323332) + entry(0xa001, 3, 1, 1) + \
        entry(0xa002, typ, 1, width) + entry(0xa003, typ, 1, height) + struct.pack(bo + 'I', 0)
    tiff += bytes(64)
    app1 = b'\xff\xe1' + struct.pack('>H', len(tiff) + 8) + b'Exif\x00\x00' + tiff
    return (b'\xff\xd8' if soi else b'') + app1


def xpan_effects_check(uc, call, sym, items, setting, code):
    """Hook B on a real L plane (7728x5152, pitch 15744): under XPAN, FILM BORDERS (THIN BLACK) frame the
    65:24 band (rows 1148..4003) and DATE STAMP sits in the band's bottom eighth; rows outside the band
    stay untouched. OFF: both as stock on the full frame."""
    plane, pitch, width, height = 0x70000000, 15744, 7728, 5152
    top, band = 1148, 2856
    try:
        uc.mem_map(plane, 0x4E00000)
    except UcError:
        pass
    desc = 0x61A00800
    uc.mem_write(desc, struct.pack('<12I', 0, 0, plane, 0, 0, 0, pitch * height + 4096, 0, pitch, width * 2, height, 0x3100402))
    code(fw(0x2D1D914), struct.pack('<II', 0x52800CC0, RET))                 # still_plane_resize: w0 = 0x66
    names = [name for name, _, _ in items]
    fill = b'\x55' * pitch

    def run(xpan, borders, stamp):
        for name, value in (('LIGHT LEAKS', 0), ('HALATION', 0), ('GRAIN', 0), ('FILM BORDERS', borders),
                            ('DATE STAMP', stamp)):
            call(APPLY, 0xE02 + names.index(name), value)
        call(APPLY, setting, xpan)
        uc.mem_write(plane, fill * height)
        assert call(sym['fm_still_probe_resize'][0], 1, desc, 2, 3, count=800_000_000) == 0x66
        data = bytes(uc.mem_read(plane, pitch * height))
        return [y for y in range(height) if data[y * pitch:(y + 1) * pitch] != fill], data
    if 'fm_stall_ms' in sym:                  # STALL.TXT test: the wait only, borders on but not drawn
        uc.mem_write(sym['fm_stall_ms'][0], struct.pack('<I', 1))
        rows, _ = run(XPAN, 4, 2)
        uc.mem_write(sym['fm_stall_ms'][0], bytes(4))
        assert rows == [], ('STALL mode drew effects', rows[:3])
        h, trace_rows = emu_ports.fmtrace.parse(bytes(uc.mem_read(sym['fm_trace_log'][0], sym['fm_trace_log'][1])))
        fx = [(r['event'], r['a']) for r in trace_rows if r['event'] in ('FX', 'FX_DONE')][-4:]
        assert fx == [('FX', 15), ('FX_DONE', 15), ('FX', 11), ('FX_DONE', 11)], fx
        print('stall test ok: STALL.TXT waits in hook B, draws nothing, then the stock resize (traced FX 15)')
    rows, data = run(XPAN, 4, 0)                                         # THIN BLACK, 65:24
    assert rows and rows[0] == top and rows[-1] == top + band - 1, (rows[:3], rows[-3:])
    assert len(rows) == band                                              # every band row has its side bars
    mid = data[(top + band // 2) * pitch:(top + band // 2 + 1) * pitch]
    assert mid[width * 2:] == fill[width * 2:] and mid[width:width + 4] == b'\x55' * 4   # padding, centre untouched
    rows, _ = run(0, 4, 0)                                               # XPAN OFF: the whole frame
    assert rows[0] == 0 and rows[-1] == height - 1, (rows[:3], rows[-3:])
    rows, _ = run(XPAN, 0, 2)                                            # WHITE DATE under 65:24
    assert rows and rows[0] >= top + band - band // 8 and rows[-1] < top + band, (rows[0], rows[-1])
    rows, _ = run(0, 0, 2)
    assert rows and rows[0] >= height - height // 8 and rows[-1] < height, (rows[0], rows[-1])
    # 7:6: the border frames the column band [896, 6832) x [32, 5120); outside it nothing changes.
    left, top7, cw, ch = aspect_rect(6, width, height)
    rows, data = run(6, 4, 0)
    assert rows[0] == top7 and rows[-1] == top7 + ch - 1 and len(rows) == ch, (rows[0], rows[-1], len(rows))
    mid = data[(top7 + ch // 2) * pitch:(top7 + ch // 2 + 1) * pitch]
    assert mid[:left * 2] == fill[:left * 2] and mid[(left + cw) * 2:] == fill[(left + cw) * 2:]
    assert mid[left * 2:left * 2 + 4] != b'\x55' * 4 and mid[(left + cw) * 2 - 4:(left + cw) * 2] != b'\x55' * 4
    rows, data = run(6, 0, 2)                                            # the stamp inside the column band
    changed = [y for y in rows if data[y * pitch:y * pitch + left * 2] != fill[:left * 2]
               or data[y * pitch + (left + cw) * 2:(y + 1) * pitch] != fill[(left + cw) * 2:]]
    assert rows and not changed and rows[-1] < top7 + ch, (rows[-1], changed[:3])
    call(APPLY, 0xE02 + names.index('DATE STAMP'), 0)
    call(APPLY, setting, XPAN)
    print(f'xpan borders/stamp ok: THIN BLACK frames rows {top}..{top + band - 1} only; the stamp sits in the '
          'band\'s bottom eighth; 7:6 frames its column band; OFF keeps the full frame')


def xpan_exif_check(uc, call, sym, setting, shot, descs, base, pitch, code, u32, descriptor):
    """Exif PixelYDimension after step 0x30's header build (still_exif_build stubbed: returns 0x77)."""
    header, info, hdesc = 0x62000000, 0x61A00000, 0x61A00100
    for b, size in ((header, 0x20000), (info, 0x1000), (0x2D1B000, 0x1000)):   # + still_exif_build's page
        try:
            uc.mem_map(b, size)
        except UcError:
            pass
    code(fw(0x2D1BC80), struct.pack('<II', 0x52800EE0, RET))           # mov w0, #0x77; ret
    head = sym['fm_xpan_head'][0]
    words = [0, 0, header, 0, 0, 0, 0x20000, 0, 0, 0, 0, 0]
    uc.mem_write(hdesc, struct.pack('<12I', *words))
    patched = lambda: u32(sym['fm_xpan_exif_patched'][0])
    result = lambda: u32(sym['fm_xpan_exif'][0])
    uc.mem_write(shot + 0x39B8, struct.pack('<I', 0))

    def run(blob, image=0, main=(7728, 5152)):
        uc.mem_write(header, bytes(0x20000))
        uc.mem_write(header, blob)
        uc.mem_write(info, struct.pack('<II', 0, image))
        descriptor(shot + 0x2EE8, base, main[0], main[1], pitch)
        assert call(head, shot, info, hdesc, 0) == 0x77
        return bytes(uc.mem_read(header, len(blob)))

    def tag(blob, big, t):
        o = blob.find(b'Exif\x00\x00') + 6
        bo = '>' if big else '<'
        rd = lambda fmt, at: struct.unpack_from(bo + fmt, blob, o + at)[0]
        def find(ifd, want):
            for i in range(rd('H', ifd)):
                e = ifd + 2 + 12 * i
                if rd('H', e) == want:
                    return rd('H', e + 8) if rd('H', e + 2) == 3 else rd('I', e + 8)
        return find(find(rd('I', 4), 0x8769), t)

    for big, short, soi in ((False, False, True), (True, True, True), (False, True, False)):
        for (w, h), band in (((7728, 5152), 2856), ((5472, 3648), 2024), ((3888, 2592), 1432)):
            blob = exif_header(big, short, w, h, soi)
            n = patched()
            out = run(blob, main=(w, h))
            assert result() == 1 and patched() == n + 1, (big, short, w, result())
            assert tag(out, big, 0xa003) == band and tag(out, big, 0xa002) == w, (big, short, w)
            assert sum(a != b for a, b in zip(out, blob)) <= 2 and len(out) == len(blob)
    blob = exif_header(False, False, 7728, 5152)
    n = patched()
    assert run(blob, image=1) == blob and patched() == n                       # image index 1 (RAF side)
    assert run(blob, main=(7728, 4344)) == blob and patched() == n             # native 16:9 plane
    assert run(exif_header(False, False, 7728, 4344)) == exif_header(False, False, 7728, 4344) and result() == 5
    assert run(b'\xff\xd8' + bytes(200)) == b'\xff\xd8' + bytes(200) and result() == 2
    unset = bytearray(blob); unset[4:6] = b'\x00\x00'                             # APP1 length not filled in yet
    out = run(bytes(unset))
    assert result() == 1 and patched() == n + 1 and sum(a != b for a, b in zip(out, unset)) <= 2
    n = patched()
    bad = bytearray(blob); bad[12:14] = b'XX'                                    # byte order mark broken
    assert run(bytes(bad)) == bytes(bad) and result() == 3
    call(APPLY, setting, 6)                                                     # 7:6: PixelX and PixelY
    for w, h in ((7728, 5152), (5472, 3648), (3888, 2592)):
        _, _, cw, ch = aspect_rect(6, w, h)
        blob = exif_header(False, False, w, h)
        out = run(blob, main=(w, h))
        assert result() == 1 and tag(out, False, 0xa002) == cw and tag(out, False, 0xa003) == ch, (w, result())
        assert sum(a != b for a, b in zip(out, blob)) <= 4
    n = patched()
    blob = exif_header(False, False, 7728, 5152)
    call(APPLY, setting, 0)
    assert run(blob) == blob and patched() == n                                 # ASPECT RATIO OFF
    call(APPLY, setting, XPAN)
    code(fw(0x2D1BC80), struct.pack('<II', 0xD503201F, RET))
    print('xpan exif ok: 65:24 PixelYDimension -> 2856/2024/1432 for L/M/S (LE LONG, BE SHORT, with/without SOI), '
          '7:6 PixelX and PixelY, only those bytes; image 1, 16:9, other sizes, no Exif, bad TIFF and OFF untouched')


def still_probe_check(uc, call, sym, items):
    """Still probe hooks: each records site, component/index and 12 descriptor words, then returns
    the stubbed stock function's result with the arguments untouched."""
    for page in (0x2D14000, 0x2D1D000):
        try:
            uc.mem_map(page, 0x1000)
        except UcError:
            pass                                                     # already mapped
    uc.mem_write(fw(0x2D14A38), struct.pack('<II', 0x52800AA0, RET))      # still_jpeg_encode_start: w0 = 0x55
    uc.mem_write(fw(0x2D1D914), struct.pack('<II', 0x52800CC0, RET))      # still_plane_resize: w0 = 0x66
    args = 0x61400000
    uc.mem_map(args, 0x1000)
    uc.mem_write(args, struct.pack('<II', 0, 0))                      # component 0, index 0 (primary)
    uc.mem_write(args + 0x100, struct.pack('<12I', *range(100, 112)))
    # Aspect-crop P0: after the stock call, site J copies the encoder's source descriptor 0x38ab288
    # (+0..+0x1c, +0x48) and the request 0x3d985c0 (+0 lo/hi, +0x10); fill both with known words.
    for page in (0x38AB000, 0x3D98000):
        try:
            uc.mem_map(page, 0x1000)
        except UcError:
            pass                                                     # already mapped
    source_saved, request_saved = bytes(uc.mem_read(0x38AB288, 0x50)), bytes(uc.mem_read(0x3D985C0, 0x14))
    uc.mem_write(0x38AB288, struct.pack('<20I', *range(200, 220)))
    uc.mem_write(0x3D985C0, struct.pack('<5I', *range(300, 305)))
    ring, count = sym['fm_still_ring'][0], sym['fm_still_count'][0]
    slots = 16
    assert call(sym['fm_still_probe_encode'][0], 1, args, args + 0x100) == 0x55
    assert call(sym['fm_still_probe_resize'][0], 1, args + 0x100, 2, 3) == 0x66
    n = struct.unpack('<I', uc.mem_read(count, 4))[0]
    first = struct.unpack('<16I', uc.mem_read(ring + 64 * ((n - 3) % slots), 64))
    jpeg = struct.unpack('<16I', uc.mem_read(ring + 64 * ((n - 2) % slots), 64))
    second = struct.unpack('<16I', uc.mem_read(ring + 64 * ((n - 1) % slots), 64))
    assert first[1:4] == (ord('A'), 0, 0) and first[4:] == tuple(range(100, 112)), first
    assert jpeg[1:4] == (ord('J'), 0, 0), jpeg
    assert jpeg[4:] == (*range(200, 208), 218, 300, 301, 304), jpeg
    assert second[1] == ord('B') and second[4:] == tuple(range(100, 112)), second
    uc.mem_write(0x38AB288, source_saved)
    uc.mem_write(0x3D985C0, request_saved)
    # LIGHT LEAKS at the resize hook on a real plane (2000 x 400 px, pitch 4096) at 0x60000000.
    plane, pitch, width_b, height = 0x60000000, 4096, 4000, 400
    descriptor = struct.pack('<12I', 0, 0, plane, 0, 0, 0, pitch * height, 0, pitch, width_b, height, 0x3100402)
    uc.mem_write(args + 0x200, descriptor)
    gradient = bytes((x * 7) & 0xFF for x in range(pitch))
    names = [name for name, _, _ in items]

    def only(**values):                        # set rows by name; every still effect not named is OFF
        for name in ('LIGHT LEAKS', 'DATE STAMP', 'FILM BORDERS', 'HALATION', 'GRAIN', 'VIGNETTE', 'HIGHLIGHT ROLLOFF', 'SPLIT TONING', 'MATTE', 'DIGITAL CROP'):
            if name in names:
                call(APPLY, 0xE02 + names.index(name), values.get(name, 0))

    def leaks_value(level, color):             # LIGHT LEAKS row: (level - 1) * 3 + color + 1
        return 0 if not level else (level - 1) * 3 + color + 1

    def run(leaks, color):
        only(**{'LIGHT LEAKS': leaks_value(leaks, color)})
        uc.mem_write(plane, gradient * height)
        assert call(sym['fm_still_probe_resize'][0], 1, args + 0x200, 2, 3, count=400_000_000) == 0x66, 'resize pass-through'
        rows = bytes(uc.mem_read(plane, pitch * height))
        changed = sum(rows[y * pitch:y * pitch + width_b] != gradient[:width_b] for y in range(height))
        tail = all(rows[y * pitch + width_b:(y + 1) * pitch] == gradient[width_b:] for y in range(height))
        return changed, tail
    off = run(0, 0)
    if off != (0, True):
        hs = struct.unpack('<I', uc.mem_read(sym['fm_halo_status'][0], 4))[0] if 'fm_halo_status' in sym else -1
        bs = struct.unpack('<I', uc.mem_read(sym['fm_borders_status'][0], 4))[0] if 'fm_borders_status' in sym else -1
        ss = struct.unpack('<I', uc.mem_read(sym['fm_stamp_status'][0], 4))[0] if 'fm_stamp_status' in sym else -1
        hv = call(sym['fm_item_value'][0], 5) if 'fm_item_value' in sym else -1
        raise AssertionError(f'OFF changed the plane {off}; halo_status={hs} borders_status={bs} stamp_status={ss} halo_value={hv}')
    changed, tail = 0, True
    for _ in range(6):                           # about one shot in six draws no leak
        changed, tail = run(2, 2)
        if changed:
            break
    assert 0 < changed <= height and tail, (changed, tail)
    exact = 0
    if 'fm_leaks_reference' in sym and 'fm_leaks_seed_override' in sym:
        # Lit-range reads: the hook reads and writes only the pairs a glow reaches on each row. The
        # same plan over whole rows of a copy (the library's own full-row path) must give every byte.
        copy = 0x61000000
        try:
            uc.mem_map(copy, (pitch * height + 0xFFFF) & ~0xFFFF)
        except UcError:
            pass
        seed_at = sym['fm_leaks_seed_override'][0]
        for seed in (0x1234567, 0x9E3779B9, 0xDEADBEEF, 0x2545F491, 0x51ED270B, 0x0BADF00D):
            for level, color in ((1, 0), (2, 1), (2, 2)):
                uc.mem_write(seed_at, struct.pack('<I', seed))
                only(**{'LIGHT LEAKS': leaks_value(level, color)})
                uc.mem_write(plane, gradient * height)
                uc.mem_write(copy, gradient * height)
                call(sym['fm_still_probe_resize'][0], 1, args + 0x200, 2, 3, count=400_000_000)
                call(sym['fm_leaks_reference'][0], copy, pitch, width_b, height, count=400_000_000)
                got, want = bytes(uc.mem_read(plane, pitch * height)), bytes(uc.mem_read(copy, pitch * height))
                if got != want:
                    bad = next(i for i in range(len(got)) if got[i] != want[i])
                    raise AssertionError(f'LEAKS lit range differs from full rows: seed {seed:#x} level {level} '
                                         f'color {color}, first at row {bad // pitch} byte {bad % pitch}')
                exact += want != gradient * height
        uc.mem_write(seed_at, struct.pack('<I', 0))
        assert exact >= 6, f'only {exact} of 18 seeded plans drew a leak'
    if os.environ.get('EMU_DUMP_DIR'):
        from PIL import Image
        for color, name in ((0, 'warm'), (1, 'red'), (2, 'rainbow')):
            gray = bytes([70, 70, 128, 128]) * (pitch // 4)
            uc.mem_write(plane, gray * height)
            only(**{'LIGHT LEAKS': leaks_value(2, color)})
            call(sym['fm_still_probe_resize'][0], 1, args + 0x200, 2, 3, count=400_000_000)
            raw = bytes(uc.mem_read(plane, pitch * height))
            ycc = bytearray()
            for y in range(height):
                row = raw[y * pitch:y * pitch + width_b]
                for i in range(0, width_b, 4):
                    y0, y1, cb, cr = row[i:i + 4]
                    ycc += bytes([y0, cb, cr, y1, cb, cr])
            Image.frombytes('YCbCr', (width_b // 2, height), bytes(ycc)).convert('RGB').save(
                os.path.join(os.environ['EMU_DUMP_DIR'], f'leaks-strong-{name}.png'))
    print(f'still probe ok: record and pass through; LIGHT LEAKS STRONG changed {changed}/{height} rows, '
          f'lit-range reads byte-identical to full rows ({exact} seeded leaks), '
          'padding untouched; OFF leaves the plane alone')


def park_check(uc, call, sym, ff):
    """MENU closed with the cursor on our page (depth 3) or leaf (depth 4): after a few OSD planes the
    cursor is walked up to SET UP exactly as stock BACK (0x293df70, level 0x17) leaves it; stock nodes
    and an open MENU are never touched."""
    C = CURSOR
    page = v7.v2.T_PAGE
    leaf = struct.unpack_from('<Q', ff, v7.v2.u64(ff, page + 0x20) + 8)[0]
    root = 0x186C560
    ordinal = lambda node: struct.unpack_from('<H', ff, node + 0x30)[0]
    target, row = sym['fm_osd_install'][0], 0x61100000
    uc.mem_write(row, struct.pack('<HH', 0, 0))            # no plane to draw: only the park runs

    def setup(node, depth, history, active=0):
        uc.mem_write(C, struct.pack('<QH', node, 0x7777))
        uc.mem_write(C + 0xC, bytes(range(16)))
        for d in range(8):
            uc.mem_write(C + 0x1944 + 16 * d, bytes([0xA0 + d]) * 16)
        uc.mem_write(C + 0x1A34, struct.pack('<I', depth))
        uc.mem_write(C + 0x1A40, b''.join(struct.pack('<Q', h) for h in history))
        uc.mem_write(C + 0x1AB8, struct.pack('<I', 1))
        frames(1)                                            # a plane with MENU open restarts the count
        uc.mem_write(C + 0x1AB8, struct.pack('<I', active))

    def frames(n):
        for _ in range(n):
            call(target, 0, row, 0x60000000, 0x61000000, 0, 0)

    def state():
        node, ordn = struct.unpack('<QH', uc.mem_read(C, 10))
        return node, ordn, struct.unpack('<I', uc.mem_read(C + 0x1A34, 4))[0], bytes(uc.mem_read(C + 0xC, 16))

    setup(page, 3, [root, 0x18607B8, SETUP_NODE])
    frames(2)
    assert state()[0] == page, 'parked too early'
    frames(3)
    assert state() == (SETUP_NODE, ordinal(SETUP_NODE), 2, bytes([0xA2]) * 16), state()
    assert bytes(uc.mem_read(C + 0x1944 + 16 * 3, 16)) == bytes(range(16)), 'page position saved'
    setup(leaf, 4, [root, 0x18607B8, SETUP_NODE, page])   # cursor on a sub-category page (depth 4)
    frames(5)
    assert state()[:3] == (SETUP_NODE, ordinal(SETUP_NODE), 2), state()
    item_leaf = struct.unpack_from('<Q', ff, v7.v2.u64(ff, leaf + 0x20) + 8)[0]   # a value leaf (depth 5)
    setup(item_leaf, 5, [root, 0x18607B8, SETUP_NODE, page, leaf])
    frames(5)
    assert state()[:3] == (SETUP_NODE, ordinal(SETUP_NODE), 2), ('depth-5 leaf', state())
    setup(POWER_NODE, 3, [root, 0x18607B8, SETUP_NODE])
    frames(5)
    assert state()[0] == POWER_NODE and state()[2] == 3, 'stock node touched'
    setup(page, 3, [root, 0x18607B8, SETUP_NODE], active=1)
    frames(5)
    assert state()[0] == page and state()[2] == 3, 'touched with MENU open'
    uc.mem_write(C, struct.pack('<Q', SETUP_NODE))
    print('park ok: page and leaf walked up to SET UP as stock BACK; stock node and open MENU untouched')


def core_load_check(uc, call, card, mod_dir, core_dir, patches, cursor):
    """The v8 core: refuses while the kernel's table index reaches near the arena or an arena page is
    used, then loads FUJIMOD/XCAPE.BIN through emulated file wrappers into 0x400000, installs the hook
    words and forwards lookups to the loaded image. Returns the core's lookup (the loader stub's target)."""
    from unicorn import UC_HOOK_CODE
    csym = v7.symbols(os.path.join(core_dir, 'mods.sym.txt'))
    xcape = open(os.path.join(card, 'FUJIMOD', 'XCAPE.BIN'), 'rb').read()
    image = open(os.path.join(mod_dir, 'region.bin'), 'rb').read()
    uc.mem_map(0x400000, 0xC0000)                     # arena block (0x400000..0x4bc000 used), zero
    uc.mem_map(0xA4000, 0x1000)                       # kernel table allocator state
    try:                                              # ui_mode page (boot_diag reads current word 0x25F4F18)
        uc.mem_map(0x25F4000, 0x1000)
    except UcError:
        pass
    uc.mem_write(0x25F4F18, struct.pack('<I', 3))     # REC, so rec_mode()/boot_diag see live view
    uc.mem_write(fw(0x14C9A18), struct.pack('<II', RET_OK, RET))         # mapper -> 0
    uc.mem_write(fw(0x14C9780), struct.pack('<I', RET))                  # D-cache clean (whole)
    try:
        uc.mem_map(0x5B000, 0x1000)
    except UcError:
        pass
    uc.mem_write(0x5B890, struct.pack('<I', RET))                    # I-cache invalidate
    files = {}

    def ret(value):
        uc.reg_write(UC_ARM64_REG_X0, value)
        uc.reg_write(UC_ARM64_REG_PC, uc.reg_read(UC_ARM64_REG_LR))

    def fs(uc_, address, size, data):
        if address == 0x1122A60:                                     # open(path, mode, &fd)
            path = bytes(uc.mem_read(uc.reg_read(UC_ARM64_REG_X0), 64)).split(b'\0')[0].decode()
            if path == 'A:\\FUJIMOD\\XCAPE.BIN' and uc.reg_read(UC_ARM64_REG_X1) & 0xFFFFFFFF == 0:
                files[7] = 0
                uc.mem_write(uc.reg_read(UC_ARM64_REG_X2), struct.pack('<i', 7))
                return ret(0)
            return ret(0x13)
        if address == 0x1122B70:                                     # read(fd, size, buffer, &done)
            fd, n = uc.reg_read(UC_ARM64_REG_X0) & 0xFFFFFFFF, uc.reg_read(UC_ARM64_REG_X1) & 0xFFFFFFFF
            buffer, done = uc.reg_read(UC_ARM64_REG_X2), uc.reg_read(UC_ARM64_REG_X3)
            if fd not in files:
                return ret(0x13)
            chunk = xcape[files[fd]:files[fd] + n]
            uc.mem_write(buffer, chunk)
            files[fd] += len(chunk)
            uc.mem_write(done, struct.pack('<I', len(chunk)))
            return ret(0)
        if address == 0x1122BD8:                                     # close(fd)
            files.pop(uc.reg_read(UC_ARM64_REG_X0) & 0xFFFFFFFF, None)
            return ret(0)
    for a in (0x1122A60, 0x1122B70, 0x1122BD8):
        uc.hook_add(UC_HOOK_CODE, fs, begin=a, end=a)

    for w in patches['words']:                       # stock words at the sites (APP_B is not in the image)
        if w['address'] != v7.LOOKUP_ENTRY and struct.unpack('<I', uc.mem_read(w['address'], 4))[0] == 0:
            uc.mem_write(w['address'], struct.pack('<I', w['old']))
    core, state, status = csym['menu_registry_lookup'][0], csym['state'][0], csym['fm_core_status'][0]
    word = lambda a: struct.unpack('<I', uc.mem_read(a, 4))[0]
    cursor(SETUP_NODE)
    # Refusal 1: the table allocator's next page (0xbe000 + index * 4 KiB) within 64 KiB of the arena.
    uc.mem_write(0xA4338, struct.pack('<I', (0x400000 - 0xBE000) // 0x1000 - 8))
    assert call(core, 128, 0, count=50_000_000) == SETUP_NODE
    assert word(state) == 2 and bytes(uc.mem_read(0x400000, 64)) == bytes(64), 'refused: high index'
    refused_step = word(status)
    # Refusal 2: a used arena page.
    uc.mem_write(state, struct.pack('<I', 0))                       # retry, as after a reboot
    uc.mem_write(0xA4338, struct.pack('<I', 29))
    uc.mem_write(0x4B0000, b'\x01')
    assert call(core, 128, 0, count=50_000_000) == SETUP_NODE and word(state) == 2, 'refused: used page'
    uc.mem_write(0x4B0000, b'\x00')
    # Load: index 29 (the capture), arena zero.
    uc.mem_write(state, struct.pack('<I', 0))
    assert call(core, 128, 0, count=50_000_000) == SETUP_NODE
    assert word(state) == 1, ('load failed at step', word(status))
    msym = v7.symbols(os.path.join(mod_dir, 'mods.sym.txt'))
    code = msym['__x70mod_rodata_end'][0] - 0x400000        # code + constants (variables changed since)
    assert bytes(uc.mem_read(0x400000, code)) == image[:code], 'image copied'
    for w in patches['words']:
        if w['address'] != v7.LOOKUP_ENTRY:
            assert word(w['address']) == w['new'], hex(w['address'])
    print(f'core ok: refused at a high table index (step {refused_step}) and with a used arena page; loaded '
          f'XCAPE.BIN ({len(xcape)} bytes): image at 0x400000, {len(patches["words"]) - 1} hook words installed')
    return core


def loader_check(uc, call, patches):
    """The SD card loader stub at the menu_registry_lookup entry: installs every word on the first
    lookup with MENU open, reinstalls words the camera restored to stock, and runs the mod with MENU
    closed; mapper and cache maintenance are stubbed (mapper returns 0)."""
    entry, loaded = 0x15ED2B0, None
    uc.mem_write(fw(0x14C9A18), struct.pack('<II', RET_OK, RET))         # mapper -> 0
    uc.mem_write(fw(0x14C97AC), struct.pack('<I', RET))                  # D-cache clean
    uc.mem_map(0x5B000, 0x1000)
    uc.mem_write(0x5B890, struct.pack('<I', RET))                    # I-cache invalidate
    words = [w for w in patches['words'] if w['address'] != v7.LOOKUP_ENTRY]
    word = lambda a: struct.unpack('<I', uc.mem_read(a, 4))[0]
    for w in words:
        uc.mem_write(w['address'], struct.pack('<I', w['old']))
    menu = lambda open_: uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', int(open_)))
    uc.mem_write(CURSOR, struct.pack('<Q', SETUP_NODE))
    menu(False)
    assert call(entry, 128) == SETUP_NODE and all(word(w['address']) == w['old'] for w in words), 'closed, unloaded: stock'
    menu(True)
    assert call(entry, 128) == SETUP_NODE and all(word(w['address']) == w['new'] for w in words), 'first open: installed'
    victim = words[0]
    uc.mem_write(victim['address'], struct.pack('<I', victim['old']))
    menu(False)
    assert call(entry, 191) == POWER_NODE and word(victim['address']) == victim['old'], 'closed: no check'
    menu(True)
    assert call(entry, 191) == POWER_NODE and all(word(w['address']) == w['new'] for w in words), 'restored word reinstalled'
    uc.mem_write(victim['address'], struct.pack('<I', 0x12345678))   # neither old nor new: nothing written
    assert call(entry, 128) == SETUP_NODE and word(victim['address']) == 0x12345678
    print('loader ok: install, reinstall after stock restore, closed-menu path, foreign word left alone')


def write_png(path, width, height, pixels):
    """Grayscale PNG: drawn pixels white on a dark gray image area."""
    import zlib
    rows = bytearray()
    for y in range(height):
        rows.append(0)
        rows += bytes(255 if (x, y) in pixels else 48 for x in range(width))
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 0, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(bytes(rows))) + chunk(b'IEND', b''))


def decode(line, length):
    pixels = []
    for r in range(0, length, 5):
        pixels += [struct.unpack_from('<I', line, r)[0]] * (line[r + 4] + 1)
    return pixels


def osd_check(uc, call, sym, items):
    item_names = [name for name, _, _ in items]
    framing_setting = 0xE02 + item_names.index('FRAMING GUIDELINE') if 'FRAMING GUIDELINE' in item_names else None
    """FRAMING GUIDELINE through the stock convert's install BL: each guide on a blank 960x640 plane
    (the image area is the whole plane at 3:2), checked against its geometry; nothing while MENU is open."""
    width, height, stride = 960, 640, 0xF00
    primary, lengths, row = 0x60000000, 0x61000000, 0x61100000
    uc.mem_map(primary, 0x1000000)
    uc.mem_map(lengths, 0x200000)
    ui_mode = 0x25F4F18                         # osd.c draws only while ui_mode (current word) is 3 REC
    try:                                        # may already be mapped by core_load_check
        uc.mem_map(ui_mode & ~0xFFF, 0x1000)
    except UcError:
        pass
    uc.mem_write(ui_mode, struct.pack('<4I', 3, 4, 0, 0))
    uc.mem_write(row, struct.pack('<HH', width, height))
    uc.mem_write(fw(0x1478DC8), struct.pack('<II', 0x52800540, RET))     # osd_install_plane stub: mov w0, #42
    site = fw(0x147912C)
    word = struct.unpack('<I', uc.mem_read(site, 4))[0]
    target = site + (((word & 0x3FFFFFF) ^ 0x2000000) - 0x2000000) * 4
    assert word >> 26 == 0x25 and target == sym['fm_osd_install'][0], 'hook word not written'
    blank = bytes.fromhex('00000000ff' * 3 + '00000000bf')
    white = 0xFFFFFFD0
    credit_ink = {0xFFFFFFF0, 0xCDCDCDF0, 0xC0, 0x80}   # credits.c WHITE, DIM version, SHADOW, PLATE; draws top-left

    def render(guide, menu_open=False):
        if framing_setting is not None:
            call(APPLY, framing_setting, guide)
        uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', int(menu_open)))
        for y in range(height):
            uc.mem_write(primary + y * stride, blank)
        uc.mem_write(lengths, struct.pack(f'<{height}H', *([20] * height)))
        assert call(target, 0, row, primary, lengths, 0, 7) == 42
        lines = [decode(uc.mem_read(primary + y * stride, stride), struct.unpack('<H', uc.mem_read(lengths + 2 * y, 2))[0])
                 for y in range(height)]
        assert all(len(p) == width for p in lines), guide
        assert all(set(p) <= {0, white} | credit_ink for p in lines), guide
        return {(x, y) for y, p in enumerate(lines) for x, v in enumerate(p) if v}

    names = [name for name, _, _ in items]
    if 'ASPECT RATIO' in names:                 # OFF for the credit + framing checks (gates leave every item set)
        call(APPLY, 0xE02 + names.index('ASPECT RATIO'), 0)
        call(APPLY, 0xE02 + names.index('SURROUND VIEW'), 0)
    if 'DESQUEEZE' in names:                     # OFF so later tests (still_probe/xpan, unmapped plane) don't resample
        call(APPLY, 0xE02 + names.index('DESQUEEZE'), 0)

    # The credits wordmark draws top-left in REC whenever MENU is closed (credits.c). Isolate it (a fixed
    # top-left box) so the guide/aspect geometry below is unaffected, and confirm it hides with MENU open.
    credit = render(0)
    assert len(credit) > 50 and max(y for _, y in credit) < 100, ('XMOD badge missing or outside its box', len(credit))
    assert render(0, menu_open=True) == set() and render(1, menu_open=True) == set()
    def rg(guide, menu_open=False):             # guide/aspect pixels with the credit stripped
        return render(guide, menu_open) - credit

    if framing_setting is not None:
        ratio = rg(1)
        assert (366, 100) in ratio and (593, 100) in ratio and (365, 100) in ratio and all((x, 244) in ratio for x in range(width))
        assert (480, 100) not in ratio
        spirals = {g: rg(g) for g in (2, 3, 4, 5)}
        for g, px in spirals.items():
            assert len(px) > 2500, (g, len(px))
        def mirror(px, fx, fy):
            return {(width - 1 - x if fx else x, height - 1 - y if fy else y) for x, y in px}
        # 2 TOP LEFT, 3 TOP RIGHT, 4 BOTTOM LEFT, 5 BOTTOM RIGHT: mirrors of one spiral.
        for a, b, fx, fy in ((2, 5, True, True), (3, 4, True, True), (2, 3, True, False), (2, 4, False, True)):
            m, o = mirror(spirals[a], fx, fy), spirals[b]
            near = sum(1 for x, y in m if any((x + dx, y + dy) in o for dx in (-1, 0, 1) for dy in (-1, 0, 1)))
            assert near / len(m) > 0.97, (a, b, near / len(m))
        for mode in (4, 5, 6, 0):                   # PLAY, SETUP, unknown: nothing drawn (not even the credit)
            uc.mem_write(ui_mode, struct.pack('<4I', mode, 3, 0, 0))
            assert render(1) == set(), mode
        uc.mem_write(ui_mode, struct.pack('<4I', 3, 0, 0, 0))
        assert rg(1) == ratio
        log = [struct.unpack('<4I', uc.mem_read(sym['fm_osd_mode_log'][0] + 16 * k, 16)) for k in range(16)]
        changes = struct.unpack('<I', uc.mem_read(sym['fm_osd_mode_changes'][0], 4))[0]
        assert changes >= 5 and [e[1] for e in log[(changes - 5) % 16:(changes - 5) % 16 + 5]] == [4, 5, 6, 0, 3], (changes, log)
        symmetry = rg(6)
        assert (295, 443) in symmetry and (665, 196) in symmetry and (480, 320) in symmetry and (480, 100) not in symmetry
        assert (295, 100) in symmetry and all((x, 443) in symmetry for x in range(0, width, 37))
        if os.environ.get('EMU_DUMP_DIR'):
            for name, px in (('golden-ratio', ratio), ('spiral-top-left', spirals[2]), ('spiral-top-right', spirals[3]),
                             ('spiral-bottom-left', spirals[4]), ('spiral-bottom-right', spirals[5]),
                             ('dynamic-symmetry', symmetry)):
                write_png(os.path.join(os.environ['EMU_DUMP_DIR'], name + '.png'), width, height, px)
    else:                                       # no FRAMING GUIDELINE row: the ui_mode gate on ASPECT lines
        aspect_setting = 0xE02 + names.index('ASPECT RATIO')
        call(APPLY, aspect_setting, XPAN)
        ratio = set()
        lines_only = rg(0)
        assert lines_only and render(0, menu_open=True) == set()
        for mode in (4, 5, 6, 0):               # PLAY, SETUP, unknown: nothing drawn, plane untouched
            uc.mem_write(ui_mode, struct.pack('<4I', mode, 3, 0, 0))
            assert render(0) == set(), mode
        uc.mem_write(ui_mode, struct.pack('<4I', 3, 0, 0, 0))
        assert rg(0) == lines_only
        log = [struct.unpack('<4I', uc.mem_read(sym['fm_osd_mode_log'][0] + 16 * k, 16)) for k in range(16)]
        changes = struct.unpack('<I', uc.mem_read(sym['fm_osd_mode_changes'][0], 4))[0]
        assert changes >= 5 and [e[1] for e in log[(changes - 5) % 16:(changes - 5) % 16 + 5]] == [4, 5, 6, 0, 3], (changes, log)
        call(APPLY, aspect_setting, 0)
        assert rg(0) == set()
        print('osd ui_mode gate ok: aspect lines only in REC, nothing with MENU open or in PLAY/SETUP')
    if 'ASPECT RATIO' in names:                 # SURROUND VIEW LINE: the crop's cut edges across the 3:2 area
        xpan_setting = 0xE02 + names.index('ASPECT RATIO')
        view_setting = 0xE02 + names.index('SURROUND VIEW')
        call(APPLY, xpan_setting, XPAN)
        call(APPLY, view_setting, 0)
        _, top, _, band = aspect_rect(XPAN, width, height)
        assert (top, band) == (142, 354)
        rows = {top - 1, top, top + band - 1, top + band}
        xpan_only = rg(0)
        assert xpan_only == {(x, y) for y in rows for x in range(width)}, sorted({y for _, y in xpan_only})
        if framing_setting is not None:
            combined = rg(1)
            assert ratio <= combined and xpan_only <= combined and combined <= ratio | xpan_only
            assert render(1, menu_open=True) == set()
        call(APPLY, xpan_setting, 6)                # 7:6: two vertical lines, full height
        left7, _, kept7, _ = aspect_rect(6, width, height)
        cols = {left7 - 1, left7, left7 + kept7 - 1, left7 + kept7}
        col_set = {(x, y) for x in cols for y in range(height)}
        got = render(0)                             # the full-height lines draw OVER the credit; credit shows only off them
        assert col_set <= got and got <= col_set | credit
        call(APPLY, xpan_setting, 0)
        assert rg(0) == set()
        print(f'osd aspect lines ok: 65:24 rows {sorted(rows)}, 7:6 columns {sorted(cols)}' + (', alone and with GOLDEN RATIO' if framing_setting is not None else ''))
        # SEMI-TRANSPARENT / BLACK: the 3:2 area outside the crop shaded UNDER the stock graphics. Row 10
        # carries an opaque 20-pixel record (stock info) that must survive; transparent pixels are shaded.
        info_row, red = 10, 0xFF0000FF            # A=0xff, B=0, G=0, R=0xff -> bytes ff 00 00 ff
        def colors(menu_open=False):
            if framing_setting is not None:
                call(APPLY, framing_setting, 0)
            uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', int(menu_open)))
            for y in range(height):
                uc.mem_write(primary + y * stride, blank)
            info = bytes.fromhex('0000000063') + bytes.fromhex('ff0000ff13') + bytes.fromhex('00000000ff' * 3) + bytes.fromhex('0000000047')
            uc.mem_write(primary + info_row * stride, info)
            lens = [20] * height
            lens[info_row] = len(info)
            uc.mem_write(lengths, struct.pack(f'<{height}H', *lens))
            assert call(target, 0, row, primary, lengths, 0, 7) == 42
            return [decode(uc.mem_read(primary + y * stride, stride), struct.unpack('<H', uc.mem_read(lengths + 2 * y, 2))[0])
                    for y in range(height)]
        for aspect in (XPAN, 6):
            call(APPLY, xpan_setting, aspect)
            kl, kt, kw, kh = aspect_rect(aspect, width, height)
            for view, shade in ((1, 0x80), (2, 0xFF)):
                call(APPLY, view_setting, view)
                lines = colors()
                assert all(len(p) == width for p in lines)
                for y, p in enumerate(lines):
                    want = [0 if kt <= y < kt + kh and kl <= x < kl + kw else shade for x in range(width)]
                    if y == info_row:
                        want[100:120] = [red] * 20
                    for x in range(width):               # the credit box (credits.c) draws over its own pixels
                        if (x, y) not in credit:
                            assert p[x] == want[x], (aspect, view, y, x)
                assert all(set(p) == {0} or y == info_row for y, p in enumerate(colors(menu_open=True))), 'drawn with MENU open'
        call(APPLY, xpan_setting, 0)
        call(APPLY, view_setting, 0)
        print(f'osd surround ok: semi-transparent and black under the stock info, 65:24 rows and 7:6 columns')
    call(APPLY, 0xE02, 0)
    uc.mem_write(CURSOR + 0x1AB8, struct.pack('<I', 1))
    if framing_setting is not None:
        print('osd framing guides ok:', {name: len(px) for name, px in
              (('ratio', ratio), ('spiral', spirals[5]), ('symmetry', symmetry))})
    uc.mem_write(row, struct.pack('<HH', width, height))
    osd_random(uc, call, sym, primary, lengths, row)


def osd_random(uc, call, sym, primary, lengths, row):
    """fm_osd_line against a reference on random busy lines with 1..3 sorted spans."""
    import random
    rnd = random.Random(5)
    width, height, stride = 960, 640, 0xF00
    osd, runs = 0x61200000, 0x61300000
    uc.mem_map(osd, 0x1000)
    uc.mem_map(runs, 0x1000)
    uc.mem_write(osd, struct.pack('<QQIII', primary, lengths, width, height, stride))
    for case in range(300):
        y = rnd.randrange(height)
        pixels, records = [], b''
        while len(pixels) < width:
            n = min(rnd.choice([1, 2, 7, 40, 256]), width - len(pixels))
            color = rnd.choice([0, 0x80112233, 0xFF445566, 0x10FFFFFF])
            pixels += [color] * n
            records += struct.pack('<IB', color, n - 1)
        uc.mem_write(primary + y * stride, records + bytes(stride - len(records)))
        uc.mem_write(lengths + 2 * y, struct.pack('<H', len(records)))
        edges = sorted(rnd.sample(range(width + 1), 2 * rnd.randint(1, 3)))
        spans = [(edges[i], edges[i + 1], rnd.getrandbits(32), rnd.choice([0, 0, rnd.randrange(1, 256)]))
                 for i in range(0, len(edges), 2)]
        uc.mem_write(runs, b''.join(struct.pack('<IIII', *s) for s in spans))
        ok = call(sym['fm_osd_line'][0], osd, y, runs, len(spans)) & 0xFF
        length = struct.unpack('<H', uc.mem_read(lengths + 2 * y, 2))[0]
        got = decode(uc.mem_read(primary + y * stride, stride), length)
        want = list(pixels)
        def mix(old, new, a):                    # osd.c blend: per byte, rounded, C division
            out = 0
            for i in range(4):
                o_, n_ = (old >> 8 * i) & 0xFF, (new >> 8 * i) & 0xFF
                v = (n_ - o_) * a + (127 if n_ >= o_ else -127)
                out |= (o_ + (abs(v) // 255) * (1 if v >= 0 else -1)) << 8 * i
            return out
        for x0, x1, color, blend in spans:
            want[x0:x1] = [mix(p, color, blend) for p in want[x0:x1]] if blend else [color] * (x1 - x0)
        if len(records) + 5 * 4 * len(spans) <= 3840:  # fits the scratch: must be edited
            assert ok and got == want, (case, spans, ok)
        else:
            assert (ok and got == want) or (not ok and got == pixels), case
    print('osd random lines ok')


def airdrop_check(uc, call, sym):
    """AirDrop (airdrop.c + airdrop_app.c from x70view PR #3235): the app's worker model, its host
    services and its screen, all inside the xt5-mods image. Stubs only the stock calls the host makes
    (mapper, task create, sleep, tick, fs_dir_*); the app's own init/scan_photos/step/encode_line and
    the host's draw into the OSD plane run for real."""
    from unicorn import UC_HOOK_CODE
    width, height, stride = 960, 640, 0xF00
    primary, lengths, sdesc = 0x60000000, 0x61000000, 0x61200000
    for base, size in ((0x24000000, 0x300000), (0x24300000, 0x300000), (0x24600000, 0x100000),
                       (0x23a9000, 0x1000), (0x0524F000, 0x1000), (primary, 0x1000000),
                       (lengths, 0x200000), (sdesc & ~0xFFF, 0x1000)):
        have = [(r[0], r[1]) for r in uc.mem_regions()]
        for p in range(base, base + size, 0x1000):
            if not any(a <= p < b for a, b in have):
                try:
                    uc.mem_map(p, 0x1000)
                except UcError:
                    pass
    w32 = lambda nm, v: uc.mem_write(sym[nm][0], struct.pack('<I', v & 0xffffffff))
    r32 = lambda nm: struct.unpack('<I', uc.mem_read(sym[nm][0], 4))[0]

    # Stock stubs the host calls. Every mapper call succeeds; the task create accepts the cfg.
    uc.mem_write(fw(0x14C9A18), struct.pack('<2I', 0x52800000, RET))    # mapper(addr,size,flags) -> 0
    uc.mem_write(fw(0x14C5DF4), struct.pack('<2I', 0x52800000, RET))    # task create(&cfg) -> 0
    uc.mem_write(fw(0x14C6318), struct.pack('<I', RET))                 # sleep(ticks)

    clock = [100]
    def tick_hook(uc_, addr, size, data):
        p = uc_.reg_read(UC_ARM64_REG_X0)
        uc_.mem_write(p, struct.pack('<I', clock[0] & 0xffffffff))
        clock[0] += 1
        uc_.reg_write(UC_ARM64_REG_X0, 0)
        uc_.reg_write(UC_ARM64_REG_PC, uc_.reg_read(UC_ARM64_REG_LR))
    uc.hook_add(UC_HOOK_CODE, tick_hook, begin=fw(0x14C66A8), end=fw(0x14C66A8))

    sleep_hits = [0]
    def sleep_hook(uc_, addr, size, data):
        sleep_hits[0] += 1
        if sleep_hits[0] >= 2:                 # one air_task call = one full loop iteration
            uc_.reg_write(UC_ARM64_REG_PC, STOP)
    uc.hook_add(UC_HOOK_CODE, sleep_hook, begin=fw(0x14C6318), end=fw(0x14C6318))

    def cstr(uc_, addr):
        out = bytearray()
        while True:
            c = uc_.mem_read(addr + len(out), 1)[0]
            if not c:
                return out.decode('latin1')
            out.append(c)

    dirs, dir_state, dir_next = {}, {}, [1]
    def dir_open_hook(uc_, addr, size, data):
        path = cstr(uc_, uc_.reg_read(UC_ARM64_REG_X0))
        h = dir_next[0]; dir_next[0] += 1
        dirs[h] = path; dir_state[h] = 0
        uc_.mem_write(uc_.reg_read(UC_ARM64_REG_X1), struct.pack('<i', h))
        uc_.reg_write(UC_ARM64_REG_X0, 0)
        uc_.reg_write(UC_ARM64_REG_PC, uc_.reg_read(UC_ARM64_REG_LR))

    def put_entry(uc_, ptr, name, size, attr):
        buf = bytearray(0x50)
        nb = name.encode('latin1')[:0x2f]
        buf[:len(nb)] = nb
        struct.pack_into('<Q', buf, 0x30, size)
        buf[0x40] = attr
        uc_.mem_write(ptr, bytes(buf))

    def dir_read_hook(uc_, addr, size, data):
        h = uc_.reg_read(UC_ARM64_REG_X1) & 0xffffffff
        path = dirs.get(h, '').upper()
        idx = dir_state.get(h, 0)
        if path == 'A:\\DCIM':
            entries = [('100_FUJI', 0, 0x10)]
        elif '100_FUJI' in path:
            entries = [('DSCF1000.JPG', 1000000, 0), ('DSCF1001.JPG', 2000000, 0)]
        else:
            entries = []
        if idx < len(entries):
            name, sz, attr = entries[idx]
            put_entry(uc_, uc_.reg_read(UC_ARM64_REG_X2), name, sz, attr)
            dir_state[h] = idx + 1
            uc_.reg_write(UC_ARM64_REG_X0, 0)
        else:
            uc_.reg_write(UC_ARM64_REG_X0, 1)
        uc_.reg_write(UC_ARM64_REG_PC, uc_.reg_read(UC_ARM64_REG_LR))

    def dir_close_hook(uc_, addr, size, data):
        uc_.reg_write(UC_ARM64_REG_X0, 0)
        uc_.reg_write(UC_ARM64_REG_PC, uc_.reg_read(UC_ARM64_REG_LR))

    for a in (0x11225B0,):
        uc.hook_add(UC_HOOK_CODE, dir_open_hook, begin=a, end=a)
    uc.hook_add(UC_HOOK_CODE, dir_read_hook, begin=0x1122630, end=0x1122630)
    uc.hook_add(UC_HOOK_CODE, dir_close_hook, begin=0x1122728, end=0x1122728)

    # Boot (display hook, once) creates the worker; cfg is the task create call's argument.
    w32('fm_xc_live', 1)
    call(sym['fm_airdrop_boot'][0])
    assert r32('air_created') == 1 and uc.mem_read(sym['air_boot_rc'][0], 1)[0] == ord('R'), 'AirDrop worker not created'
    cfg = sym['fm_airdrop_boot.cfg'][0] if 'fm_airdrop_boot.cfg' in sym else None
    if cfg:
        cid, _, cname, cprio, cstack, centry, cexinf, cfield = struct.unpack('<IIQIIQQI', uc.mem_read(cfg, 0x2c))
        assert 0xB0 <= cid <= 0xDF and cprio == 10 and cstack == 0x10000 and centry == sym['air_task'][0] \
            and cfield == 0 and cstr(uc, cname) == 'adui', (hex(cid), cprio, cstack, cstr(uc, cname))

    # Open: maps + clears the window and signals the worker.
    call(sym['fm_airdrop_open'][0])
    assert call(sym['fm_airdrop_active'][0]) == 1, 'AirDrop did not open'
    assert r32('air_state') == 0 and r32('air_frame_ready') == 0, 'AirDrop ready before the worker ran'

    # version 1: the screen-first milestone skips the Linux bring-up in the app (tested separately)
    uc.mem_write(sym['air_host'][0] + 4, struct.pack('<I', 1))
    # PHOTOS.IDX: in the emulator (fm_xc_live == 0) the worker does not call read_file; preload the
    # index and its length (offset 120 = 0x78 in struct airdrop_host).
    idx_data = b'100_FUJI\tDSCF1000.JPG\t1000000\n100_FUJI\tDSCF1001.JPG\t2000000\n'
    uc.mem_write(sym['air_index'][0], idx_data)
    uc.mem_write(sym['air_host'][0] + 120, struct.pack('<I', len(idx_data)))
    w32('fm_xc_live', 0)                       # no stock GUI flush in the emulator
    sleep_hits[0] = 0
    call(sym['air_task'][0], count=500_000_000)
    assert r32('air_state') == 2 and r32('air_frame_ready') == 1 and r32('air_map_err') == 0, \
        ('worker init failed', r32('air_state'), r32('air_frame_ready'), r32('air_map_err'))
    assert r32('photo_count') == 2, ('photo scan', r32('photo_count'))
    ph = sym['photos'][0]
    raw = uc.mem_read(ph, 0x50)
    assert b'DSCF100' in raw, raw[:40]

    # Present one frame into a 960x640 plane and verify every row is a valid full-width run list.
    uc.mem_write(lengths, bytes(2 * height))
    uc.mem_write(primary, bytes(stride * height))
    osd = struct.pack('<QQIII', primary, lengths, width, height, stride)
    uc.mem_write(sdesc, osd)
    call(sym['fm_airdrop_draw'][0], sdesc)
    colors = set()
    for y in range(height):
        n = struct.unpack('<H', uc.mem_read(lengths + 2 * y, 2))[0]
        assert n > 0, ('empty AirDrop row', y)
        data = uc.mem_read(primary + y * stride, n)
        x = 0
        for r in range(0, len(data) - 4, 5):
            word = struct.unpack_from('<I', data, r)[0]
            run = data[r + 4] + 1
            colors.add((word >> 24, (word >> 16) & 0xff, (word >> 8) & 0xff))
            x += run
        assert x == width, ('row does not cover the panel', y, x, n)
    assert len(colors) >= 3, ('AirDrop screen looks blank', len(colors))

    # Key routing through the real input hook: Q -> START -> the app switches to the receiver list.
    try:
        uc.mem_map(0x25E3760 & ~0xFFF, 0x2000)
    except UcError:
        pass
    def key(code):
        uc.mem_write(0x25E3760, struct.pack('<I', code))
        uc.mem_write(0x25E3768, struct.pack('<H', 0))
        call(sym['fm_input_hook'][0])
        return struct.unpack('<I', uc.mem_read(0x25E3760, 4))[0]
    assert key(0x2c) == 0, 'Q must be consumed while AirDrop is open'
    assert r32('pressed') == (1 << 3), ('START not delivered to the app', hex(r32('pressed')))
    sleep_hits[0] = 0
    call(sym['air_task'][0], count=500_000_000)
    assert r32('mode') == 1, ('Q did not enter DEVICES', r32('mode'))
    assert struct.unpack('<I', uc.mem_read(0x24600804, 4))[0] == 1, 'AW_R_SCAN not set'

    # Half-shutter/Record closes the AirDrop screen and returns to the XMOD AIRDROP tab.
    assert key(0x7) == 0 and call(sym['fm_airdrop_active'][0]) == 0, 'AirDrop did not close'
    print('airdrop ok: worker init + DCIM scan (2 photos), 640 rows presented as full-width 960-px runs, '
          'key routing (Q->START->DEVICES, exit closes)')


if __name__ == '__main__':
    main()
