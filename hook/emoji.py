import argparse
from pathlib import Path

from PIL import Image, ImageDraw

parser = argparse.ArgumentParser()
parser.add_argument('names', type=Path)
parser.add_argument('images', type=Path)
parser.add_argument('atlas', type=Path)
parser.add_argument('header', type=Path)
args = parser.parse_args()

entries = [line.split() for line in args.names.read_text().splitlines()]
columns, cell = 12, 72
width = 1 << (columns * cell).bit_length()
height = 1 << (((len(entries) + columns - 1) // columns) * cell).bit_length()
atlas = Image.new('RGBA', (width, height))
for index, (name, code) in enumerate(entries):
    x, y = (index % columns) * cell, (index // columns) * cell
    file = args.images / f'{code}.png'
    if file.exists():
        with Image.open(file) as source:
            if source.size != (cell, cell):
                raise ValueError(f'{file} must be {cell}x{cell}')
            atlas.paste(source.convert('RGBA'), (x, y))
    else:
        draw = ImageDraw.Draw(atlas)
        draw.rounded_rectangle((x + 3, y + 3, x + 68, y + 68), radius=14, fill='#F28C18')
        draw.text((x + 36, y + 36), name[:7], anchor='mm', fill='#211c17')

mask = Image.new('L', (52, 52))
ImageDraw.Draw(mask).rounded_rectangle((0, 0, 51, 51), radius=24, fill=255)
corner = Image.new('RGBA', (13, 13), 'white')
corner.putalpha(mask.resize(corner.size, Image.Resampling.LANCZOS))
atlas.paste(corner, (width - 20, height - 20))
ImageDraw.Draw(atlas).rectangle((width - 3, height - 3, width - 1, height - 1), fill='white')

smiley_size = 32
smiley_left, smiley_top = width - 56, height - 36
face = Image.new('L', (128, 128))
draw = ImageDraw.Draw(face)
draw.ellipse((9, 9, 118, 118), outline=255, width=13)
draw.ellipse((42, 43, 54, 55), fill=255)
draw.ellipse((73, 43, 85, 55), fill=255)
draw.arc((41, 47, 86, 90), 15, 165, fill=255, width=10)
smiley = Image.new('RGBA', (smiley_size, smiley_size), 'white')
smiley.putalpha(face.resize(smiley.size, Image.Resampling.LANCZOS))
atlas.paste(smiley, (smiley_left, smiley_top))

atlas.save(args.atlas, optimize=True)
lines = '\n'.join(f'    "{name}",' for name, _ in entries)
args.header.write_text(f'constexpr int emojiColumns = {columns}, emojiCell = {cell};\n'
                       f'constexpr int atlasWidth = {width}, atlasHeight = {height};\n'
                       f'constexpr int smileyLeft = {smiley_left}, smileyTop = {smiley_top}, smileySize = {smiley_size};\n'
                       f'constexpr std::string_view emojiNames[] = {{\n{lines}\n}};\n')
