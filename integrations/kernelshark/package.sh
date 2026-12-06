#!/usr/bin/env bash
set -euo pipefail

usage() {
    printf 'Usage: bash integrations/kernelshark/package.sh [--build] [output-directory]\n'
    printf '  --build  Build pinned trace libraries and KernelShark, then bundle the desktop runtime.\n'
}
if [[ ${1:-} == --help && $# == 1 ]]; then
    usage
    exit 0
fi
build_release=0
if [[ ${1:-} == --build ]]; then
    build_release=1
    shift
fi
if (( $# > 1 )) || [[ ${1:-} == -* ]]; then
    usage >&2
    exit 2
fi
integration=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$integration/../.." && pwd)
build="$root/build/kernelshark"
build_config="$build/src/KsCmakeDef.hpp"
out=$(realpath -m -- "${1:-$root/dist}")
archive="FuncGraph-Desktop-Preview-linux-$(uname -m).tar.gz"
if [[ $build_release == 1 ]]; then
    if ! command -v patchelf >/dev/null; then
        printf 'Install patchelf on the build machine to bundle the desktop runtime.\n' >&2
        exit 1
    fi
    decoder_prefix="$root/build/desktop-trace"
    export FG_STATIC_RAW_DECODER=1 FG_BUNDLE_DESKTOP_RUNTIME=1
    bash "$root/third_party/build.sh" "$decoder_prefix"
    export PKG_CONFIG_PATH="$decoder_prefix/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
    export LD_LIBRARY_PATH="$decoder_prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    FG_KERNELSHARK_STATIC_TRACE=ON bash "$integration/build.sh"
fi
bundle_desktop_runtime=${FG_BUNDLE_DESKTOP_RUNTIME:-1}
if [[ $bundle_desktop_runtime != 0 && $bundle_desktop_runtime != 1 ]]; then
    printf 'FG_BUNDLE_DESKTOP_RUNTIME must be 0 or 1.\n' >&2
    exit 2
fi
if [[ ! -x $build/bin/kernelshark || ! -s $build_config || ! -s $build/lib/plugin-funcgraph.so ]]; then
    printf 'Build and package KernelShark with: bash %q --build\n' "$integration/package.sh" >&2
    exit 1
fi
static_trace=0
if grep -qx '#define FG_KERNELSHARK_STATIC_TRACE 1' "$build_config"; then
    static_trace=1
fi
if [[ $bundle_desktop_runtime == 1 && $static_trace != 1 ]]; then
    printf 'The portable desktop archive requires statically linked trace libraries. Rebuild with: bash %q --build\n' "$integration/package.sh" >&2
    exit 1
fi
plugin_list=$(sed -n 's/^#define KS_BUILTIN_PLUGINS "\(.*\)"$/\1/p' "$build_config")
if [[ -z $plugin_list ]]; then
    printf 'Cannot find the built-in KernelShark plugin list in %s.\n' "$build_config" >&2
    exit 1
fi
IFS=';' read -r -a builtin_plugins <<< "$plugin_list"
plugins=("$build/lib/plugin-funcgraph.so")
for name in "${builtin_plugins[@]}"; do
    plugin="$build/lib/plugin-$name.so"
    if [[ ! -s $plugin ]]; then
        printf 'KernelShark plugin is missing from the build: %s\n' "$plugin" >&2
        exit 1
    fi
    plugins+=("$plugin")
done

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
static_inputs=()
static_decoder=${FG_STATIC_RAW_DECODER:-$static_trace}
if [[ $static_decoder != 0 && $static_decoder != 1 ]]; then
    printf 'FG_STATIC_RAW_DECODER must be 0 or 1.\n' >&2
    exit 2
fi
if [[ $static_trace == 1 && $static_decoder != 1 ]]; then
    printf 'A desktop build with static trace libraries requires FG_STATIC_RAW_DECODER=1.\n' >&2
    exit 2
fi
for name in TraceCmd TraceEvent TraceFS; do
    source_library=$(cache_value "${name}_LIBRARY" FILEPATH)
    if [[ $build_release == 1 && ${source_library%/*} != "$decoder_prefix/lib" ]]; then
        printf 'Expected the pinned %s library under %s/lib, got %s.\n' "$name" "$decoder_prefix" "$source_library" >&2
        exit 1
    fi
    if [[ $static_trace == 0 ]]; then
        soname=$(LC_ALL=C readelf -dW "$source_library" | sed -n 's/.*(SONAME).*\[\(.*\)\]/\1/p')
        if [[ $soname != libtrace*.so.* || $soname == */* ]]; then
            printf 'Expected a shared decoder library with a SONAME: %s\n' "$source_library" >&2
            exit 1
        fi
        install -m755 "$source_library" "$lib/$soname"
    fi
    include_dir=$(cache_value "${name}_INCLUDE_DIR" PATH)
    decoder_flags+=(-I "$include_dir")
    if [[ $static_decoder == 1 ]]; then
        source_filename=${source_library##*/}
        static_library="${source_library%/*}/${source_filename%%.so*}.a"
        if [[ ! -s $static_library ]]; then
            printf 'Missing %s; build the private libraries with FG_STATIC_RAW_DECODER=1 first.\n' "$static_library" >&2
            exit 1
        fi
        decoder_libs+=("$static_library")
    else
        decoder_libs+=("$lib/$soname")
    fi
done
install -m755 "$build/lib/"libkshark*.so.[0-9]*.[0-9]*.[0-9]* "${plugins[@]}" "$lib/"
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
decoder="$runtime/bin/funcgraph-raw-decode"
link_flags=("-Wl,-rpath-link,$lib" "-Wl,--disable-new-dtags,-rpath,\$ORIGIN/../lib")
if [[ $static_decoder == 1 ]]; then
    link_flags=(-static)
    if [[ $static_trace == 1 ]]; then
        zstd_archive=$(cache_value FG_ZSTD_ARCHIVE FILEPATH)
        zlib_archive=$(cache_value FG_ZLIB_ARCHIVE FILEPATH)
        jsonc_archive=$(cache_value FG_JSONC_ARCHIVE FILEPATH)
        static_inputs+=("$zstd_archive" "$zlib_archive" "$jsonc_archive")
        decoder_libs+=("$zstd_archive" "$zlib_archive")
    else
        decoder_libs+=(-lzstd -lz)
    fi
    decoder_libs+=(-pthread -ldl)
fi
"${compiler[@]}" -std=c11 -O2 -Wall -Wextra "${decoder_flags[@]}" \
    "$root/fglib/native/raw.c" -o "$decoder" "${link_flags[@]}" "${decoder_libs[@]}"
if [[ $static_decoder == 1 ]]; then
    elf_headers=$(LC_ALL=C readelf -W -l -d "$decoder")
    if [[ $elf_headers == *INTERP* || $elf_headers == *'(NEEDED)'* ]]; then
        printf 'The raw decoder still needs a dynamic loader or shared libraries.\n' >&2
        exit 1
    fi
fi
if [[ $bundle_desktop_runtime == 1 ]]; then
    python3 "$integration/bundle-desktop-runtime.py" "$runtime" "${static_inputs[@]}"
fi
if [[ $static_trace == 1 ]]; then
    binaries=("$runtime/bin/kernelshark" "$lib/"*.so*)
    if [[ $bundle_desktop_runtime == 1 ]]; then
        binaries+=("$runtime/qt-plugins/"*/*.so)
    fi
    elf_dependencies=$(LC_ALL=C readelf -dW "${binaries[@]}")
    if grep -Eq '\(NEEDED\).*\[lib(trace(cmd|event|fs)|json-c)\.so' <<< "$elf_dependencies"; then
        printf 'The desktop runtime still needs a shared trace or JSON library.\n' >&2
        exit 1
    fi
    core_dependencies=$(LC_ALL=C readelf -dW "$lib/libkshark.so.2")
    if grep -Eq '\(NEEDED\).*\[lib(zstd|z)\.so' <<< "$core_dependencies"; then
        printf 'The packaged trace core still needs a shared compression library.\n' >&2
        exit 1
    fi
    core_apis='^(tracecmd_open_head|tep_find_event|tracefs_tracing_dir|json_object_new_object)$'
    core_symbols=$(LC_ALL=C nm -D --defined-only --format=posix "$lib/libkshark.so.2")
    if [[ $(awk -v symbols="$core_apis" '$1 ~ symbols {count++} END {print count+0}' <<< "$core_symbols") != 4 ]]; then
        printf 'The packaged libkshark.so does not export the linked trace and JSON APIs.\n' >&2
        exit 1
    fi
    for plugin in "$lib/"plugin-*.so; do
        plugin_dependencies=$(LC_ALL=C readelf -dW "$plugin")
        if ! grep -Eq '\(NEEDED\).*\[libkshark\.so\.2\]' <<< "$plugin_dependencies"; then
            printf 'Packaged plugin %s must use the shared libkshark.so.2 core.\n' "${plugin##*/}" >&2
            exit 1
        fi
    done
    plugin_symbols=$(LC_ALL=C nm -D --defined-only --format=posix "$lib/"plugin-*.so)
    if awk -v symbols="$core_apis" '$1 ~ symbols {found=1} END {exit !found}' <<< "$plugin_symbols"; then
        printf 'A packaged plugin defines a duplicate core API; link it against libkshark instead.\n' >&2
        exit 1
    fi
fi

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
python3 "$package/funcgraph.py" --no-config --timeline --output "$package/离线交互报告.html" "$package/Demo/trace.dat"

tar -czf "$stage/$archive" -C "$stage" FuncGraph-Desktop-Preview
(cd -- "$stage"; sha256sum -- "$archive" > "$archive.sha256")
mv -- "$stage/$archive" "$stage/$archive.sha256" "$out/"
printf 'Desktop preview: %s/%s\n' "$out" "$archive"
