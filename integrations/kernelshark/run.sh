#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
source="$root/build/kernelshark-upstream/current/source"
program="$source/bin/kernelshark"
plugin="$source/lib/plugin-funcgraph.so"
if [[ ! -x "$program" || ! -f "$plugin" ]]; then
    printf 'Build the bundled UI first: bash integrations/kernelshark/build.sh\n' >&2
    exit 1
fi
if (( $# > 1 )); then
    printf 'Usage: bash integrations/kernelshark/run.sh [/path/to/trace.dat]\n' >&2
    exit 2
fi
export FUNCGRAPH_FGREPORT="${FUNCGRAPH_FGREPORT:-$root/fgreport}"
if (( $# == 1 )); then
    exec "$program" -i "$1"
fi
exec "$program"
