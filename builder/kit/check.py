#!/usr/bin/env python3
"""check.py MANIFEST DIR: files in DIR against MANIFEST's sha256 lines; prints the ones that differ.
check.py --file PATH: the sha256 of PATH."""
import hashlib
import sys
from pathlib import Path


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def main():
    if sys.argv[1] == '--file':
        print(sha256(sys.argv[2]))
        return 0
    manifest, folder = Path(sys.argv[1]), Path(sys.argv[2])
    want = dict(line.split()[::-1] for line in manifest.read_text().splitlines() if line.strip())
    have = {p.name for p in folder.iterdir() if p.is_file() and p.suffix == Path(next(iter(want))).suffix}
    bad = sorted(n for n in want if n not in have or sha256(folder / n) != want[n])
    extra = sorted(have - set(want))
    for n in bad:
        print(f'differs: {n}')
    for n in extra:
        print(f'not expected: {n}')
    return 1 if bad or extra else 0


if __name__ == '__main__':
    sys.exit(main())
