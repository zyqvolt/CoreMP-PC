from base64 import b64encode
from pathlib import Path
from sys import argv

web = Path(__file__).parent
root = web.parent
output = Path(argv[1])
version = (root / "VERSION").read_text().strip()
parts = version.split(".")
if len(parts) != 3 or any(not part.isdecimal() or int(part) > 65535 for part in parts):
    raise SystemExit("VERSION must have three numeric components")

html = (web / "index.html").read_text()
for marker, value in {
    "@STYLE@": (web / "app.css").read_text(),
    "@SCRIPT@": (web / "app.js").read_text(),
    "@BRAND_DARK@": "data:image/png;base64," + b64encode((root / "resources/brand-dark.png").read_bytes()).decode(),
    "@BRAND_LIGHT@": "data:image/png;base64," + b64encode((root / "resources/brand-light.png").read_bytes()).decode(),
    "@VERSION@": version,
}.items():
    html = html.replace(marker, value)
output.joinpath("ui.html").write_text(html)
output.joinpath("version.h").write_text(f'#define COREMP_VERSION "{version}"\n#define COREMP_FILE_VERSION {",".join(parts)},0\n')
output.joinpath("version.nsh").write_text(f'!define COREMP_VERSION "{version}"\n')
