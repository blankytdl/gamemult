#!/usr/bin/env python3
"""Generates GameLink icon assets (icon.svg, icon-1024.png, icon.ico) from one set of parameters."""
import math
from PIL import Image, ImageDraw, ImageFilter

S = 2048                      # supersampled canvas
C = S / 2
R_RING, W_RING = 560, 150     # G ring radius / stroke
GAP_START, GAP_END = -38, 38  # opening on the right (degrees, 0 = 3 o'clock, clockwise positive in PIL)
NODE_R = 112

def lerp(a, b, t): return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))

# --- background: rounded square, diagonal gradient navy -> violet, soft top-left glow
bg = Image.new("RGBA", (S, S))
px = bg.load()
c0, c1 = (14, 18, 42), (96, 58, 245)
for y in range(S):
    for x in range(S):
        t = (x + y) / (2 * S)
        px[x, y] = lerp(c0, c1, t ** 1.1) + (255,)
PAD = 800
glow = Image.new("RGBA", (S + 2 * PAD, S + 2 * PAD), (0, 0, 0, 0))
ImageDraw.Draw(glow).ellipse((PAD - 300, PAD - 400, PAD + 1200, PAD + 900), fill=(120, 200, 255, 60))
glow = glow.filter(ImageFilter.GaussianBlur(220)).crop((PAD, PAD, PAD + S, PAD + S))
bg = Image.alpha_composite(bg, glow)
mask = Image.new("L", (S, S), 0)
ImageDraw.Draw(mask).rounded_rectangle((60, 60, S - 60, S - 60), radius=430, fill=255)
img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
img.paste(bg, (0, 0), mask)

# --- glyph: a "G" whose two ends are network nodes
glyph = Image.new("RGBA", (S, S), (0, 0, 0, 0))
d = ImageDraw.Draw(glyph)
TIP = 325                      # upper-right end of the ring (degrees, clockwise from 3 o'clock)
box = (C - R_RING, C - R_RING, C + R_RING, C + R_RING)
d.arc(box, 0, TIP, fill=(255, 255, 255, 255), width=W_RING)
def pt(deg, r=R_RING):
    a = math.radians(deg); return (C + r * math.cos(a), C + r * math.sin(a))
x0, y0 = pt(0)
BAR_X0 = C - 20
BAR_X1 = x0 + W_RING / 2          # flat right end, flush with the ring's outer edge (classic G spur)
d.rounded_rectangle((BAR_X0, C - W_RING / 2, BAR_X1, C + W_RING / 2), radius=W_RING // 2, fill=(255, 255, 255, 255))
d.rectangle((x0 - W_RING, C - W_RING / 2, BAR_X1, C + W_RING / 2), fill=(255, 255, 255, 255))
shadow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
shadow.paste((8, 4, 50, 150), (0, 40), glyph.filter(ImageFilter.GaussianBlur(30)).split()[3])
img = Image.alpha_composite(img, shadow)
img = Image.alpha_composite(img, glyph)
# nodes: white ring + cyan core, at the ring tip and at the inner end of the bar
nodes = Image.new("RGBA", (S, S), (0, 0, 0, 0))
nd = ImageDraw.Draw(nodes)
NODES = [pt(TIP), (BAR_X0 + 10, C)]
for (x, y) in NODES:
    nd.ellipse((x - NODE_R - 26, y - NODE_R - 26, x + NODE_R + 26, y + NODE_R + 26), fill=(255, 255, 255, 255))
    nd.ellipse((x - NODE_R, y - NODE_R, x + NODE_R, y + NODE_R), fill=(60, 220, 255, 255))
img = Image.alpha_composite(img, nodes)

out = img.resize((1024, 1024), Image.LANCZOS)
out.save("icon-1024.png")
sizes = [256, 128, 64, 48, 32, 24, 16]
out.save("icon.ico", format="ICO", sizes=[(s, s) for s in sizes])

# --- SVG with the same geometry (512 viewBox)
k = 512 / S
tipx, tipy = pt(TIP); rx0, ry0 = pt(0)
svg = f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512" width="512" height="512">
  <defs><linearGradient id="bg" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="#0e122a"/><stop offset="1" stop-color="#603af5"/></linearGradient></defs>
  <rect x="15" y="15" width="482" height="482" rx="107" fill="url(#bg)"/>
  <path d="M {rx0*k:.1f},{ry0*k:.1f} A {R_RING*k:.1f} {R_RING*k:.1f} 0 1 1 {tipx*k:.1f},{tipy*k:.1f}" fill="none" stroke="#fff" stroke-width="{W_RING*k:.1f}" stroke-linecap="round"/>
  <rect x="{BAR_X0*k:.1f}" y="{(C-W_RING/2)*k:.1f}" width="{(BAR_X1-BAR_X0)*k:.1f}" height="{W_RING*k:.1f}" rx="{W_RING/2*k:.1f}" fill="#fff"/>
  <circle cx="{tipx*k:.1f}" cy="{tipy*k:.1f}" r="{(NODE_R+26)*k:.1f}" fill="#fff"/><circle cx="{tipx*k:.1f}" cy="{tipy*k:.1f}" r="{NODE_R*k:.1f}" fill="#3cdcff"/>
  <circle cx="{(BAR_X0+10)*k:.1f}" cy="{C*k:.1f}" r="{(NODE_R+26)*k:.1f}" fill="#fff"/><circle cx="{(BAR_X0+10)*k:.1f}" cy="{C*k:.1f}" r="{NODE_R*k:.1f}" fill="#3cdcff"/>
</svg>
'''
open("icon.svg", "w").write(svg)
print("ok")
