"""Build the HTTP body in Flash; the browser decompresses it."""
import gzip
import sys
from pathlib import Path

src, dest = map(Path, sys.argv[1:])
raw = src.read_bytes()
with dest.open("wb") as out:
    with gzip.GzipFile(filename="", mode="wb", fileobj=out, compresslevel=9, mtime=0) as gz:
        gz.write(raw)
if gzip.decompress(dest.read_bytes()) != raw:
    raise RuntimeError("Web resource failed round-trip validation")
