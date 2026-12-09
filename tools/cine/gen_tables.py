"""Generate the constant tables of mod/xt5-setup-category/cine.c from the float model (cine_ref.py).

    python gen_tables.py           print the block
    python gen_tables.py --write   replace the block between the GENERATED markers in cine.c
    python gen_tables.py --check   exit 1 if cine.c's block differs

Every table is the float model rounded once, so the C engine needs no pow/exp/log at run time.
"""
import math
import os
import sys


sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cine_ref as ref  # noqa: E402

CINE_C = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'mod', 'xt5-setup-category', 'cine.c')
BEGIN = '/* ---- BEGIN GENERATED TABLES (tools/cine/gen_tables.py; do not edit by hand) ---- */'
END = '/* ---- END GENERATED TABLES ---- */'


def rnd(x):
    return int(math.floor(x + 0.5))


def c_array(decl, values, per_line=12):
    lines = [decl + ' = {']
    for i in range(0, len(values), per_line):
        lines.append('    ' + ', '.join(str(v) for v in values[i:i + per_line]) + ',')
    lines.append('};')
    return '\n'.join(lines)


def tables():
    out = [BEGIN]
    # Linear light of half codes k/2, Q24: lin(code) = [2 code], encode midpoint (code - 0.5) = [2 code - 1].
    lin_half = [rnd(((k / 2) / 255.0) ** ref.GAMMA * (1 << 24)) for k in range(511)]
    out.append('/* lin(k / 2) = ((k / 2) / 255)^2.2, Q24, k = 0..510. */')
    out.append(c_array('static const u32 lin_half[511]', lin_half, 8))
    src = [rnd(v * 32768) for v in ref.source_table()[226:256]]
    assert ref.source_table()[225] == 0.0 and max(src) < 65536
    out.append('/* S(Y), Q15, Y = 226..255 (S = 0 at and below 225). */')
    out.append(c_array('static const u16 source_q15[30]', src, 10))
    lg = [rnd(math.log2(1 + i / 256) * 65536) for i in range(256)]
    out.append('/* log2(1 + i/256), Q16. */')
    out.append(c_array('static const u16 log2_frac[256]', lg, 12))
    ex = [rnd((2 ** (i / 256) - 1) * 65536) for i in range(256)]
    out.append('/* 2^(i/256) - 1, Q16. */')
    out.append(c_array('static const u16 exp2_frac[256]', ex, 12))
    p = [rnd(float(ref.disc_p(i / 256)) * 32768) for i in range(257)]
    out.append('/* Disc edge P(r2) for r2 = q^2 = i/256, Q15 (step 8: t = (1 - q)/0.45, P = t^2 (3 - 2t)). */')
    out.append(c_array('static const u16 disc_q15[257]', p, 12))
    sh = [rnd((1 - ref.KNEE) * (1 - math.exp(-(i / 256) / (1 - ref.KNEE))) * (1 << 18)) for i in range(321)]
    assert max(sh) < 65536
    out.append('/* Shoulder above the knee: 0.25 (1 - exp(-d / 0.25)) for d = x - 0.75 = i/256, Q18. */')
    out.append(c_array('static const u16 shoulder_q18[321]', sh, 12))
    g = ref.gauss_kernel()[ref.TAPS:]
    gq = [rnd(v * 65536) for v in g]
    gq[0] = 65536 - 2 * sum(gq[1:])
    out.append('/* Gaussian taps 0..6, sigma 1.25 cells, Q16, centre + 2 * sides = 65536 exactly. */')
    out.append(c_array('static const u32 gauss_q16[TAPS + 1]', gq, 7))
    area = rnd(2 * math.pi * ref.SIGMA_C ** 2 * 65536)
    out.append('/* 2 pi sigma^2, Q16. */')
    out.append('enum { AREA_Q16 = %d };' % area)
    lge = [rnd(math.log2(ref.TIER_GAIN[t]) * 65536) for t in (1, 2, 3)]
    out.append('/* log2 of the tier gain E (RED LIGHT 1.0, MEDIUM 1.35, STRONG 1.7), Q16. */')
    out.append(c_array('static const u32 log2_gain[3]', lge, 3))
    out.append('/* tau = 0.2 in Q19 (floor); the lit test uses tau (1 + 1/256), above the engine\'s ~0.2 % error in h,')
    out.append(' * so no pixel the model leaves dark is written. Knee 0.75, green 0.06, blue 0.015 in Q24. */')
    out.append('enum { TAU_Q19 = %d, LIT_Q19 = %d, KNEE_Q24 = %d, GREEN_Q24 = %d, BLUE_Q24 = %d };' % (
        int(math.floor(ref.TAU * (1 << 19))), int(math.ceil(ref.TAU * (1 + 1 / 256) * (1 << 19))),
        rnd(ref.KNEE * (1 << 24)), rnd(0.06 * (1 << 24)), rnd(0.015 * (1 << 24))))
    out.append(END)
    return '\n'.join(out) + '\n'


def main():
    block = tables()
    if len(sys.argv) < 2:
        sys.stdout.write(block)
        return 0
    with open(CINE_C) as f:
        text = f.read()
    a, b = text.index(BEGIN), text.index(END) + len(END) + 1
    if sys.argv[1] == '--check':
        same = text[a:b] == block
        print('cine.c tables', 'match' if same else 'DIFFER from', 'gen_tables.py')
        return 0 if same else 1
    if sys.argv[1] == '--write':
        with open(CINE_C, 'w') as f:
            f.write(text[:a] + block + text[b:])
        return 0
    return 2


if __name__ == '__main__':
    sys.exit(main())
