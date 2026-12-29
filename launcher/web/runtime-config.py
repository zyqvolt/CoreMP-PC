from json import dumps
from os import environ
from pathlib import Path
from re import fullmatch
from sys import argv

digest, destination = argv[1:]
if digest and not fullmatch("[0-9a-fA-F]{64}", digest):
    raise SystemExit("WEBVIEW109_SHA256 must be a verified SHA-256 digest")
manifest = environ.get("CLIENT_MANIFEST_URL", "")
if manifest and (not manifest.lower().startswith("https://") or
                 len(manifest) > 2048 or any(not 33 <= ord(c) <= 126 for c in manifest)):
    raise SystemExit("CLIENT_MANIFEST_URL must be an HTTPS URL")
target = Path(destination)
output = f'#define COREMP_WEBVIEW109_SHA256 "{digest.lower()}"\n'
output += f'#define COREMP_CLIENT_MANIFEST_URL L{dumps(manifest)}\n'
if not target.exists() or target.read_text() != output:
    target.write_text(output)
