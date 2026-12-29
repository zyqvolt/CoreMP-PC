from pathlib import Path
from sys import argv

from PIL import Image

root = Path(__file__).parent
output = Path(argv[1])

for theme, name, size, width, color in (
    ("dark", "welcome", (164, 314), 144, "#262626"),
    ("light", "header", (150, 57), 121, "#FFFFFF"),
):
    page = Image.new("RGB", size, color)
    logo = Image.open(root / f"brand-{theme}.png").convert("RGBA")
    logo = logo.resize((width, round(logo.height * width / logo.width)), Image.Resampling.LANCZOS)
    page.paste(logo, ((page.width - logo.width) // 2, (page.height - logo.height) // 2), logo)
    page.save(output / f"installer-{name}.bmp")
