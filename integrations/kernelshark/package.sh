#!/usr/bin/env bash
set -euo pipefail

if (( $# > 1 )); then
    printf 'Usage: bash integrations/kernelshark/package.sh [output-directory]\n' >&2
    exit 2
fi
integration=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$integration/../.." && pwd)
build="$root/build/kernelshark"
out=$(realpath -m -- "${1:-$root/dist}")
archive="FuncGraph-Desktop-Preview-linux-$(uname -m).tar.gz"
if [[ ! -x $build/bin/kernelshark || ! -f $build/lib/plugin-funcgraph.so ]]; then
    printf 'Build KernelShark first: bash %q\n' "$integration/build.sh" >&2
    exit 1
fi

mkdir -p -- "$out"
stage=$(mktemp -d -- "$out/.funcgraph-package.XXXXXX")
trap 'rm -rf -- "$stage"' EXIT
package="$stage/FuncGraph-Desktop-Preview"
runtime="$package/build/kernelshark"
lib="$runtime/lib"
mkdir -p -- "$runtime/bin" "$lib" "$package/Demo"
install -m755 "$integration/preview-start.sh" "$package/start"
install -m755 "$root/fgreport" "$root/funcgraph.py" "$root/fastfaddr2line.py" "$package/"
install -m755 "$build/bin/kernelshark" "$runtime/bin/"
install -m644 "$integration/demo/preview.py" "$package/Demo/"
install -m644 "$integration/preview-guide.md" "$package/打开说明.md"
install -m644 "$integration/preview-guide.en.md" "$package/README.md"
(cd -- "$root"; tar --exclude='__pycache__' --exclude='*.pyc' -cf - assets fglib) | tar -xf - -C "$package"
cp -R -- "$root/third_party/kernel-shark/LICENSES" "$package/KernelShark-LICENSES"

cache_value() {
    local value
    value=$(sed -n "s/^$1:$2=//p" "$build/CMakeCache.txt")
    if [[ ! -e $value ]]; then
        printf 'Cannot package %s from the KernelShark build: %s\n' "$1" "$value" >&2
        return 1
    fi
    printf '%s\n' "$value"
}

decoder_flags=()
decoder_libs=()
for name in TraceCmd TraceEvent TraceFS; do
    source_library=$(cache_value "${name}_LIBRARY" FILEPATH)
    soname=$(LC_ALL=C readelf -d "$source_library" | sed -n 's/.*(SONAME).*\[\(.*\)\]/\1/p')
    if [[ $soname != libtrace*.so.* || $soname == */* ]]; then
        printf 'Expected a shared decoder library with a SONAME: %s\n' "$source_library" >&2
        exit 1
    fi
    install -m755 "$source_library" "$lib/$soname"
    include_dir=$(cache_value "${name}_INCLUDE_DIR" PATH)
    decoder_flags+=(-I "$include_dir")
    decoder_libs+=("$lib/$soname")
done
install -m755 "$build/lib/"libkshark*.so.[0-9]*.[0-9]*.[0-9]* "$build/lib/"plugin-*.so "$lib/"
for link in "$build/lib/"libkshark*.so.*; do
    if [[ -L $link ]]; then
        cp -P -- "$link" "$lib/"
    fi
done

cat > "$stage/strip-rpath.cmake" <<'EOF'
file(RPATH_REMOVE FILE "${CMAKE_ARGV3}")
EOF
for binary in "$runtime/bin/"* "$lib/"*.so*; do
    [[ -L $binary ]] || cmake -P "$stage/strip-rpath.cmake" "$binary"
done

read -r -a compiler <<< "${CC:-cc}"
"${compiler[@]}" -std=c11 -O2 -Wall -Wextra "${decoder_flags[@]}" \
    "$root/fglib/native/raw.c" -o "$runtime/bin/funcgraph-raw-decode" \
    -Wl,-rpath-link,"$lib" -Wl,--disable-new-dtags,-rpath,"\$ORIGIN/../lib" "${decoder_libs[@]}"

unset LD_LIBRARY_PATH
export PYTHONDONTWRITEBYTECODE=1
PYTHONPATH="$root/tests" python3 - "$stage" "$runtime/bin/funcgraph-raw-decode" <<'PY'
import resource
import subprocess
import sys
from pathlib import Path

from raw_fixture import container

probe = Path(sys.argv[1]) / 'truncated.dat'
probe.write_bytes(container(repeated_child=True)[:-1])
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
guidance = ('Rebuild the private decoder with third_party/build.sh, then rebuild KernelShark '
            'with the matching PKG_CONFIG_PATH and LD_LIBRARY_PATH.')
try:
    result = subprocess.run([sys.argv[2], str(probe)], stdout=subprocess.DEVNULL,
                            stderr=subprocess.PIPE, timeout=10)
except (OSError, subprocess.TimeoutExpired) as error:
    sys.exit(f'Cannot check the packaged trace-cmd reader: {error}\n{guidance}')
if result.returncode != 1 or b'invalid or unsupported trace-cmd container' not in result.stderr:
    detail = result.stderr.decode(errors='replace').strip()
    sys.exit(f'Packaged trace-cmd reader did not safely reject a truncated recording '
             f'(exit status {result.returncode}).\n{detail}\n{guidance}')
PY
if [[ $(uname -m) == x86_64 ]]; then
    python3 "$integration/demo/inline-demo.py" build "$package/Demo/Inline"
fi
PYTHONPATH="$root/tests" python3 - "$package/Demo/trace.dat" <<'PY'
import sys
from pathlib import Path

from raw_fixture import container

Path(sys.argv[1]).write_bytes(container(retaddr=True, sched=True, blocked_reason=True,
                                       child_name='read_value'))
Path(sys.argv[1]).with_name('selection-filters.dat').write_bytes(
    container(repeated_child=True, extra_graph_tasks=1))
Path(sys.argv[1]).with_name('events-browsing.dat').write_bytes(
    container(args=False, dense_pages=16))
Path(sys.argv[1]).with_name('events-filtering.dat').write_bytes(
    container(args=False, migrate_child=True, child_name='read_value'))
Path(sys.argv[1]).with_name('wake-flow.dat').write_bytes(
    container(sched=True, sched_only=True, blocked_reason=True, sched_scale=1000,
              migrate_wait=True, waking_flags=0))
Path(sys.argv[1]).with_name('call-tree-paging.dat').write_bytes(
    container(args=False, dense_pages=760, dense_tree=True, child_name='read_chunk'))
Path(sys.argv[1]).with_name('incomplete-task.dat').write_bytes(
    container(args=False, warmup_pages=1))
Path(sys.argv[1]).with_name('deep-stack.dat').write_bytes(
    container(args=False, stack_frames=1024))
PY
python3 "$package/funcgraph.py" --timeline --output "$package/离线交互报告.html" "$package/Demo/trace.dat"

tar -czf "$stage/$archive" -C "$stage" FuncGraph-Desktop-Preview
(cd -- "$stage"; sha256sum -- "$archive" > "$archive.sha256")
mv -- "$stage/$archive" "$stage/$archive.sha256" "$out/"
printf 'Desktop preview: %s/%s\n' "$out" "$archive"
