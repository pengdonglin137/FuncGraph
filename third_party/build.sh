#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
prefix=${1:-"$HOME/.local/funcgraph-raw"}
case ${2:-} in
    ''|--with-trace-cmd) ;;
    *) printf 'Usage: %s [ABSOLUTE_PREFIX [--with-trace-cmd]]\n' "$0" >&2; exit 1 ;;
esac
case "$prefix" in
    /*) ;;
    *) printf 'Installation prefix must be absolute\n' >&2; exit 1 ;;
esac
for library in libtraceevent libtracefs trace-cmd; do
    if [[ ! -f "$root/$library/Makefile" ]]; then
        printf 'Missing submodules. Run: git submodule update --init --recursive\n' >&2
        exit 1
    fi
done
python3 "$root/check_pins.py" --only libtraceevent libtracefs trace-cmd
read -r -a compiler <<< "${CC:-cc}"
read -r -a extra_flags <<< "${EXTRA_CFLAGS:-}"
trace_source=$(mktemp -d "${TMPDIR:-/tmp}/funcgraph-trace-cmd.XXXXXX")
trap 'rm -rf -- "$trace_source"' EXIT
has_btf_enum64() {
    printf '#include <linux/btf.h>\nint main(void) { return sizeof(struct btf_enum64); }\n' | \
        "${compiler[@]}" "$@" -x c - -fsyntax-only 2>/dev/null
}
if ! has_btf_enum64 "${extra_flags[@]}"; then
    shopt -s nullglob
    headers=(/usr/src/linux-hwe-*-headers-*/include/uapi/linux/btf.h)
    shopt -u nullglob
    if (( ${#headers[@]} > 0 )); then
        uapi="$trace_source/uapi"
        install -D -m644 "${headers[-1]}" "$uapi/linux/btf.h"
        if has_btf_enum64 "-I$uapi" "${extra_flags[@]}"; then
            printf 'Using Linux HWE BTF header: %s\n' "${headers[-1]}"
            export EXTRA_CFLAGS="-I$uapi${EXTRA_CFLAGS:+ $EXTRA_CFLAGS}"
            extra_flags=("-I$uapi" "${extra_flags[@]}")
        fi
    fi
fi
if ! has_btf_enum64 "${extra_flags[@]}"; then
    printf 'Recent Linux UAPI headers (with struct btf_enum64) are required by libtraceevent 1.9.\n' >&2
    printf 'Install newer linux-libc-dev (or linux-headers-generic-hwe-22.04 on Ubuntu 22.04), or set EXTRA_CFLAGS=-I/path/to/exported/kernel/headers/include\n' >&2
    exit 1
fi
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export LD_LIBRARY_PATH="$prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
trace_git=$(git -C "$root/trace-cmd" rev-parse --absolute-git-dir)
git -C "$root/trace-cmd" archive HEAD | tar -x -C "$trace_source"
for patch in 0001-initialize-file-cpu-cleanup-state.patch 0002-reuse-forward-read-at-cursor.patch; do
    git --git-dir="$trace_git" --work-tree="$trace_source" -C "$trace_source" apply \
        "$root/../patches/trace-cmd/$patch"
done
for library in libtraceevent libtracefs trace-cmd; do
    source_dir="$root/$library"
    make_options=()
    if [[ $library == libtraceevent ]]; then
        mkdir -p -- "$trace_source/libtraceevent-build"
        make_options+=("O=$trace_source/libtraceevent-build")
    fi
    if [[ $library == trace-cmd ]]; then
        source_dir=$trace_source
    fi
    pkgconfig_template="${library/trace-cmd/libtracecmd}.pc.template"
    make -C "$source_dir" "${make_options[@]}" -j"${JOBS:-2}" prefix="$prefix" libdir_relative=lib libdir="$prefix/lib" \
        pkgconfig_dir="$prefix/lib/pkgconfig" NO_PYTHON=1 libs
    make -C "$source_dir" "${make_options[@]}" -W "$pkgconfig_template" prefix="$prefix" libdir_relative=lib libdir="$prefix/lib" \
        pkgconfig_dir="$prefix/lib/pkgconfig" NO_PYTHON=1 DESTDIR=/ install_libs
    if [[ $library == trace-cmd && ${FG_STATIC_RAW_DECODER:-0} == 1 ]]; then
        make -C "$source_dir" -j"${JOBS:-2}" prefix="$prefix" libdir_relative=lib libdir="$prefix/lib" \
            pkgconfig_dir="$prefix/lib/pkgconfig" NO_PYTHON=1 libtracecmd.a
        install -m644 "$source_dir/lib/trace-cmd/libtracecmd.a" "$prefix/lib/"
    fi
done
if [[ ${2:-} == --with-trace-cmd ]]; then
    make -C "$trace_source" -j"${JOBS:-2}" prefix="$prefix" libdir_relative=lib libdir="$prefix/lib" \
        pkgconfig_dir="$prefix/lib/pkgconfig" NO_PYTHON=1 DESTDIR=/ install_cmd
    printf 'Recorder: %s/bin/trace-cmd\n' "$prefix"
fi
printf '\nUse these variables when running FuncGraph:\n'
printf 'export PKG_CONFIG_PATH=%q\n' "$PKG_CONFIG_PATH"
printf 'export LD_LIBRARY_PATH=%q\n' "$LD_LIBRARY_PATH"
