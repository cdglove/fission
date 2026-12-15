# Copyright (c) 2026 Christopher Glover.
#
# Licensed under the Apache License, Version 2.0 (the "License"); you may not
# use this file except in compliance with the License. You may obtain a copy of
# the License at
#
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
# WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
# License for the specific language governing permissions and limitations under
# the License.
"""Generates the Fission application icon for every platform.

A magnifying glass over a nucleus that has split in two, throwing off
neutrons, on a rounded square.
The shapes are defined once, on a 1024 unit canvas, and drawn both as SVG
and with Pillow, so the outputs match. Small sizes use a simpler variant,
drawn larger and with heavier strokes, so they stay legible.

Usage: python3 generate_app_icon.py [output_dir]

Writes, to output_dir (default: the app directory beside this script):
  fission.svg          scalable source, also the Linux scalable icon
  fission.ico          Windows
  fission.icns         macOS
  png/fission-N.png    Linux hicolor sizes and the embedded window icon
"""

import math
import pathlib
import shutil
import subprocess
import sys
import tempfile

from PIL import Image, ImageDraw, ImageFilter

CANVAS = 1024
SUPERSAMPLE = 4
# At or below this many pixels, the simple variant is drawn.
SIMPLE_MAX_SIZE = 48

PLATE_TOP = (30, 58, 138)  # #1E3A8A
PLATE_BOTTOM = (15, 23, 42)  # #0F172A
GLASS = (255, 255, 255)
PROTON = (249, 115, 22)  # #F97316
NEUTRON = (251, 191, 36)  # #FBBF24
# Separates the overlapping particles in a fragment.
PARTICLE_EDGE = (45, 64, 115)  # #2D4073
# The share of white in a particle's highlight.
HIGHLIGHT = 0.4

PNG_SIZES = [16, 22, 24, 32, 48, 64, 128, 256, 512]
ICO_SIZES = [16, 20, 24, 32, 40, 48, 64, 256]
ICNS_SIZES = [16, 32, 64, 128, 256, 512, 1024]
# iconutil's names for each point size, at 1x and 2x.
ICONSET_POINTS = [16, 32, 128, 256, 512]


def polar(centre, radius, degrees):
    """The point radius from centre, degrees clockwise from 3 o'clock."""
    a = math.radians(degrees)
    return (centre[0] + radius * math.cos(a), centre[1] + radius * math.sin(a))


def cluster(centre, radius, spacing, first_colour):
    """Seven overlapping particles: one in the middle and six around it.

    The six are listed first so the middle one is drawn over them.
    """
    colours = [PROTON, NEUTRON]
    particles = [
        (polar(centre, spacing, 30 + 60 * i), radius, colours[(i + first_colour) % 2])
        for i in range(6)
    ]
    particles.append((centre, radius, colours[first_colour]))
    return particles


def shapes(simple):
    """The icon's geometry on the 1024 unit canvas.

    Angles are in degrees clockwise from 3 o'clock, as y points down.
    """
    lens_centre = (440, 430)
    lens_radius = 210
    ring_width = 84 if simple else 60
    handle_width = 132 if simple else 100

    # The fragments fly apart along split_angle, and the neutrons freed
    # across it. Up close, each fragment is a cluster of protons and
    # neutrons. Small, they're single balls.
    split_angle = 20
    if simple:
        fragments = [
            [(polar(lens_centre, 82, split_angle + 180), 76, PROTON)],
            [(polar(lens_centre, 82, split_angle), 76, NEUTRON)],
        ]
        neutrons = []
    else:
        fragments = [
            cluster(polar(lens_centre, 86, split_angle + 180), 35, 42, 0),
            cluster(polar(lens_centre, 86, split_angle), 35, 42, 1),
        ]
        neutrons = [
            (polar(lens_centre, 138, split_angle - 90), 19),
            (polar(lens_centre, 140, split_angle + 90), 19),
            (polar(lens_centre, 148, split_angle - 58), 14),
        ]

    return {
        "plate": (100, 100, 924, 924, 186),
        "lens_centre": lens_centre,
        "lens_radius": lens_radius,
        "ring_width": ring_width,
        "lens_fill_alpha": 0 if simple else 0.12,
        "particle_edge": 0 if simple else 6,
        "highlights": not simple,
        # Starts on the ring's centre line with a flat end the ring covers,
        # so the two join without a bump.
        "handle": (polar(lens_centre, lens_radius, 45), (775, 765), handle_width),
        "fragments": fragments,
        "neutrons": neutrons,
        "shadow": not simple,
        # Drawn larger about the centre, so the plate's margin doesn't waste
        # the few pixels there are.
        "zoom": 1.12 if simple else 1.0,
    }


def highlight_colour(rgb):
    return tuple(round(c + (255 - c) * HIGHLIGHT) for c in rgb)


def highlight(centre, radius):
    """A particle's highlight, up and to the left of its middle."""
    return (centre[0] - radius * 0.32, centre[1] - radius * 0.32), radius * 0.3


def hex_colour(rgb):
    return "#{:02X}{:02X}{:02X}".format(*rgb)


def write_svg(path):
    s = shapes(simple=False)
    x0, y0, x1, y1, r = s["plate"]
    cx, cy = s["lens_centre"]
    (hx0, hy0), (hx1, hy1), hw = s["handle"]
    inner = s["lens_radius"] - s["ring_width"] / 2
    lines = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{CANVAS}" '
        f'height="{CANVAS}" viewBox="0 0 {CANVAS} {CANVAS}">',
        "  <!-- Generated by generate_app_icon.py. Edit that instead. -->",
        "  <defs>",
        '    <linearGradient id="plate" x1="0" y1="0" x2="0" y2="1">',
        f'      <stop offset="0" stop-color="{hex_colour(PLATE_TOP)}"/>',
        f'      <stop offset="1" stop-color="{hex_colour(PLATE_BOTTOM)}"/>',
        "    </linearGradient>",
        '    <filter id="shadow" x="-10%" y="-10%" width="120%" height="125%">',
        '      <feDropShadow dx="0" dy="12" stdDeviation="14" '
        'flood-color="#000000" flood-opacity="0.35"/>',
        "    </filter>",
        "  </defs>",
        f'  <rect x="{x0}" y="{y0}" width="{x1 - x0}" height="{y1 - y0}" '
        f'rx="{r}" fill="url(#plate)" filter="url(#shadow)"/>',
        f'  <circle cx="{cx}" cy="{cy}" r="{inner:g}" fill="#FFFFFF" '
        f'fill-opacity="{s["lens_fill_alpha"]}"/>',
    ]
    edge = s["particle_edge"]
    for fragment in s["fragments"]:
        for (px, py), radius, colour in fragment:
            lines.append(
                f'  <circle cx="{px:.1f}" cy="{py:.1f}" r="{radius}" '
                f'fill="{hex_colour(colour)}" stroke="{hex_colour(PARTICLE_EDGE)}" '
                f'stroke-width="{edge}"/>'
            )
            (hx, hy), hr = highlight((px, py), radius)
            lines.append(
                f'  <circle cx="{hx:.1f}" cy="{hy:.1f}" r="{hr:.1f}" '
                f'fill="{hex_colour(highlight_colour(colour))}"/>'
            )
    for (nx, ny), nr in s["neutrons"]:
        (hx, hy), hr = highlight((nx, ny), nr)
        lines += [
            f'  <circle cx="{nx:.1f}" cy="{ny:.1f}" r="{nr}" '
            f'fill="{hex_colour(NEUTRON)}"/>',
            f'  <circle cx="{hx:.1f}" cy="{hy:.1f}" r="{hr:.1f}" '
            f'fill="{hex_colour(highlight_colour(NEUTRON))}"/>',
        ]
    lines += [
        f'  <line x1="{hx0:.1f}" y1="{hy0:.1f}" x2="{hx1}" y2="{hy1}" '
        f'stroke="{hex_colour(GLASS)}" stroke-width="{hw}"/>',
        f'  <circle cx="{hx1}" cy="{hy1}" r="{hw / 2:g}" '
        f'fill="{hex_colour(GLASS)}"/>',
        f'  <circle cx="{cx}" cy="{cy}" r="{s["lens_radius"]}" fill="none" '
        f'stroke="{hex_colour(GLASS)}" stroke-width="{s["ring_width"]}"/>',
        "</svg>",
        "",
    ]
    path.write_text("\n".join(lines))


def render(size):
    """Draws the icon at size pixels square."""
    s = shapes(simple=size <= SIMPLE_MAX_SIZE)
    px = size * SUPERSAMPLE
    k = px / CANVAS
    zoom = s["zoom"]
    mid = CANVAS / 2

    def pt(p):
        return ((p[0] - mid) * zoom + mid) * k, ((p[1] - mid) * zoom + mid) * k

    def ln(v):
        return v * zoom * k

    def circle_box(centre, radius):
        x, y = pt(centre)
        return [x - ln(radius), y - ln(radius), x + ln(radius), y + ln(radius)]

    image = Image.new("RGBA", (px, px), (0, 0, 0, 0))
    x0, y0, x1, y1, r = s["plate"]
    plate_box = [*pt((x0, y0)), *pt((x1, y1))]

    mask = Image.new("L", (px, px), 0)
    ImageDraw.Draw(mask).rounded_rectangle(plate_box, radius=ln(r), fill=255)

    if s["shadow"]:
        shadow = Image.new("RGBA", (px, px), (0, 0, 0, 0))
        offset = mask.transform(
            mask.size, Image.AFFINE, (1, 0, 0, 0, 1, -ln(12))
        ).filter(ImageFilter.GaussianBlur(ln(14)))
        shadow.putalpha(offset.point(lambda a: int(a * 0.35)))
        image.alpha_composite(shadow)

    gradient = Image.new("RGBA", (px, px))
    top, bottom = plate_box[1], plate_box[3]
    draw = ImageDraw.Draw(gradient)
    for y in range(px):
        t = min(max((y - top) / (bottom - top), 0), 1)
        colour = tuple(
            round(a + (b - a) * t) for a, b in zip(PLATE_TOP, PLATE_BOTTOM)
        )
        draw.line([(0, y), (px, y)], fill=colour + (255,))
    plate = Image.new("RGBA", (px, px), (0, 0, 0, 0))
    plate.paste(gradient, mask=mask)
    image.alpha_composite(plate)

    inner = s["lens_radius"] - s["ring_width"] / 2
    if s["lens_fill_alpha"]:
        overlay = Image.new("RGBA", (px, px), (0, 0, 0, 0))
        ImageDraw.Draw(overlay).ellipse(
            circle_box(s["lens_centre"], inner),
            fill=GLASS + (round(255 * s["lens_fill_alpha"]),),
        )
        image.alpha_composite(overlay)

    draw = ImageDraw.Draw(image)
    edge = s["particle_edge"]
    for fragment in s["fragments"]:
        for centre, radius, colour in fragment:
            # The edge is centred on the outline, as an SVG stroke is.
            draw.ellipse(
                circle_box(centre, radius + edge / 2),
                fill=colour,
                outline=PARTICLE_EDGE if edge else None,
                width=round(ln(edge)),
            )
            if s["highlights"]:
                draw.ellipse(
                    circle_box(*highlight(centre, radius)),
                    fill=highlight_colour(colour),
                )
    for centre, radius in s["neutrons"]:
        draw.ellipse(circle_box(centre, radius), fill=NEUTRON)
        draw.ellipse(
            circle_box(*highlight(centre, radius)), fill=highlight_colour(NEUTRON)
        )

    handle_start, handle_end, hw = s["handle"]
    draw.line([*pt(handle_start), *pt(handle_end)], fill=GLASS, width=round(ln(hw)))
    draw.ellipse(circle_box(handle_end, hw / 2), fill=GLASS)

    draw.ellipse(
        circle_box(s["lens_centre"], s["lens_radius"] + s["ring_width"] / 2),
        outline=GLASS,
        width=round(ln(s["ring_width"])),
    )

    return image.resize((size, size), Image.LANCZOS)


def main():
    here = pathlib.Path(__file__).resolve().parent
    out = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else here / "app"
    (out / "png").mkdir(parents=True, exist_ok=True)

    write_svg(out / "fission.svg")

    sizes = sorted(set(PNG_SIZES + ICO_SIZES + ICNS_SIZES))
    images = {size: render(size) for size in sizes}

    for size in PNG_SIZES:
        images[size].save(out / "png" / f"fission-{size}.png", optimize=True)

    largest_ico = max(ICO_SIZES)
    images[largest_ico].save(
        out / "fission.ico",
        sizes=[(size, size) for size in ICO_SIZES],
        append_images=[images[size] for size in ICO_SIZES if size != largest_ico],
    )

    write_icns(out / "fission.icns", images)


def write_icns(path, images):
    if shutil.which("iconutil"):
        with tempfile.TemporaryDirectory() as tmp:
            iconset = pathlib.Path(tmp) / "fission.iconset"
            iconset.mkdir()
            for points in ICONSET_POINTS:
                name = f"icon_{points}x{points}"
                images[points].save(iconset / f"{name}.png")
                images[points * 2].save(iconset / f"{name}@2x.png")
            subprocess.run(
                ["iconutil", "-c", "icns", "-o", str(path), str(iconset)], check=True
            )
        return

    # Pillow can't write the 16 and 32 pixel images Finder's list view uses.
    print("iconutil not found, so fission.icns lacks its smallest sizes.")
    largest = max(ICNS_SIZES)
    images[largest].save(
        path, append_images=[images[size] for size in ICNS_SIZES if size != largest]
    )

if __name__ == "__main__":
    main()
