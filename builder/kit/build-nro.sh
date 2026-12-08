#!/usr/bin/env bash
# bloodborne-ounce @LABEL@: makes bloodborne-ounce.nro from your own copy of Bloodborne.
#   bash build-nro.sh GAME [OUTPUT.nro]
# GAME is your game folder at version 1.09 (with eboot.bin and sce_sys/icon0.png), or that
# eboot.bin. The project README has the details.
set -euo pipefail

KIT=$(cd -- "$(dirname -- "$0")" && pwd)
LABEL=@LABEL@
WORK=$KIT/work
LOGS=$WORK/logs
JOBS=${JOBS:-}
for v in $(compgen -e); do
    if [[ $v == BB* ]]; then unset "$v"; fi
done

say() { printf '%s\n' "$*"; }
warn() { printf 'warning: %s\n' "$*" >&2; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }
expected() { sed -n "s/^$1 //p" "$KIT/data/expected.txt"; }
run() {
    local name=$1
    shift
    if ! "$@" > "$LOGS/$name.log" 2>&1; then
        tail -n 20 "$LOGS/$name.log" >&2
        die "$name failed (log: $LOGS/$name.log)"
    fi
}

if [[ $# -lt 1 || $# -gt 2 ]]; then
    sed -n '3,5p' "$0" | sed 's/^# \{0,1\}//'
    exit 1
fi
GAME=$1
OUT=${2:-$KIT/bloodborne-ounce.nro}
if [[ -d $GAME ]]; then
    EBOOT=$GAME/eboot.bin
    ICON0=$GAME/sce_sys/icon0.png
else
    EBOOT=$GAME
    ICON0=$(dirname -- "$GAME")/sce_sys/icon0.png
fi
[[ -f $EBOOT ]] || die "no eboot.bin at $EBOOT"

DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
A64=$DEVKITPRO/devkitA64/bin
GCC=$A64/aarch64-none-elf-gcc
GXX=$A64/aarch64-none-elf-g++
AR=$A64/aarch64-none-elf-ar
ELF2NRO=$DEVKITPRO/tools/bin/elf2nro
[[ -x $GCC && -x $GXX && -x $AR ]] || die "no devkitA64 in $DEVKITPRO: install devkitPro's devkitA64, or set DEVKITPRO"
[[ -x $ELF2NRO ]] || die "no elf2nro in $DEVKITPRO/tools/bin: install devkitPro's switch-tools"
CC=${CC:-$(command -v clang || command -v cc || true)}
[[ -n $CC ]] || die "no C compiler: install clang (on a Mac: xcode-select --install)"
HOSTAR=$(command -v ar || true)
[[ -n $HOSTAR ]] || die "no ar: install binutils (on a Mac: xcode-select --install)"
PY=$(command -v python3 || true)
[[ -n $PY ]] || die "no python3"
"$PY" -c 'import sys; sys.exit(sys.version_info < (3, 9))' || die "python3 is older than 3.9"

gcc_version=$("$GCC" -dumpversion)
same_gcc=1
if [[ $gcc_version != "$(expected gcc)" ]]; then
    same_gcc=0
    warn "devkitA64 has GCC $gcc_version; $LABEL was tested with GCC $(expected gcc). The build should still work, but its code will differ from the tested build."
fi

if [[ -z $JOBS ]]; then
    case $(uname -s) in
    Darwin)
        cores=$(sysctl -n hw.ncpu)
        mem=$(( $(sysctl -n hw.memsize) / 1073741824 ))
        ;;
    *)
        cores=$(nproc)
        mem=$(( $(awk '/^MemTotal:/ {print $2}' /proc/meminfo) / 1048576 ))
        ;;
    esac
    JOBS=$(( mem / 2 ))
    (( JOBS <= cores )) || JOBS=$cores
    (( JOBS >= 1 )) || JOBS=1
fi
syslibs=()
[[ $(uname -s) == Darwin ]] || syslibs=(-lm -lpthread)

mkdir -p "$LOGS"
start=$(date +%s)

# 1. The recompiler and its x86 decoder (Zydis), built for this machine.
HOST=$WORK/host
host_stamp="$LABEL $("$CC" --version | head -n 1)"
if [[ ! -x $HOST/bbrecomp || ! -x $HOST/scan || $(cat "$HOST/stamp" 2>/dev/null) != "$host_stamp" ]]; then
    say "1/6 Building the recompiler"
    T=$KIT/tools
    Z=$T/zydis
    inc=(-I"$Z/include" -I"$Z/dependencies/zycore/include" -I"$Z/src" -I"$T/bbcpu" -DZYDIS_STATIC_BUILD -DZYCORE_STATIC_BUILD)
    mkdir -p "$HOST/zydis" "$HOST/bbcpu"
    build_host() {
        local f o
        for f in "$Z"/src/*.c; do
            o=$HOST/zydis/zydis-$(basename "${f%.c}").o
            "$CC" -O2 -w -std=gnu11 "${inc[@]}" -c "$f" -o "$o"
        done
        for f in "$Z"/dependencies/zycore/src/*.c "$Z"/dependencies/zycore/src/API/*.c; do
            o=$HOST/zydis/zycore-$(basename "${f%.c}").o
            "$CC" -O2 -w -std=gnu11 "${inc[@]}" -c "$f" -o "$o"
        done
        rm -f "$HOST/libzydis.a" "$HOST/libbbcpu.a"
        "$HOSTAR" rcs "$HOST/libzydis.a" "$HOST"/zydis/*.o
        for f in "$T"/bbcpu/cpu/*.c "$T"/bbcpu/cpu/hostcall.S; do
            [[ $(basename "$f") != store_stubs.c ]] || continue
            o=$HOST/bbcpu/$(basename "$f").o
            "$CC" -O2 -w -std=gnu11 "${inc[@]}" -c "$f" -o "$o"
        done
        "$HOSTAR" rcs "$HOST/libbbcpu.a" "$HOST"/bbcpu/*.o
        printf 'void bbcpu_fatal_leave(void) {}\n' > "$HOST/stubs.c"
        "$CC" -O1 -w -std=gnu11 "${inc[@]}" "$T/recomp/bbrecomp.c" "$HOST/stubs.c" "$HOST/libbbcpu.a" \
            "$HOST/libzydis.a" ${syslibs[@]+"${syslibs[@]}"} -o "$HOST/bbrecomp"
        "$CC" -O2 -w "${inc[@]}" "$T/recomp/scan.c" "$HOST/libzydis.a" ${syslibs[@]+"${syslibs[@]}"} -o "$HOST/scan"
    }
    run host build_host
    printf '%s\n' "$host_stamp" > "$HOST/stamp"
else
    say "1/6 Recompiler already built"
fi

# 2. The game's code, read from its eboot.bin, and the functions in it.
say "2/6 Reading eboot.bin"
G=$WORK/game
mkdir -p "$G"
run ps4elf "$PY" -I "$KIT/tools/recomp/ps4elf.py" "$EBOOT" "$G/eboot.elf"
if [[ $("$PY" -I "$KIT/tools/check.py" --file "$G/eboot.elf") != "$(expected eboot_elf)" ]]; then
    die "this eboot.bin is not Bloodborne 1.09. If the game and its 1.09 update are in separate folders, use the update's eboot.bin."
fi
run pointers "$PY" -I "$KIT/tools/recomp/pointers.py" "$EBOOT" "$G/pointers.txt"
run scan "$HOST/scan" "$G/eboot.elf" "$G" "$G/pointers.txt"
run imports "$PY" -I "$KIT/tools/recomp/imports.py" "$EBOOT" "$G"

# 3. The game's functions as C, then the same rewrites the release build had.
say "3/6 Recompiling the game's code to C"
GEN=$WORK/gen
mkdir -p "$GEN"
rm -f "$GEN"/recomp*.c
run bbrecomp env BB_JIT=0 BB_RECOMP_ANNOTATIONS="$KIT/data/annotations.tsv" BB_RECOMP_SITES="$KIT/data/frame-sites.txt" \
    "$HOST/bbrecomp" "$G/eboot.elf" "$G/functions.tsv" "$GEN/recomp.c" "@$KIT/data/functions.txt"
P=$KIT/tools/passes
passes() {
    "$PY" -I "$P/vector-types.py" "$GEN"
    "$PY" -I "$P/vector-halves.py" "$GEN"
    "$PY" -I "$P/vector-pack.py" "$GEN"
    "$PY" -I "$P/stack-frames.py" "$GEN"
    "$PY" -I "$P/inline-stores.py" "$GEN" "$KIT/data/hot-stores.txt"
    "$PY" -I "$P/indirect-calls.py" "$GEN"
    "$PY" -I "$P/import-calls.py" "$GEN"
    "$PY" -I "$P/relax-loads.py" --all "$GEN" "$KIT/data/hot-loads.txt" "$KIT/data/annotations.tsv"
    "$PY" -I "$P/job-wait.py" "$GEN"
    "$PY" -I "$P/abi-scratch.py" "$GEN"
}
run passes passes
if ! "$PY" -I "$KIT/tools/check.py" "$KIT/data/gen.sha256" "$GEN" > "$LOGS/gen-check.log"; then
    head -n 5 "$LOGS/gen-check.log" >&2
    die "the generated C differs from $LABEL's (log: $LOGS/gen-check.log). Please report this, with the logs folder."
fi

# 4. The C compiled for the Switch 2 (the long part: about 10 minutes on 8 cores).
OBJ=$WORK/obj
mkdir -p "$OBJ"
obj_stamp="$LABEL $gcc_version"
if [[ $(cat "$OBJ/stamp" 2>/dev/null) != "$obj_stamp" ]]; then
    rm -f "$OBJ"/*.o "$OBJ/stamp"
fi
todo=$(cd "$GEN" && for f in recomp*.c; do [[ -e $OBJ/${f%.c}.o ]] || echo "$f"; done | wc -l | tr -d ' ')
say "4/6 Compiling the game's code ($todo of $(ls "$GEN"/recomp*.c | wc -l | tr -d ' ') files, $JOBS at a time)"
FLAGS="-mcpu=cortex-a78c+crypto -mtp=soft -fPIE -O2 -g0 -std=gnu11 -ffp-contract=off -fno-strict-aliasing
 -fvisibility=hidden -w -D__SWITCH__ -D__SWITCH2__ -DZYAN_NO_LIBC=1 -DBB_RECOMP_INLINE_FLAGS -DBB_RECOMP_INLINE_LOADS
 -DBB_RECOMP_STORE_STUBS -DBB_RECOMP_VECTOR_TYPES -DBB_RECOMP_STACK_FAST -DBB_RECOMP_VECTOR_RELAXED
 -DBB_RECOMP_VECTOR_HALVES -DBB_RECOMP_HIDDEN -DZYDIS_STATIC_BUILD"
compile_one() {
    local src=$1 obj=$OBJ/$(basename "${1%.c}").o
    [[ -e $obj ]] && return 0
    # shellcheck disable=SC2086
    if "$GCC" $FLAGS -I"$KIT/tools/zydis/include" -I"$KIT/tools/zydis/dependencies/zycore/include" \
        -I"$KIT/tools/bbcpu" -c "$src" -o "$obj.tmp" > "$LOGS/cc-$(basename "$src").log" 2>&1; then
        mv "$obj.tmp" "$obj"
        rm -f "$LOGS/cc-$(basename "$src").log"
    else
        echo "failed: $(basename "$src") (log: $LOGS/cc-$(basename "$src").log)"
        return 1
    fi
}
export -f compile_one
export GCC FLAGS KIT OBJ LOGS
ls "$GEN"/recomp*.c | xargs -P "$JOBS" -I{} bash -c 'compile_one "$1"' _ {} || die "the game's code did not compile"
printf '%s\n' "$obj_stamp" > "$OBJ/stamp"
if (( same_gcc )) && ! "$PY" -I "$KIT/tools/check.py" "$KIT/data/obj.sha256" "$OBJ" > "$LOGS/obj-check.log"; then
    warn "compiled code differs from $LABEL's with the same GCC (log: $LOGS/obj-check.log)"
fi
LIB=$WORK/libbbrecomp.a
rm -f "$LIB"
(cd "$OBJ" && "$AR" rcs "$LIB" recomp*.o)

# 5. Linked with the prebuilt parts of the app.
say "5/6 Linking"
L=$WORK/link
mkdir -p "$L"
cp "$KIT/link/switch.ld" "$L/switch.ld"
args=()
while IFS= read -r a; do
    a=${a//@KIT@/$KIT}
    a=${a//@RECOMP@/$LIB}
    a=${a//@OUT@/bloodborne-ounce.elf}
    args+=("$a")
done < "$KIT/link/args.txt"
run link bash -c 'cd "$1" && shift && exec "$@"' _ "$L" "$GXX" "${args[@]}"

# 6. The NRO, with your game's icon.
say "6/6 Making the NRO"
run bare "$ELF2NRO" "$L/bloodborne-ounce.elf" "$L/code-check.nro"
code=$("$PY" -I "$KIT/tools/check.py" --file "$L/code-check.nro")
rm -f "$L/code-check.nro"
icon=()
JPG=$L/icon.jpg
rm -f "$JPG"
if [[ -f $ICON0 ]]; then
    if [[ $(uname -s) == Darwin ]]; then
        sips -s format jpeg -z 256 256 "$ICON0" --out "$JPG" > "$LOGS/icon.log" 2>&1 || true
    elif "$PY" -c 'import PIL' 2> /dev/null; then
        "$PY" -c 'import sys; from PIL import Image; Image.open(sys.argv[1]).convert("RGB").resize((256, 256), Image.LANCZOS).save(sys.argv[2], quality=90)' \
            "$ICON0" "$JPG" > "$LOGS/icon.log" 2>&1 || true
    elif command -v magick > /dev/null; then
        magick "$ICON0" -resize 256x256! "$JPG" > "$LOGS/icon.log" 2>&1 || true
    elif command -v convert > /dev/null; then
        convert "$ICON0" -resize 256x256! "$JPG" > "$LOGS/icon.log" 2>&1 || true
    fi
    if [[ -f $JPG ]]; then
        icon=(--icon="$JPG")
    else
        warn "could not turn icon0.png into the menu icon (needs sips, Pillow or ImageMagick); the NRO gets the default icon"
    fi
else
    warn "no sce_sys/icon0.png next to eboot.bin; the NRO gets the default icon"
fi
run nro "$ELF2NRO" "$L/bloodborne-ounce.elf" "$OUT" ${icon[@]+"${icon[@]}"} --nacp="$KIT/nro/bloodborne.nacp" --romfsdir="$KIT/nro/romfs"

say ""
say "Done in $(( ($(date +%s) - start) / 60 )) min: $OUT"
if [[ $code == "$(expected code)" ]]; then
    say "Its code matches the tested $LABEL build."
elif (( same_gcc )); then
    warn "its code differs from the tested $LABEL build, with the same GCC. Please report this, with the logs folder ($LOGS)."
else
    say "Its code differs from the tested $LABEL build because of the GCC version."
fi
say "Copy it to sdmc:/switch/bloodborne-ounce/bloodborne-ounce.nro on your Switch 2."
say "The work folder holds code made from your game: keep it to yourself. You can delete it to free about 1 GB."
