#!/usr/bin/env python3
"""builder/make-kit.py: the player build kit for the build in build/runner (run it right after
build.sh). Writes build/release/bloodborne-ounce-builder-LABEL/ and its .tar.gz.

The kit holds no game files: players run its build-nro.sh on their own copy of the game, which makes
the game library and the icon on their machine and links them with the prebuilt parts here."""
import hashlib
import os
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SDK = Path(os.environ['DEVKITPRO']).resolve()
BIN = SDK / 'devkitA64/bin'
R = ROOT / 'recomp/bloodborne-recomp'
LISTS = ROOT / 'recomp/lists'
BUILD = ROOT / 'build/runner'
LINK_TXT = BUILD / 'CMakeFiles/bloodborne-ounce.dir/link.txt'
PASSES = ['vector-types', 'vector-halves', 'vector-pack', 'stack-frames', 'inline-stores',
          'indirect-calls', 'import-calls', 'relax-loads', 'job-wait', 'abi-scratch']
RECOMP_TOOLS = ['ps4elf.py', 'pointers.py', 'imports.py', 'import_names.inc', 'scan.c', 'bbrecomp.c']


def recomp_inputs(lib):
    """What the linked game library was made from: recomp/build-library.sh's build/recomp, or a
    builder kit's work folder."""
    if lib.parent == (ROOT / 'build/recomp').resolve():
        return {'gen': lib.parent / 'gen', 'eboot': lib.parent / 'game/eboot.elf', 'list': LISTS / 'functions.txt',
                'stores': LISTS / 'hot-stores.txt', 'loads': LISTS / 'hot-loads.txt'}
    kit = lib.parent.parent
    if lib.parent.name == 'work' and (lib.parent / 'gen').is_dir() and (kit / 'data/functions.txt').is_file():
        return {'gen': lib.parent / 'gen', 'eboot': lib.parent / 'game/eboot.elf', 'list': kit / 'data/functions.txt',
                'stores': kit / 'data/hot-stores.txt', 'loads': kit / 'data/hot-loads.txt'}
    sys.exit(f'{lib}: not made by recomp/build-library.sh or a builder kit')


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def ar_members(path):
    data = Path(path).read_bytes()
    assert data[:8] == b'!<arch>\n', path
    pos, names, out = 8, b'', []
    while pos + 60 <= len(data):
        head = data[pos:pos + 60]
        name, size = head[:16].decode().strip(), int(head[48:58])
        body = data[pos + 60:pos + 60 + size]
        if name == '//':
            names = body
        elif name.startswith('/') and name[1:].isdigit():
            start = int(name[1:])
            out.append((names[start:names.index(b'/\n', start)].decode(), body))
        elif name not in ('/', '/SYM64/'):
            out.append((name.rstrip('/'), body))
        pos += 60 + size + (size & 1)
    return out


def nacp_version(path):
    return Path(path).read_bytes()[0x3060:0x3070].split(b'\0')[0].decode()


def main():
    label = nacp_version(BUILD / 'bloodborne-ounce.nacp')
    if not re.fullmatch(r'r\d+|\d+\.\d+\.\d+', label):
        sys.exit(f'build/runner has version {label!r}: build with BB_LABEL=X.Y.Z first')
    name = f'bloodborne-ounce-builder-{label}'
    out = ROOT / 'build/release' / name
    if out.exists():
        sys.exit(f'{out} exists: remove it first')
    kit_src = ROOT / 'builder/kit'

    args = shlex.split(LINK_TXT.read_text())
    driver = args.pop(0)
    assert driver.endswith('aarch64-none-elf-g++'), driver
    sdk_dirs = []
    lib_dir = out / 'link/lib'
    obj_dir = out / 'link/obj'
    lib_dir.mkdir(parents=True)
    obj_dir.mkdir(parents=True)
    copied = {}
    recomp = None
    link = []
    nobj = 0

    def ship_lib(src):
        src = src.resolve()
        dst = lib_dir / src.name
        if src.name in copied:
            if copied[src.name] != src:
                sys.exit(f'two libraries named {src.name}: {copied[src.name]} and {src}')
        else:
            shutil.copyfile(src, dst)
            copied[src.name] = src
        return f'@KIT@/link/lib/{src.name}'

    i = 0
    while i < len(args):
        a = args[i]
        if a == '-o':
            assert args[i + 1] == 'bloodborne-ounce.elf'
            link += ['-o', '@OUT@']
            i += 2
            continue
        if a.startswith('-L'):
            d = Path(a[2:]).resolve()
            if not any(str(d).startswith(str((SDK / x).resolve())) for x in ('portlibs', 'libounce')):
                sys.exit(f'library folder outside the SDK: {a}')
            sdk_dirs.append(d)
            if '-L@KIT@/link/lib' not in link:
                link.append('-L@KIT@/link/lib')
        elif a.startswith('-specs='):
            link.append('-specs=@KIT@/link/switch.specs')
        elif not a.startswith('-') and a.endswith(('.o', '.a')):
            p = Path(a) if Path(a).is_absolute() else BUILD / a
            if 'bbrecomp' in p.name:
                recomp = p.resolve()
                link.append('@RECOMP@')
            elif a.startswith('CMakeFiles/'):
                nobj += 1
                dst = obj_dir / f'{nobj:03d}-{p.name}'
                shutil.copyfile(p, dst)
                link.append(f'@KIT@/link/obj/{dst.name}')
            else:
                link.append(ship_lib(p))
        else:
            if '/' in a and not a.startswith('-Wl,--wrap'):
                sys.exit(f'unexpected path in the link command: {a}')
            link.append(a)
        i += 1
    if recomp is None:
        sys.exit('the link command has no game library')

    # -l libraries the SDK folders provide (libnx.a is a script naming libounce.a).
    for a in args:
        if not a.startswith('-l'):
            continue
        for d in sdk_dirs:
            f = d / f'lib{a[2:]}.a'
            if f.exists():
                ship_lib(f)
                head = f.read_bytes()[:256]
                for inner in re.findall(rb'INPUT\(([^)]*)\)', head):
                    for n in inner.decode().split():
                        ship_lib(d / n)
                break

    for f in sorted(lib_dir.iterdir()) + sorted(obj_dir.iterdir()):
        if f.read_bytes()[:6] == b'INPUT(':
            continue
        subprocess.run([str(BIN / 'aarch64-none-elf-strip'), '--strip-debug', str(f)], check=True)
        syms = subprocess.run([str(BIN / 'aarch64-none-elf-nm'), '--defined-only', str(f)], check=True,
                              capture_output=True, text=True).stdout
        if re.search(r' (f_[0-9a-f]{5,}|bb_recomp_init)$', syms, re.M):
            sys.exit(f'{f.name} defines recompiled game functions: it must not go in the kit')

    specs = (SDK / 'libounce/switch.specs').read_text()
    specs = specs.replace('%:getenv(DEVKITPRO /libounce/switch.ld)', 'switch.ld')
    assert 'getenv' not in specs
    (out / 'link/switch.specs').write_text(specs)
    shutil.copyfile(SDK / 'libounce/switch.ld', out / 'link/switch.ld')
    (out / 'link/args.txt').write_text(''.join(x + '\n' for x in link))

    nro = out / 'nro'
    nro.mkdir()
    shutil.copyfile(BUILD / 'bloodborne-ounce.nacp', nro / 'bloodborne.nacp')
    shutil.copytree(BUILD / 'romfs', nro / 'romfs')

    tools = out / 'tools'
    (tools / 'recomp').mkdir(parents=True)
    for t in RECOMP_TOOLS:
        shutil.copyfile(R / 'tools/recomp' / t, tools / 'recomp' / t)
    (tools / 'passes').mkdir()
    for p in PASSES:
        shutil.copyfile(ROOT / 'recomp/passes' / f'{p}.py', tools / 'passes' / f'{p}.py')
    shutil.copytree(ROOT / 'runner/bbcpu/src', tools / 'bbcpu')
    z = ROOT / 'third_party/zydis'
    for sub in ('include', 'src', 'LICENSE', 'dependencies/zycore/include', 'dependencies/zycore/src',
                'dependencies/zycore/LICENSE'):
        dst = tools / 'zydis' / sub
        dst.parent.mkdir(parents=True, exist_ok=True)
        if (z / sub).is_dir():
            shutil.copytree(z / sub, dst)
        else:
            shutil.copyfile(z / sub, dst)

    r = recomp_inputs(recomp)
    data = out / 'data'
    data.mkdir()
    shutil.copyfile(r['list'], data / 'functions.txt')
    shutil.copyfile(r['stores'], data / 'hot-stores.txt')
    shutil.copyfile(r['loads'], data / 'hot-loads.txt')
    shutil.copyfile(LISTS / 'frame-sites.txt', data / 'frame-sites.txt')
    shutil.copyfile(R / 'annotations/functions.tsv', data / 'annotations.tsv')
    gen = sorted(r['gen'].glob('recomp*.c'))
    (data / 'gen.sha256').write_text(''.join(f'{sha256(f)}  {f.name}\n' for f in gen))
    lib = recomp
    members = ar_members(lib)
    (data / 'obj.sha256').write_text(''.join(f'{hashlib.sha256(b).hexdigest()}  {n}\n' for n, b in members))
    if len(members) != len(gen):
        sys.exit(f'{lib.name} has {len(members)} objects for {len(gen)} C files')

    # The kit's own link, as build-nro.sh does it, must give the build's code: only the build ID
    # differs, since it hashes the debug info the kit's parts no longer have.
    check = ROOT / 'build/release' / f'{label}-check'
    check.mkdir()
    shutil.copyfile(out / 'link/switch.ld', check / 'switch.ld')
    sub = {'@KIT@': str(out), '@RECOMP@': str(lib), '@OUT@': 'bloodborne-ounce.elf'}
    cmd = [str(BIN / 'aarch64-none-elf-g++')] + [re.sub('@[A-Z]+@', lambda m: sub[m.group()], a) for a in link]
    env = {k: v for k, v in os.environ.items() if k != 'DEVKITPRO'}
    subprocess.run(cmd, cwd=check, env=env, check=True)
    bare = {}
    for key, elf in (('build', BUILD / 'bloodborne-ounce.elf'), ('kit', check / 'bloodborne-ounce.elf')):
        nro = check / f'{key}.nro'
        subprocess.run([str(SDK / 'tools/bin/elf2nro'), str(elf), str(nro)], check=True, stdout=subprocess.DEVNULL)
        bare[key] = nro
    masked = []
    for nro in bare.values():
        b = nro.read_bytes()
        masked.append(b.replace(b[0x40:0x54], bytes(20)))
    if masked[0] != masked[1]:
        sys.exit(f'the kit links to other code than runner/build (see {check})')
    gcc = subprocess.run([str(BIN / 'aarch64-none-elf-gcc'), '-dumpversion'], check=True,
                         capture_output=True, text=True).stdout.strip()
    (data / 'expected.txt').write_text(
        f'label {label}\n'
        f'eboot_elf {sha256(r["eboot"])}\n'
        f'gcc {gcc}\n'
        f'code {sha256(bare["kit"])}\n')
    shutil.rmtree(check)

    lic = out / 'licenses'
    lic.mkdir()
    for src, dst in [
        (ROOT / 'LICENSE', 'GPL-3.0.txt'),
        (R / 'LICENSE', 'bloodborne-recomp-GPL-2.0.txt'),
        (ROOT / 'runner/bbcpu/LICENSE', 'bbcpu-GPL-2.0.txt'),
        (ROOT / 'renderer/shadps4/LICENSE', 'shadps4-GPL-2.0.txt'),
        (ROOT / 'runner/LICENSE', 'runner-MIT.txt'),
        (z / 'LICENSE', 'zydis-MIT.txt'),
        (z / 'dependencies/zycore/LICENSE', 'zycore-MIT.txt'),
        (ROOT / 'third_party/SDL3/LICENSE.txt', 'SDL3-zlib.txt'),
        (ROOT / 'third_party/nlohmann-json/LICENSE.MIT', 'nlohmann-json-MIT.txt'),
        (SDK / 'libounce/licenses/libnx-ISC.txt', 'libnx-ISC.txt'),
        (SDK / 'libounce/licenses/libounce-ISC.txt', 'libounce-ISC.txt'),
        (SDK / 'libounce/licenses/mimalloc-MIT.txt', 'mimalloc-MIT.txt'),
        (SDK / 'portlibs/switch2/share/licenses/kaihen/kaihen-ISC.txt', 'kaihen-ISC.txt'),
        (SDK / 'portlibs/switch2/share/licenses/ouncevk/mesa-license.rst', 'ouncevk-mesa.rst'),
        (SDK / 'portlibs/switch2/share/licenses/ouncevk/zlib-license.txt', 'ouncevk-zlib.txt'),
    ]:
        shutil.copyfile(src, lic / dst)
    for f in (ROOT / 'runner/release/licenses').iterdir():
        shutil.copyfile(f, lic / f.name)

    for t in ('build-nro.sh', 'tools/check.py'):
        text = (kit_src / Path(t).name).read_text().replace('@LABEL@', label)
        (out / t).write_text(text)
    (out / 'build-nro.sh').chmod(0o755)

    home = str(Path.home()).encode()
    local = [str(f.relative_to(out)) for f in out.rglob('*') if f.is_file() and home in f.read_bytes()]
    if local:
        shutil.rmtree(out)
        sys.exit('a local path in ' + ', '.join(local[:5]) + ': rebuild those parts with -ffile-prefix-map')

    tgz = out.parent / f'{name}.tar.gz'
    with tarfile.open(tgz, 'w:gz') as t:
        t.add(out, arcname=name)
    size = sum(f.stat().st_size for f in out.rglob('*') if f.is_file())
    print(f'{name}: {size / 1e6:.0f} MB, {tgz.stat().st_size / 1e6:.0f} MB packed; '
          f'{nobj} objects, {len(copied)} libraries, game library from {recomp.name}')


if __name__ == '__main__':
    main()
