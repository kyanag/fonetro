#!/usr/bin/env sh
# Fonetro Linux/POSIX reproducible release package (T4.2).
# Stages the CMake install layout, collects non-system runtime shared libraries,
# runs a smoke check, and writes a deterministic tar.gz (sorted entries, fixed
# timestamps, owner 0:0, gzip -n).
#
# Usage:
#   ./scripts/package.sh
#   ./scripts/package.sh --build-dir build-linux --skip-build
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"

BUILD_DIR=${BUILD_DIR:-build}
BUILD_TYPE=${BUILD_TYPE:-Release}
OUTPUT_DIR=${OUTPUT_DIR:-out/release}
SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-315532800}
SKIP_BUILD=0
SKIP_TESTS=0
SKIP_SMOKE=0

while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir)       BUILD_DIR=$2; shift 2 ;;
        --build-type)      BUILD_TYPE=$2; shift 2 ;;
        --output-dir)      OUTPUT_DIR=$2; shift 2 ;;
        --skip-build)      SKIP_BUILD=1; shift ;;
        --skip-tests)      SKIP_TESTS=1; shift ;;
        --skip-smoke)      SKIP_SMOKE=1; shift ;;
        -h|--help)
            echo "usage: $0 [--build-dir DIR] [--build-type TYPE] [--output-dir DIR] [--skip-build] [--skip-tests] [--skip-smoke]"
            exit 0
            ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

VERSION=$(sed -n 's/.*project[[:space:]]*([[:space:]]*Fonetro[[:space:]]*VERSION[[:space:]]*\([0-9][0-9.]*\).*/\1/p' CMakeLists.txt | head -n 1)
if [ -z "$VERSION" ]; then
    echo "could not determine project version from CMakeLists.txt" >&2
    exit 1
fi
ARCH=$(uname -m)
case "$ARCH" in
    x86_64|amd64) ARCH=x64 ;;
    aarch64|arm64) ARCH=arm64 ;;
esac

if [ "$SKIP_BUILD" = 0 ]; then
    if [ "$SKIP_TESTS" = 1 ]; then
        cmake --build "$BUILD_DIR"
    else
        "$ROOT/scripts/regression.sh" --build-dir "$BUILD_DIR" --build-type "$BUILD_TYPE"
    fi
fi

STAGED_EXE="$BUILD_DIR/bin/fonetro"
if [ ! -f "$STAGED_EXE" ]; then
    echo "Frontend executable not found: $STAGED_EXE (build with SDL3 enabled, not --no-sdl)" >&2
    exit 1
fi

STAGE_NAME="fonetro-$VERSION-linux-$ARCH"
ARCHIVE_NAME="$STAGE_NAME.tar.gz"
STAGE="$OUTPUT_DIR/stage/$STAGE_NAME"
ARCHIVE="$OUTPUT_DIR/$ARCHIVE_NAME"
rm -rf "$STAGE"
mkdir -p "$STAGE" "$OUTPUT_DIR"
cmake --install "$BUILD_DIR" --prefix "$STAGE"
if [ ! -f "$STAGE/fonetro" ]; then
    echo "cmake --install did not produce $STAGE/fonetro" >&2
    exit 1
fi

# Transitively collect non-system shared libraries referenced by the frontend.
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT HUP INT TERM
LIB_DIR="$STAGE/lib"
mkdir -p "$LIB_DIR"
: > "$WORK/queue"
ldd "$STAGE/fonetro" 2>/dev/null | sed -n 's/.*=>[[:space:]]*\([^[:space:]]*\).*/\1/p' > "$WORK/queue"
: > "$WORK/copied"
while [ -s "$WORK/queue" ]; do
    p=$(head -n 1 "$WORK/queue")
    tail -n +2 "$WORK/queue" > "$WORK/queue.next"
    mv "$WORK/queue.next" "$WORK/queue"
    case "$p" in
        /lib/*|/usr/lib/*|/usr/lib64/*) continue ;;
    esac
    [ -f "$p" ] || continue
    base=$(basename "$p")
    if grep -Fxq "$base" "$WORK/copied"; then continue; fi
    cp -L "$p" "$LIB_DIR/$base"
    printf '%s\n' "$base" >> "$WORK/copied"
    ldd "$p" 2>/dev/null | sed -n 's/.*=>[[:space:]]*\([^[:space:]]*\).*/\1/p' >> "$WORK/queue"
done

EXE_SHA=$(sha256sum "$STAGE/fonetro" | cut -d' ' -f1)
cat > "$STAGE/BUILD_INFO.txt" <<EOF
Fonetro release build
version=$VERSION
platform=linux-$ARCH
build_type=$BUILD_TYPE
sdl3=ON
source_date_epoch=$SOURCE_DATE_EPOCH
fonetro_exe_sha256=$EXE_SHA
EOF

cat > "$STAGE/THIRD_PARTY_NOTICES.md" <<'EOF'
# Third-party notices

- Dear ImGui 1.92.8 (MIT) - third_party/imgui/LICENSE.txt
- Noto Sans SC / NotoSansSC-VF.ttf (SIL OFL 1.1) - assets/fonts/README.md
- SDL3 / SDL3_image (zlib license) - https://www.libsdl.org/
- Fonetro.MRP libretro core (GPL-3.0) - built from cores/mrp, installed to cores/ with LICENSE.mrp.txt
- Fonetro.J2ME libretro core (MIT) - built from cores/j2me, installed to cores/ with LICENSE.j2me.txt
EOF

mkdir -p "$STAGE/cores"
cat > "$STAGE/cores/README.txt" <<'EOF'
Drop additional libretro v1 cores here as *_libretro.so (with optional *.info).
Fonetro discovers cores from this directory at startup (--cores-dir to override).
Bundled cores (built from source): Fonetro.MRP (mrp_libretro.so, GPL-3.0) and Fonetro.J2ME (j2me_libretro.so, MIT).
EOF

# Bundled first-party cores are installed by `cmake --install` from the
# in-repo cores/mrp and cores/j2me targets; just verify they made it in.
for core_name in mrp_libretro.so j2me_libretro.so; do
    if [ ! -f "$STAGE/cores/$core_name" ]; then
        echo "Bundled core missing from stage: cores/$core_name" >&2
        exit 1
    fi
done

cat > "$STAGE/fonetro.sh" <<'EOF'
#!/usr/bin/env sh
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
export LD_LIBRARY_PATH="$HERE/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$HERE/fonetro" "$@"
EOF
chmod 755 "$STAGE/fonetro.sh"

if [ "$SKIP_SMOKE" = 0 ]; then
    SMOKE_DATA="$WORK/smoke-data"
    mkdir -p "$SMOKE_DATA"
    SDL_VIDEODRIVER=dummy LD_LIBRARY_PATH="$LIB_DIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
        "$STAGE/fonetro" --cores-dir "$STAGE/cores" --data "$SMOKE_DATA" --frames 2
fi

# Deterministic tar.gz: sorted file list, normalized mtime/owner, gzip -n.
(cd "$STAGE" && LC_ALL=C find . -type f | LC_ALL=C sort | \
    tar --format=gnu --sort=name --mtime="@$SOURCE_DATE_EPOCH" \
        --owner=0 --group=0 --numeric-owner -cf - --files-from -) | gzip -n > "$ARCHIVE"

sha256sum "$ARCHIVE" | sed "s|.*/||" > "$OUTPUT_DIR/SHA256SUMS.txt"
echo "[package] $ARCHIVE"
echo "[package] sha256=$(cut -d' ' -f1 "$OUTPUT_DIR/SHA256SUMS.txt")"
echo "[package] bundled libs: $(tr '\n' ' ' < "$WORK/copied")"
