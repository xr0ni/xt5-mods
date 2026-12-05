"""Draw the LUT Converter app icon (AppIcon.icns): an isometric colour cube on a graphite tile.
    python tools/lut/mac/make_icon.py        (needs Pillow; macOS iconutil)
The cube's faces are 4 x 4 grids of graded colours, like the nodes of a 3D LUT."""
import math, os, shutil, subprocess, sys, tempfile
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
FONT = os.path.join(HERE, "..", "..", "..", "research", "xt5-431", "design", "fonts", "Michroma-Regular.ttf")
S = 1024 * 2                                     # supersampled


def lerp(a, b, t):
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(3))


def grade(r, g, b):                              # a teal/orange "look" over the RGB cube, so the faces read as a LUT
    l = 0.3 * r + 0.59 * g + 0.11 * b
    base = (r, g, b)
    warm, cool = (1.0, 0.62, 0.32), (0.12, 0.62, 0.70)
    tint = lerp(cool, warm, l)
    c = lerp(base, tint, 0.45)
    return tuple(int(255 * min(max(v, 0), 1)) for v in c)


def tile(draw):
    m, rad = int(S * 0.098), int(S * 0.185)       # Apple's grid: 824/1024 tile, ~185 radius
    top, bot = (44, 46, 50), (17, 18, 20)
    mask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(mask).rounded_rectangle((m, m, S - m, S - m), rad, fill=255)
    grad = Image.new("RGB", (S, S))
    gd = ImageDraw.Draw(grad)
    for y in range(S):
        gd.line([(0, y), (S, y)], fill=tuple(int(v) for v in lerp(top, bot, y / S)))
    return grad, mask, m


def main():
    grad, mask, m = tile(None)
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    shadow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(shadow).rounded_rectangle((m, m + 24, S - m, S - m + 24), int(S * 0.185), fill=(0, 0, 0, 120))
    img.alpha_composite(shadow.filter(ImageFilter.GaussianBlur(30)))
    img.paste(grad, (0, 0), mask)
    d = ImageDraw.Draw(img)

    # Isometric cube: RGB axes x (right-down), z (left-down), y (up); the hidden corner (0,0,0) projects to
    # the centre, as does the near corner (1,1,1). Visible faces: top y=1, right x=1, left z=1.
    cx, cy, e = S / 2, S * 0.43, S * 0.25
    X = (e * math.cos(math.radians(30)), e / 2)
    Z = (-e * math.cos(math.radians(30)), e / 2)

    def P(x, y, z):
        return (cx + X[0] * x + Z[0] * z, cy + X[1] * x + Z[1] * z - e * y)

    N, gap = 4, 0.04
    faces = [(lambda u, v: (u, 1, v), 1.0), (lambda u, v: (1, v, u), 0.84), (lambda u, v: (u, v, 1), 0.68)]
    for pos, shade in faces:
        for i in range(N):
            for j in range(N):
                u0, u1, v0, v1 = (i + gap) / N, (i + 1 - gap) / N, (j + gap) / N, (j + 1 - gap) / N
                quad = [P(*pos(u0, v0)), P(*pos(u1, v0)), P(*pos(u1, v1)), P(*pos(u0, v1))]
                c = grade(*pos((i + 0.5) / N, (j + 0.5) / N))
                d.polygon(quad, fill=tuple(int(v * shade) for v in c) + (255,))

    f = ImageFont.truetype(FONT, int(S * 0.085))
    t = "LUT"
    b = d.textbbox((0, 0), t, font=f)
    d.text((S / 2 - (b[2] - b[0]) / 2 - b[0], S * 0.735), t, font=f, fill=(237, 231, 220, 255))

    out = img.resize((1024, 1024), Image.LANCZOS)
    tmp = tempfile.mkdtemp()
    iconset = os.path.join(tmp, "AppIcon.iconset")
    os.makedirs(iconset)
    for sz in (16, 32, 128, 256, 512):
        out.resize((sz, sz), Image.LANCZOS).save(os.path.join(iconset, f"icon_{sz}x{sz}.png"))
        out.resize((sz * 2, sz * 2), Image.LANCZOS).save(os.path.join(iconset, f"icon_{sz}x{sz}@2x.png"))
    subprocess.run(["iconutil", "-c", "icns", iconset, "-o", os.path.join(HERE, "AppIcon.icns")], check=True)
    out.save(os.path.join(HERE, "AppIcon.png"))
    shutil.rmtree(tmp)
    print("AppIcon.icns, AppIcon.png")


if __name__ == "__main__":
    sys.exit(main())
