from math import hypot
from sys import argv

from PIL import Image

source = Image.open(argv[1]).convert("RGB")
if source.size != (1280, 1024):
    raise SystemExit("Expected 1280 × 1024 splash art")

atlas = Image.new("RGB", (1024, 512))
for box, position, arc in (
    ((282, 322, 534, 622), (0, 0), True),
    ((364, 406, 467, 538), (256, 0), False),
    ((483, 406, 566, 538), (364, 0), False),
    ((622, 412, 1010, 574), (256, 144), False),
):
    layer = source.crop(box)
    layer.putdata([
        tuple(max(0, channel - 6) for channel in rgb)
        if not arc or rgb[0] > rgb[1] + 6 else (0, 0, 0)
        for rgb in (layer.getpixel((x, y)) for y in range(layer.height) for x in range(layer.width))
    ])
    atlas.paste(layer, position)

glow = Image.new("RGB", (256, 192))
glow.putdata([
    tuple(round(level * max(0.0, 1.0 - hypot((x - 128) / 128, (y - 96) / 96)) ** 2)
          for level in (27, 13, 4))
    for y in range(192) for x in range(256)
])
atlas.paste(glow, (0, 312))
atlas.save(argv[2], optimize=True)
