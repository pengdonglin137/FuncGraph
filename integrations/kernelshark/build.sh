#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
source="$root/third_party/kernel-shark"
build="$root/build/kernelshark"
action=${1:-build}
if (( $# > 1 )) || [[ $action != build && $action != build-desktop && $action != check ]]; then
    printf 'Usage: bash integrations/kernelshark/build.sh [build|build-desktop|check]\n' >&2
    exit 2
fi
cmake -S "$source" -B "$build" \
    -U '*PC_Trace*' -U 'Trace*_INCLUDE_DIR' -U 'Trace*_LIBRARY' \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DFG_REQUIRE_DESKTOP=ON -DFG_KERNELSHARK_STATIC_TRACE="${FG_KERNELSHARK_STATIC_TRACE:-OFF}"
if [[ $action == check ]]; then
    exit 0
fi
cmake --build "$build" --parallel "${JOBS:-2}"
if [[ ! -x "$build/bin/kernelshark" || ! -s "$build/lib/plugin-funcgraph.so" ]]; then
    printf 'Bundled KernelShark GUI or FuncGraph plugin was not built.\n' >&2
    exit 1
fi

printf '\nStart KernelShark: %q kernelshark [/path/to/trace.dat or /path/to/ftrace.txt]\n' "$root/fgreport"
if [[ $action == build-desktop ]]; then
    "$root/fgreport" kernelshark --install-desktop
else
    printf 'Optional application menu entry: %q kernelshark --install-desktop\n' "$root/fgreport"
fi
