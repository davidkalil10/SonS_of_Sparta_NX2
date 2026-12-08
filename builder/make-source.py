#!/usr/bin/env python3
"""builder/make-source.py: the source package for the build in build/runner: every file of this tree
except build output, as build/release/bloodborne-ounce-source-LABEL.tar.gz. It stops on anything that
looks game-derived or private. BB_PRIVATE_WORDS may name a file of words (names, addresses), one a
line, that must never be published."""
import os
import re
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SKIP = {'build', '.git', '__pycache__', '.DS_Store'}
HOME = str(Path.home()).encode()
PRIVATE = [re.compile(rb'(trophy_key|online_token|device_code)\s*=\s*[0-9A-Za-z+/_-]{12,}')]
if os.environ.get('BB_PRIVATE_WORDS'):
    words = Path(os.environ['BB_PRIVATE_WORDS']).read_text().splitlines()
    PRIVATE += [re.compile(re.escape(w.strip().encode()), re.I) for w in words if w.strip()]


def files():
    for dirpath, dirnames, filenames in os.walk(ROOT):
        dirnames[:] = sorted(d for d in dirnames if d not in SKIP)
        for name in sorted(filenames):
            if name not in SKIP:
                yield Path(dirpath) / name


def main():
    label = (ROOT / 'build/runner/bloodborne-ounce.nacp').read_bytes()[0x3060:0x3070].split(b'\0')[0].decode()
    if not re.fullmatch(r'\d+\.\d+\.\d+', label):
        sys.exit(f'build/runner has version {label!r}: build with BB_LABEL=X.Y.Z first')
    name = f'bloodborne-ounce-source-{label}'
    tgz = ROOT / 'build/release' / f'{name}.tar.gz'
    if tgz.exists():
        sys.exit(f'{tgz} exists: remove it first')

    problems = []
    all_files = list(files())
    for f in all_files:
        rel = f.relative_to(ROOT)
        low = f.name.lower()
        if low.startswith('eboot') or f.suffix in ('.elf', '.self', '.sprx', '.nro', '.o', '.bin'):
            problems.append(f'{rel}: a binary that may hold game code')
            continue
        data = f.read_bytes()
        if (f.suffix == '.a' and 'bbrecomp' in low) or len(re.findall(rb'\bf_[0-9a-f]{6,}\b', data)) > 200:
            problems.append(f'{rel}: looks like recompiled game code')
        if HOME in data:
            problems.append(f'{rel}: a local path')
        if any(p.search(data) for p in PRIVATE):
            problems.append(f'{rel}: a private value')
    if problems:
        sys.exit('not packaged:\n  ' + '\n  '.join(problems))

    tgz.parent.mkdir(parents=True, exist_ok=True)
    with tarfile.open(tgz, 'w:gz') as t:
        for f in all_files:
            t.add(f, arcname=f'{name}/{f.relative_to(ROOT)}', recursive=False)
    size = sum(f.stat().st_size for f in all_files)
    print(f'{tgz.name}: {len(all_files)} files, {size / 1e6:.0f} MB, {tgz.stat().st_size / 1e6:.0f} MB packed')


if __name__ == '__main__':
    main()
