#!/usr/bin/env bash
set -euo pipefail

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root_dir=$(cd -- "$script_dir/.." && pwd)
output_dir="$root_dir/build-erosqnative-podcast-pr"
toolchain_dir=${ROCKBOX_TOOLCHAIN_DIR:-"$HOME/.local/rockboxdev/bin"}
stage_dir=$(mktemp -d "$HOME/rockbox-podcast-build.XXXXXX")
keep_stage=0

cleanup()
{
    if [ "$keep_stage" -eq 1 ]; then
        return
    fi

    case "$stage_dir" in
        "$HOME"/rockbox-podcast-build.*)
            rm -rf -- "$stage_dir"
            ;;
        *)
            echo "Refusing to remove unexpected build stage: $stage_dir" >&2
            return 1
            ;;
    esac
}

trap cleanup EXIT

PATH="$toolchain_dir:$PATH"
export PATH

if ! command -v mipsel-elf-gcc >/dev/null 2>&1; then
    echo "mipsel-elf-gcc not found; set ROCKBOX_TOOLCHAIN_DIR" >&2
    keep_stage=1
    echo "Build stage retained at $stage_dir" >&2
    exit 1
fi

if [ -n "${ROCKBOX_BUILD_VERSION:-}" ]; then
    VERSION=$ROCKBOX_BUILD_VERSION
else
    revision=$(git -C "$root_dir" rev-parse --short=10 HEAD)
    version_dirty=
    if ! git -C "$root_dir" diff --quiet -- apps/podcasts.c \
        apps/podcasts.h apps/onplay.c apps/tree.c apps/lang/english.lang \
        apps/lang/espanol.lang tools/buildzip.pl wps/wpsbuild.pl; then
        version_dirty=M
    fi
    VERSION="$revision$version_dirty-$(date -u +%y%m%d)"
fi
export VERSION

if ! tar --exclude='./.git' \
    --exclude='./build-erosqnative-podcast-pr' \
    --exclude='./build-erosqnative-pr' \
    -C "$root_dir" -cf - . | tar -C "$stage_dir" -xf -
then
    keep_stage=1
    echo "Could not stage source; build files retained at $stage_dir" >&2
    exit 1
fi

find "$stage_dir" -type f \
    \( -name '*.sh' -o -name '*.pl' -o -name '*.py' \) \
    -exec sed -i 's/\r$//' {} +

build_dir="$stage_dir/build-erosqnative-podcast-pr"
mkdir -p "$build_dir"
tr -d '\r' < "$stage_dir/tools/configure" > "$build_dir/configure-wsl"
(
    cd "$build_dir"
    bash ./configure-wsl --target=erosqnative --ram=32 --rbdir=/.rockbox \
        --type=N
)

build_log="$stage_dir/build.log"
if (
    cd "$build_dir"
    make -j"${JOBS:-4}" &&
    make fullzip
) > "$build_log" 2>&1; then
    tail -n 40 "$build_log"
else
    status=$?
    tail -n 100 "$build_log"
    keep_stage=1
    echo "Build failed; diagnostic files retained at $stage_dir" >&2
    exit "$status"
fi

mkdir -p "$output_dir"
cp "$build_dir/rockbox.erosq" "$output_dir/rockbox.erosq"
cp "$build_dir/rockbox-full.zip" "$output_dir/rockbox-full.zip"
cp "$build_dir/rockbox-info.txt" "$output_dir/rockbox-info.txt"
if [ -e "$output_dir/rockbox.zip" ]; then
    rm -f -- "$output_dir/rockbox.zip"
fi

printf 'Firmware: %s\n' "$output_dir/rockbox.erosq"
printf 'Complete package: %s\n' "$output_dir/rockbox-full.zip"
