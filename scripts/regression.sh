#!/usr/bin/env sh
# Fonetro Linux/POSIX regression entry (T4.1).
# Configures (if needed), builds, and runs the full CTest suite.
#
# Usage:
#   ./scripts/regression.sh
#   ./scripts/regression.sh --build-dir build-linux --reconfigure
#   ./scripts/regression.sh --no-sdl        # host-only (no SDL3 frontend)
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"

BUILD_DIR=${BUILD_DIR:-build}
BUILD_TYPE=${BUILD_TYPE:-Release}
ENABLE_SDL=${ENABLE_SDL:-ON}
RECONFIGURE=0

while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir)
            BUILD_DIR=$2
            shift 2
            ;;
        --build-type)
            BUILD_TYPE=$2
            shift 2
            ;;
        --no-sdl)
            ENABLE_SDL=OFF
            shift
            ;;
        --reconfigure)
            RECONFIGURE=1
            shift
            ;;
        -h|--help)
            echo "usage: $0 [--build-dir DIR] [--build-type TYPE] [--no-sdl] [--reconfigure]"
            exit 0
            ;;
        *)
            echo "unknown argument: $1" >&2
            exit 2
            ;;
    esac
done

if [ "$RECONFIGURE" = 1 ] || [ ! -f "$BUILD_DIR/CMakeCache.txt" ]; then
    if command -v ninja >/dev/null 2>&1; then
        cmake -S . -B "$BUILD_DIR" -G Ninja \
            -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
            -DFONETRO_ENABLE_SDL3="$ENABLE_SDL"
    else
        cmake -S . -B "$BUILD_DIR" \
            -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
            -DFONETRO_ENABLE_SDL3="$ENABLE_SDL"
    fi
fi

cmake --build "$BUILD_DIR"
ctest --test-dir "$BUILD_DIR" --output-on-failure
