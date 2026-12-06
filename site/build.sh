#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 1 || -z $1 ]]; then
    echo "Usage: bash site/build.sh OUTPUT_DIRECTORY" >&2
    exit 2
fi

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
mkdir -p -- "$1"
cp -- "$root"/site/index.html "$root"/sample{,_mixed}.{html,png} "$root"/samples/sample_text.png "$1/"
PYTHONPATH="$root" python3 - "$root/samples" "$1/sample_compare.html" <<'PY'
from pathlib import Path
import sys

from fglib import compare, parser, report, timeline
from fglib.constants import ERROR_CODE_MAP

samples = Path(sys.argv[1])
baseline = samples / 'sample_io.txt'
current = samples / 'sample_io_slow.txt'
current_lines = current.read_text(encoding='utf-8').splitlines()
parsed = parser.parse_ftrace_file(str(current), enable_fold=True, lines=current_lines)
current_data = timeline.build_timeline(current_lines, errno_map=ERROR_CODE_MAP).to_data()
comparison = compare.compare(current_data, baseline.read_text(encoding='utf-8').splitlines(),
                             base_name=baseline.name, cur_name=current.name)
report.write_html(sys.argv[2], parsed, None, None, compare_json=comparison,
                  enable_fold=True, enable_filter=True, include_environment=False)
PY
touch -- "$1/.nojekyll"
