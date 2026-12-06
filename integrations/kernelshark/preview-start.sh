#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
if [[ ! -f $root/build/kernelshark/bin/qt.conf ]]; then
    export LD_LIBRARY_PATH="$root/build/kernelshark/lib"
fi
export FUNCGRAPH_FGREPORT="$root/fgreport"
export PYTHONDONTWRITEBYTECODE=1

case ${1:---demo} in
    --demo|--empty-task-demo|--events-filter-demo)
        exec python3 "$root/Demo/preview.py" "$root" "${1:---demo}"
        ;;
    --inline-demo)
        shift
        inline="$root/Demo/Inline"
        if [[ ! -f $inline/inline-demo.py ]]; then
            printf 'The inline-source demo is only included in the Linux x86_64 preview.\n' >&2
            exit 1
        fi
        exec python3 "$inline/inline-demo.py" launch "$inline" --checkout "$root" "$@"
        ;;
    --app)
        shift
        ;;
esac
exec python3 "$root/fgreport" kernelshark --checkout "$root" "$@"
