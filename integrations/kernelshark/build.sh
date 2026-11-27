#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
upstream="$root/third_party/kernelshark"
patches="$root/patches/kernelshark"
action=${1:-build}
if (( $# > 1 )) || [[ $action != build && $action != build-desktop && $action != check ]]; then
    printf 'Usage: bash integrations/kernelshark/build.sh [build|build-desktop|check]\n' >&2
    exit 2
fi
if [[ $action == build-desktop && ! -e "$upstream/.git" ]]; then
    git -C "$root" submodule update --init -- third_party/kernelshark
fi
python3 "$root/third_party/check_pins.py" --only kernelshark
git_dir=$(git -C "$upstream" rev-parse --absolute-git-dir)
base=$(git -C "$upstream" rev-parse HEAD)
series=()
declare -A seen=()
while IFS= read -r name || [[ -n $name ]]; do
    [[ -z $name || $name == \#* ]] && continue
    if [[ ! $name =~ ^[a-zA-Z0-9_-][a-zA-Z0-9_.-]*\.patch$ || -n ${seen[$name]:-} ||
          ! -f "$patches/$name" || -L "$patches/$name" ]]; then
        printf 'Invalid or duplicate KernelShark patch: %s\n' "$name" >&2
        exit 1
    fi
    seen[$name]=1
    series+=("$patches/$name")
done < "$patches/series"

prepare() {
    local tree=$1 patch
    git -C "$upstream" archive "$base" | tar -x -C "$tree"
    for patch in "${series[@]}"; do
        git --git-dir="$git_dir" --work-tree="$tree" -C "$tree" apply --check "$patch"
        git --git-dir="$git_dir" --work-tree="$tree" -C "$tree" apply "$patch"
    done
}

if [[ $action == check ]]; then
    scratch=$(mktemp -d)
    trap 'rm -rf -- "$scratch"' EXIT
    prepare "$scratch"
    printf 'KernelShark patches apply cleanly\n'
    exit 0
fi

workspace="$root/build/kernelshark-upstream"
digest=$({
    printf '%s\n' "$base"
    for patch in "${series[@]}"; do sha256sum "$patch"; done
    pkg-config --cflags --libs libtracecmd libtracefs libtraceevent 2>/dev/null || true
} | sha256sum)
build="$workspace/${digest%% *}"
source="$build/source"
mkdir -p "$source"
prepare "$source"
cmake -S "$source" -B "$build/cmake" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build "$build/cmake" --parallel "${JOBS:-2}"
if [[ ! -x "$source/bin/kernelshark" ]]; then
    printf 'KernelShark GUI was not built; check Qt5, OpenGL/GLUT, and FreeSans dependencies.\n' >&2
    exit 1
fi
cmake -S "$root/integrations/kernelshark" -B "$build/plugin" \
    -DKERNELSHARK_SOURCE="$source" -DKERNELSHARK_LIBRARY_DIR="$source/lib"
cmake --build "$build/plugin" --parallel "${JOBS:-2}"
install -m 755 "$build/plugin/plugin-funcgraph.so" "$source/lib/plugin-funcgraph.so"
ln -sfnT "${digest%% *}" "$workspace/current"

printf '\nStart KernelShark: %q kernelshark [/path/to/trace.dat]\n' "$root/fgreport"
if [[ $action == build-desktop ]]; then
    "$root/fgreport" kernelshark --install-desktop
else
    printf 'Optional application menu entry: %q kernelshark --install-desktop\n' "$root/fgreport"
fi
