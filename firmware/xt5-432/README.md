# X-T5 firmware 4.32

Made from `firmware/xt5-431` by matching code between the 4.31 and 4.32 RAM images (no camera on 4.32 yet).
Build with `XCAPE_TARGET=xt5-432 bash tools/build.sh STOCK_DIR OUT`, where STOCK_DIR holds the 4.32 stock
`ffboot.bin` and `marble_init.bin`. The build checks every stock symbol against that `ffboot.bin` by hash.

What changed from 4.31:

- Sections 0, 1 and 2 (boot, kernel) are byte-identical. All the BSS and RAM words MODS uses, its caves
  (loader 0x15ed2b0, menu tables 0x199d100, card BSS 0x199e000, arena 0x1b76000, core 0x1b98000) and the
  data tables it checks (LUT FILM table and curves, NR keys, icons, fonts) are unchanged.
- Code in section 4 shifts by small local amounts (+0x8 to +0x198). 99 of the 407 ledger symbols moved;
  `symbols.tsv` has their 4.32 addresses and hashes over the 4.32 bytes. `still_nr_group1` gained 0x40
  bytes (two 32-byte insertions), and its 13th `cfg_read` call, which the NR hook replaces, is still the 13th.
- `fm_target.h`: mapper, D-cache clean and malloc are +8; the GUI flush hash is recomputed (same code, four
  BL offsets differ because their callees moved by +8).
- `og_target.h`: the OPEN GATE CCDRW words are +0x8c, the MOVDC call +0x18c (its stock BL word differs,
  same callee), the live-view words +0x198 and the rect hook +8. Every stock word is checked against 4.32.
- `loader/targets/xt5-432.inc`: mapper and D-cache clean +8; everything else as 4.31.

`target.json`'s runtime region, island and `load_ready` are 4.31's. They are unchanged in the 4.32 image
but were not measured on a 4.32 camera.
