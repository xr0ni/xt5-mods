"""LUT FILMS: 8 rows after NOSTALGIC NEG in FILM SIMULATION, the Q menu and the film pop-up, on the card.

Ported from sawdsawd's x70view research/xt5-431/film-lut/film_rows.py (lut-film-rows.md, camera-proven on
4.31). Data only, in section 4 (kept from the card on a lean card too); the same addresses and bytes on 4.31
and 4.32 (checked below against the stock image).

  * Setting ids 0x6a3..0x6ae share one value list (0x1759c70) through the per-id pointer table 0x1bb1a30.
    Row k is UI value k; its columns: the stored code, the still context's film index, the internal code
    (the availability key) and a fourth code. The copy has UI value 26 empty (the film item-state case uses
    26 as its "any value usable" query) and UI 27..34 storing 27..34 with NOSTALGIC NEG's other three codes,
    so the pipeline and every check see NOSTALGIC NEG; lutfilm.c routes their jobs to index 14.
  * The FILM SIMULATION nodes (0x1831118 / 0x1831150, one row set), the Q grid (0x180a608) and the film
    pop-up (0x17d0a88) get the 8 rows after NOSTALGIC NEG; their records are NOSTALGIC NEG's with the name
    and every icon field set to a runtime text slot (lutfilm.c writes the LUT names there), the second name
    the same, the description texts and art empty.
lutfilm.c trims the rows to the FILM files on the card at runtime (the tables are laid out for all 8).
"""
import struct

TRANSLATOR = 0x01BB1A30
LIST, LIST_ROWS = 0x01759C70, 26          # UI values 0..25, then a 0xffff row
FILM_IDS = tuple(range(0x6A3, 0x6AF))
TYPE_NODES = (0x01831118, 0x01831150)
Q_NODE = 0x0180A608
POPUP_NODE = 0x017D0A88
NN_UI, NN_LIST_ROW = 16, (17, 18, 21, 19)
NN_TYPE_ROW, NN_Q_ROW = 8, 8
LUT_ROWS = 8
NEW_UI = tuple(range(27, 27 + LUT_ROWS))
END = 0x7FFFFFFE
REC = 0x60
# Runtime text slots for the row names: the last eight of 0x141d..0x1429 without 0x1425 (always "MOD MENU",
# menu.c). menu.c hands them out only while its own pages show; lutfilm.c writes the names back otherwise.
# lutfilm.c FILM_TEXT must match.
NAME_TEXT = (0x1421, 0x1422, 0x1423, 0x1424, 0x1426, 0x1427, 0x1428, 0x1429)
DATA = (0x01B94700, 0x01B96800)           # section 4 zero run (4.31 and 4.32)
DATA2 = (0x01B96900, 0x01B97000)


def u64(d, a):
    return struct.unpack_from('<Q', d, a)[0]


def rows_of(d, at, limit=64):
    out = []
    while len(out) < limit:
        r = bytes(d[at + 16 * len(out): at + 16 * len(out) + 16])
        if struct.unpack_from('<i', r)[0] == END:
            return out
        out.append(r)
    raise SystemExit(f'film rows: no row end at {at:#x}')


def check_stock(d):
    for sid in FILM_IDS:
        assert u64(d, TRANSLATOR + 8 * sid) == LIST, f'film rows: id {sid:#x} value list moved'
    rows = [struct.unpack_from('<4i', d, LIST + 16 * k) for k in range(LIST_ROWS + 1)]
    assert rows[NN_UI] == NN_LIST_ROW and rows[LIST_ROWS] == (0xFFFF,) * 4, 'film rows: value list'
    assert not {r[0] for r in rows[:LIST_ROWS]} & set(NEW_UI), 'film rows: store codes 27..34 taken'
    for nd in TYPE_NODES + (Q_NODE, POPUP_NODE):
        assert u64(d, nd + 8) & 0xFFFFFFFF == 0x6A3, f'film rows: node {nd:#x}'
    tr, tc = u64(d, TYPE_NODES[0] + 0x20), u64(d, TYPE_NODES[0] + 0x28)
    assert (u64(d, TYPE_NODES[1] + 0x20), u64(d, TYPE_NODES[1] + 0x28)) == (tr, tc)
    trows = rows_of(d, tr)
    assert len(trows) == 14 and struct.unpack_from('<iIQ', trows[NN_TYPE_ROW]) == (NN_UI, 0, 0)
    assert u64(d, tc + REC * NN_TYPE_ROW + 8) == 0xFF000BB2, 'film rows: NOSTALGIC NEG icon'
    qrows = rows_of(d, u64(d, Q_NODE + 0x20))
    assert len(qrows) == 20 and struct.unpack_from('<iIQ', qrows[NN_Q_ROW]) == (NN_UI, 0, 0)
    assert u64(d, u64(d, Q_NODE + 0x28) + REC * NN_Q_ROW + 0x10) == 0xDB5
    prows = rows_of(d, u64(d, POPUP_NODE + 0x20))
    assert len(prows) == 14 and struct.unpack_from('<iIQ', prows[NN_TYPE_ROW]) == (NN_UI, 0, 0)
    assert u64(d, u64(d, POPUP_NODE + 0x28) + REC * NN_TYPE_ROW + 0x10) == 0xDB5
    for a, b in (DATA, DATA2):
        assert not any(d[a:b]), f'film rows: {a:#x} in use'
    return tr, tc, trows, qrows, prows


def apply(d):
    """Write the tables into d (the card's ffboot.bin, bytearray). Returns the changed spans."""
    tr, tc, trows, qrows, prows = check_stock(d)
    blob, blob2, words = bytearray(), bytearray(), []

    def put(data, second=False):
        b, base = (blob2, DATA2[0]) if second else (blob, DATA[0])
        at = base + len(b)
        b.extend(data)
        b.extend(b'\0' * (-len(b) % 16))
        return at

    lst = bytearray(d[LIST:LIST + 16 * LIST_ROWS])
    lst += struct.pack('<4i', *(END,) * 4)
    for s in NEW_UI:
        lst += struct.pack('<4i', s, *NN_LIST_ROW[1:])
    lst += struct.pack('<4i', *(0xFFFF,) * 4)
    list_at = put(lst, second=True)
    words += [(TRANSLATOR + 8 * sid, LIST, list_at) for sid in FILM_IDS]

    def extend(rows, recs_at, nn, rows_second=False):
        recs = [bytes(d[recs_at + REC * k: recs_at + REC * (k + 1)]) for k in range(len(rows))]
        new_rows = [struct.pack('<iIQ', v, 0, 0) for v in NEW_UI]
        new_recs = []
        for t in NAME_TEXT:
            r = bytearray(recs[nn])
            assert struct.unpack_from('<Q', r, 0x10)[0] == 0xDB5
            struct.pack_into('<Q', r, 0x10, t)
            for off in range(0x08, REC, 8):         # icon fields take a text id too: the LUT's caption
                if struct.unpack_from('<Q', r, off)[0] >> 24 == 0xFF:
                    struct.pack_into('<Q', r, off, t)
            if struct.unpack_from('<Q', r, 0x18)[0] == 0xDB4:   # second name; no NN description or art
                struct.pack_into('<Q', r, 0x18, t)
                for off in range(0x38, REC, 8):
                    struct.pack_into('<Q', r, off, 0)
            new_recs.append(bytes(r))
        rows = rows[:nn + 1] + new_rows + rows[nn + 1:]
        recs = recs[:nn + 1] + new_recs + recs[nn + 1:]
        r_at = put(b''.join(rows) + struct.pack('<iIQ', END, 0, 0), rows_second)
        c_at = put(b''.join(recs) + b'\xff' * REC)
        return r_at, c_at

    r_at, c_at = extend(trows, tc, NN_TYPE_ROW)
    for nd in TYPE_NODES:
        words += [(nd + 0x20, tr, r_at), (nd + 0x28, tc, c_at)]
    qr, qc = u64(d, Q_NODE + 0x20), u64(d, Q_NODE + 0x28)
    r_at, c_at = extend(qrows, qc, NN_Q_ROW)
    words += [(Q_NODE + 0x20, qr, r_at), (Q_NODE + 0x28, qc, c_at)]
    pr, pc = u64(d, POPUP_NODE + 0x20), u64(d, POPUP_NODE + 0x28)
    r_at, c_at = extend(prows, pc, NN_TYPE_ROW, rows_second=True)
    words += [(POPUP_NODE + 0x20, pr, r_at), (POPUP_NODE + 0x28, pc, c_at)]
    assert DATA[0] + len(blob) <= DATA[1] and DATA2[0] + len(blob2) <= DATA2[1], 'film rows: tables too big'
    d[DATA[0]:DATA[0] + len(blob)] = blob
    d[DATA2[0]:DATA2[0] + len(blob2)] = blob2
    for at, old, new in words:
        assert u64(d, at) == old, hex(at)
        struct.pack_into('<Q', d, at, new)
    print(f'LUT FILMS: {LUT_ROWS} rows after NOSTALGIC NEG in FILM SIMULATION, Q and the pop-up '
          f'({len(blob)} + {len(blob2)} bytes, {len(words)} pointers)')
    return [(DATA[0], DATA[0] + len(blob)), (DATA2[0], DATA2[0] + len(blob2))] + [(a, a + 8) for a, _, _ in words]
