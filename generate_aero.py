import math
import struct

from PIL import Image, ImageColor, ImageDraw, ImageFilter

from generate_assets import ASSETS, cursor_file

SCALE = 5
CANVAS = (32 * SCALE, 32 * SCALE)
SIZES = (32, 48, 64)
ARROW = [(3, 2), (21, 16), (13, 17), (17, 25), (13.5, 27),
         (9.5, 19), (4, 24)]
RESIZE = [(3, 16), (10, 9), (10, 13), (22, 13), (22, 9), (29, 16),
          (22, 23), (22, 19), (10, 19), (10, 23)]
PALETTES = {
    "blue": ("#dcfbff", "#83e1ff", "#52ccf8", "#168ad4", "#32b8ee", "#9bfcff"),
    "lime": ("#faffed", "#e0fa9d", "#bcea4a", "#53b343", "#82d953", "#dcff98"),
    "coral": ("#fff9e8", "#ffd3a8", "#ff927c", "#df514b", "#ff745f", "#ffd4b8"),
}
STOPS = (0, .27, .45, .49, .76, 1)


def point(coords):
    return tuple(round(value * SCALE) for value in coords)


def mask():
    return Image.new("L", CANVAS)


def polygon(surface, points):
    ImageDraw.Draw(surface).polygon([point(p) for p in points], fill=255)


def ellipse(surface, box, fill=255):
    ImageDraw.Draw(surface).ellipse(point(box), fill=fill)


def rectangle(surface, box, radius):
    ImageDraw.Draw(surface).rounded_rectangle(point(box), radius=round(radius * SCALE), fill=255)


def line(surface, points, width, color=255):
    draw = ImageDraw.Draw(surface)
    pixels = [point(p) for p in points]
    size = round(width * SCALE)
    draw.line(pixels, fill=color, width=size, joint="curve")
    radius = size // 2
    for x, y in (pixels[0], pixels[-1]):
        draw.ellipse((x - radius, y - radius, x + radius, y + radius), fill=color)


def gradient(top, bottom, palette):
    colors = [ImageColor.getrgb(color) for color in PALETTES[palette]]
    layer = Image.new("RGB", CANVAS)
    draw = ImageDraw.Draw(layer)
    stop = 0
    for row in range(layer.height):
        value = max(0, min(1, (row - top) / max(1, bottom - top - 1)))
        while stop < len(STOPS) - 2 and value > STOPS[stop + 1]:
            stop += 1
        amount = (value - STOPS[stop]) / (STOPS[stop + 1] - STOPS[stop])
        color = tuple(round(a + (b - a) * amount) for a, b in zip(colors[stop], colors[stop + 1]))
        draw.line((0, row, layer.width - 1, row), fill=color)
    return layer.convert("RGBA")


def glass(canvas, surface, palette="blue"):
    bounds = surface.getbbox()
    outline = surface.filter(ImageFilter.MaxFilter(2 * SCALE + 1))
    shadow = Image.new("RGBA", CANVAS, "#05273a")
    shadow.putalpha(outline.filter(ImageFilter.GaussianBlur(.65 * SCALE)).point(lambda p: p // 2))
    canvas.alpha_composite(shadow)
    edge = Image.new("RGBA", CANVAS, "#164562")
    edge.putalpha(outline)
    canvas.alpha_composite(edge)
    rim = Image.new("RGBA", CANVAS, "#ebfbff")
    rim.putalpha(surface)
    canvas.alpha_composite(rim)
    color = gradient(bounds[1], bounds[3], palette)
    color.putalpha(surface.filter(ImageFilter.MinFilter(5)))
    canvas.alpha_composite(color)


def arrow_badge(canvas):
    surface = mask()
    polygon(surface, [(3 + (x - 3) * .81, 2 + (y - 2) * .89) for x, y in ARROW])
    glass(canvas, surface)


def person(canvas, center=None):
    if center:
        x, y = center
        head = (x - 1.25, y - 3.2, x + 1.25, y - .7)
        body = (x - 2.55, y, x + 2.55, y + 2.55)
        draw = ImageDraw.Draw(canvas)
        draw.ellipse(point(head), fill="#f5ffff")
        draw.rounded_rectangle(point(body), radius=SCALE, fill="#f5ffff")
        return
    arrow_badge(canvas)
    surface = mask()
    ellipse(surface, (18.5, 5, 30, 16.5))
    glass(canvas, surface, "lime")
    person(canvas, (24.25, 10.75))


def help_badge(canvas):
    arrow_badge(canvas)
    surface = mask()
    ellipse(surface, (18.5, 5, 30, 16.5))
    glass(canvas, surface, "lime")
    draw = ImageDraw.Draw(canvas)
    draw.arc(point((21.85, 7, 26.65, 11.7)), 191, 382, fill="#1d4d61", width=round(SCALE))
    line(canvas, [(26.25, 10.4), (24.25, 12.1)], .96, "#1d4d61")
    draw.ellipse(point((23.65, 13.1, 24.9, 14.35)), fill="#1d4d61")


def ring(canvas, center, radius, phase):
    x, y = center
    surface = mask()
    ellipse(surface, (x - radius, y - radius, x + radius, y + radius))
    inside = radius * .59
    ellipse(surface, (x - inside, y - inside, x + inside, y + inside), 0)
    glass(canvas, surface)
    draw = ImageDraw.Draw(canvas)
    shine = radius * .81
    box = point((x - shine, y - shine, x + shine, y + shine))
    draw.arc(box, phase, phase + 88, fill="#dfff83", width=round(radius * .26 * SCALE))
    lead = math.radians(phase + 75)
    px, py = x + shine * math.cos(lead), y + shine * math.sin(lead)
    dot = max(.85, radius * .16)
    draw.ellipse(point((px - dot, py - dot, px + dot, py + dot)), fill="#fbfff5")


def rotated(points, degrees):
    angle = math.radians(degrees)
    cos, sin = math.cos(angle), math.sin(angle)
    return [(16 + cos * (x - 16) - sin * (y - 16),
             16 + sin * (x - 16) + cos * (y - 16)) for x, y in points]


def draw_cursor(role, phase=0):
    canvas = Image.new("RGBA", CANVAS)
    surface = mask()
    palette = "blue"
    if role == "Arrow":
        polygon(surface, ARROW)
    elif role == "Help":
        help_badge(canvas)
        return canvas
    elif role == "AppStarting":
        arrow_badge(canvas)
        ring(canvas, (24, 11), 6, phase)
        return canvas
    elif role == "Wait":
        ring(canvas, (16, 16), 10.2, phase)
        return canvas
    elif role == "Crosshair":
        for points in ([(16, 4), (16, 12)], [(16, 20), (16, 28)],
                       [(4, 16), (12, 16)], [(20, 16), (28, 16)]):
            line(surface, points, 2.7)
    elif role == "IBeam":
        rectangle(surface, (14.25, 6, 17.75, 26), 1)
        rectangle(surface, (9, 4, 23, 7.4), 1.65)
        rectangle(surface, (9, 24.6, 23, 28), 1.65)
    elif role == "NWPen":
        polygon(surface, [(5, 26), (8, 17), (21, 4), (25.5, 4.5),
                          (27.5, 8.4), (14, 22.4)])
        palette = "lime"
    elif role == "No":
        ellipse(surface, (5, 5, 27, 27))
        ellipse(surface, (9.5, 9.5, 22.5, 22.5), 0)
        line(surface, [(9, 9), (23, 23)], 4)
        palette = "coral"
    elif role.startswith("Size"):
        angles = {
            "SizeNS": (90,), "SizeWE": (0,), "SizeNWSE": (45,),
            "SizeNESW": (-45,),
        }
        if role == "SizeAll":
            polygon(surface, [(16, 2), (22, 8), (19, 8), (19, 13), (24, 13), (24, 10),
                              (30, 16), (24, 22), (24, 19), (19, 19), (19, 24), (22, 24),
                              (16, 30), (10, 24), (13, 24), (13, 19), (8, 19), (8, 22),
                              (2, 16), (8, 10), (8, 13), (13, 13), (13, 8), (10, 8)])
            palette = "lime"
        else:
            polygon(surface, rotated(RESIZE, angles[role][0]))
    elif role == "UpArrow":
        polygon(surface, [(16, 3), (26, 15), (21, 15), (21, 27),
                          (11, 27), (11, 15), (6, 15)])
    elif role == "Hand":
        polygon(surface, [(8, 14), (11, 18), (11, 6), (12, 4), (14, 4), (15, 6),
                          (15, 12), (18, 11), (20, 13), (22, 12), (25, 14), (26, 18),
                          (25, 23), (22, 28), (13, 28), (10, 24), (5.5, 18),
                          (5.5, 15), (7, 14)])
    elif role == "Pin":
        ellipse(surface, (7, 3, 25, 21))
        polygon(surface, [(7.4, 15), (16, 29), (24.6, 15)])
        ellipse(surface, (12.5, 8.5, 19.5, 15.5), 0)
        palette = "lime"
    elif role == "Person":
        person(canvas)
        return canvas
    else:
        raise ValueError(role)
    glass(canvas, surface, palette)
    return canvas


def chunk(kind, data):
    return kind + struct.pack("<I", len(data)) + data + b"\0" * (len(data) % 2)


def animated_cursor(role, hotspot):
    images = [draw_cursor(role, phase) for phase in range(0, 360, 45)]
    frames = [cursor_file([image.resize((32, 32), Image.Resampling.LANCZOS)], hotspot)
              for image in images]
    count = len(frames)
    header = struct.pack("<9I", 36, count, count, 0, 0, 0, 0, 6, 1)
    return chunk(b"RIFF", b"ACON" + chunk(b"anih", header)
                 + chunk(b"LIST", b"fram" + b"".join(chunk(b"icon", frame) for frame in frames)))


def main():
    roles = {
        "Arrow": (3, 2), "Help": (3, 2), "AppStarting": (3, 2), "Wait": (16, 16),
        "Crosshair": (16, 16), "IBeam": (16, 16), "NWPen": (5, 26), "No": (16, 16),
        "SizeNS": (16, 16), "SizeWE": (16, 16), "SizeNWSE": (16, 16), "SizeNESW": (16, 16),
        "SizeAll": (16, 16), "UpArrow": (16, 3), "Hand": (13, 4), "Pin": (16, 29),
        "Person": (3, 2),
    }
    directory = ASSETS / "frutiger-aero"
    directory.mkdir(exist_ok=True)
    for role, hotspot in roles.items():
        if role in {"AppStarting", "Wait"}:
            (directory / f"{role}.ani").write_bytes(animated_cursor(role, hotspot))
        else:
            canvas = draw_cursor(role)
            images = [canvas.resize((size, size), Image.Resampling.LANCZOS) for size in SIZES]
            (directory / f"{role}.cur").write_bytes(cursor_file(images, hotspot))


if __name__ == "__main__":
    main()
