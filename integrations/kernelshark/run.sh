#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
source="$root/build/kernelshark-upstream/current/source"
program="$source/bin/kernelshark"
plugin="$source/lib/plugin-funcgraph.so"
usage() {
    printf 'Usage: bash integrations/kernelshark/run.sh [-p NAME | --no-preset] [--config FILE] [TRACE.dat]\n'
}

trace=
while (( $# )); do
    case "$1" in
        -h|--help) usage; exit 0 ;;
        -p|--preset|--config)
            if (( $# < 2 )) || [[ -z "$2" || "$2" == -* ]]; then
                printf 'Missing value for %s\n' "$1" >&2
                exit 2
            fi
            if [[ "$1" == --config ]]; then
                export FG_CONFIG="$2"
            else
                export FG_PRESET="$2"
                unset FUNCGRAPH_KERNELSHARK_NO_PRESET
            fi
            shift ;;
        --no-preset|-P)
            export FUNCGRAPH_KERNELSHARK_NO_PRESET=1
            unset FG_PRESET ;;
        --)
            shift
            if (( $# > 1 )) || [[ -n "$trace" && $# -gt 0 ]]; then usage >&2; exit 2; fi
            trace=${1:-$trace}
            break ;;
        -*) usage >&2; exit 2 ;;
        *)
            if [[ -n "$trace" ]]; then usage >&2; exit 2; fi
            trace="$1" ;;
    esac
    shift
done
if [[ -n "${FG_CONFIG:-}" ]]; then
    if [[ ! -r "$FG_CONFIG" || ! -f "$FG_CONFIG" ]]; then
        printf 'Cannot read config: %s\n' "$FG_CONFIG" >&2
        exit 2
    fi
    FG_CONFIG=$(realpath -- "$FG_CONFIG")
fi
if [[ ! -x "$program" || ! -f "$plugin" ]]; then
    printf 'Build the bundled UI first: bash integrations/kernelshark/build.sh\n' >&2
    exit 1
fi
export FUNCGRAPH_FGREPORT="${FUNCGRAPH_FGREPORT:-$root/fgreport}"
if [[ -n "$trace" ]]; then
    exec "$program" -i "$trace"
fi
exec "$program"
