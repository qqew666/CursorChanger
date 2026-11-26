import struct
from pathlib import Path

from PIL import Image, ImageDraw

ASSETS = Path(__file__).parent / "assets"
SHAPE = [(3, 2), (4, 2), (24, 19), (24, 21), (16, 21), (20, 28),
         (19, 30), (16, 31), (14, 30), (10, 23), (5, 28), (3, 27)]


def arrow(size, fill, outline):
    scale = size * 3 / 32
    image = Image.new("RGBA", (size * 3, size * 3))
    draw = ImageDraw.Draw(image)
    points = [(round(x * scale), round(y * scale)) for x, y in SHAPE]
    draw.polygon(points, fill=fill)
    draw.line(points + points[:1], fill=outline, width=round(1.8 * scale), joint="curve")
    return image.resize((size, size), Image.Resampling.LANCZOS)


def dib(image):
    width, height = image.size
    colors = bytearray()
    mask = bytearray()
    row_size = (width + 31) // 32 * 4
    for y in range(height - 1, -1, -1):
        row = bytearray(row_size)
        for x in range(width):
            r, g, b, a = image.getpixel((x, y))
            colors.extend((b, g, r, a))
            if a == 0:
                row[x // 8] |= 0x80 >> (x % 8)
        mask.extend(row)
    header = struct.pack("<IiiHHIIiiII", 40, width, height * 2, 1, 32, 0,
                         len(colors) + len(mask), 0, 0, 0, 0)
    return header + colors + mask


def cursor_file(images, hotspot):
    directory = bytearray(struct.pack("<HHH", 0, 2, len(images)))
    data = bytearray()
    for image in images:
        width, height = image.size
        bitmap = dib(image)
        offset = 6 + 16 * len(images) + len(data)
        directory.extend(struct.pack("<BBBBHHII", width, height, 0, 0,
                                     round(hotspot[0] * width / 32), round(hotspot[1] * height / 32),
                                     len(bitmap), offset))
        data.extend(bitmap)
    return directory + data


def main():
    for name, fill, outline in (
        ("blue", "#32b8ff", "#172943"),
        ("mint", "#63f2bc", "#173c35"),
        ("dark", "#191e2c", "#ffffff"),
    ):
        images = [arrow(size, fill, outline) for size in (32, 48, 64)]
        (ASSETS / f"{name}.cur").write_bytes(cursor_file(images, (3, 2)))

    icon = Image.new("RGBA", (256, 256))
    draw = ImageDraw.Draw(icon)
    draw.rounded_rectangle((10, 10, 245, 245), radius=56, fill="#193558")
    icon.alpha_composite(arrow(171, "#5fcaff", "#edf8ff"), (55, 35))
    icon.save(ASSETS / "app.ico", sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (256, 256)])


if __name__ == "__main__":
    main()
