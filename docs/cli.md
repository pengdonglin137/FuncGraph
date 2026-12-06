# Command-line reference

[简体中文](cli.cn.md) · [Back to README](../README.md#quick-start)

Use `fgreport` to read an existing trace and `fgcapture` to record a new one. This reference covers FuncGraph's own arguments and the kernel capture script. The `fguftrace` section explains how to look up the native flags it forwards. Short flags are local to each command: `fgreport -n` previews a command, whereas `fgcapture -n` excludes kernel call trees.

## fgreport

`fgreport [OPTIONS] TRACE ...` or `fgreport [OPTIONS] --uftrace DIR`. Enables Timeline, folding and interactive filtering by default. With `vmlinux`, it also enables source links and picks fast resolution and highlighting according to dependencies and configuration. Put `funcgraph` options after `--`, for example `fgreport -o task.html trace.txt -- --pid 1234`.

To use the same project INI for both the wrapper and the converter, prefix the command with `FG_CONFIG="$PWD/funcgraph.ini"`. Passing `--config` after `--` only selects the converter's file. See [config file and presets](guide.en.md#44-config-file-and-presets).

`-P` skips preset selection but does not stop `fgreport` from reading its config. `-- --no-config` applies to the converter only. If the wrapper cannot parse its config, [run `funcgraph --no-config` directly](guide.en.md#if-the-config-file-cannot-be-parsed).

**Options that take several paths:** put recordings before the wrapper's `--`, and quote each directory or file separately after options such as `--module-dirs`, `--module-srcs`, `--path-prefix`, or `--btf`. Use `-n` to see the generated command without converting:

```bash
fgreport -n -P -o module-source.html "$TRACE" -- --no-config \
  --vmlinux "$VMLINUX" --module-dirs "$MODULES" "$EXTRA_MODULES"
```

Here `TRACE` is a recording, `VMLINUX` is its matching debug image, and `MODULES` and `EXTRA_MODULES` are two search roots in priority order. Remove `-n` to generate the report. If an older `fgreport` reports `supply trace file(s) or --uftrace DIR, not both` with one recording and no `--uftrace`, add `--verbose` after the last directory to end the path list. See [module source troubleshooting](guide.en.md#diagnose-missing-module-source) to check which `.ko` was actually selected.

| Argument | Meaning and defaults |
| --- | --- |
| `TRACE ...` | One or more recordings; `-` reads uncompressed data from stdin. See [compressed files and pipes](guide.en.md#compressed-files-and-pipes). Use positional inputs or `--uftrace`, not both. |
| `--uftrace DIR` | Read a uftrace recording directory. Pass an exported JSONL as a regular file instead. |
| `--uftrace-bin PATH` | Override the automatically selected patched uftrace executable. |
| `-p NAME` / `--preset NAME` | Use a saved preset. By default the wrapper checks `FG_PRESET`, then `[fgreport] preset` in the configuration. |
| `-P` / `--no-preset` | Skip wrapper preset selection; you can still [pass options by hand](../README.md#pass-options-without-a-preset). To have the converter ignore config files, pass `-- --no-config` too. |
| `-o PATH` / `--output PATH` | Write to this HTML file or report directory. By default, derive the `.html` or `.report` name from the first input, or use `stdin` as the stem for stdin. |
| `--open` | Try to open the generated report in a browser. In directory mode this starts `fgview`; stop it with `Ctrl+C`. Omit to generate only. |
| `--report-mode MODE` | `single`, `single-windowed`, `sidecar` or `auto`; see [funcgraph](#funcgraph). Without an override, the default is offline HTML. |
| `--windowed-compression none/gzip` | Compression for embedded data in a windowed HTML report. |
| `--sidecar-threshold BYTES` | Explicit size threshold required by `auto`. |
| `--lite` | Don't automatically add source links, fast resolution or highlighting. Does not ignore configuration or force symbol resolution off. |
| `--text` | In explicit `single` mode, keep Text when the first text input exceeds 150,000 lines. Does not override an explicit `--no-text-view`. |
| `-c BASE` / `--compare BASE` | Add Compare. `BASE` must be a file; pass the current trace as a positional input or with `--uftrace`. See [compare two uftrace recording directories](uftrace.md#compare-two-uftrace-recording-directories). |
| `-n` / `--dry-run` | Print the generated `funcgraph` command without generating or opening a report. |
| `-h` / `--help` | Show help. |

Subcommands:

| Argument | Meaning |
| --- | --- |
| `init NAME` | Create or update a preset. The default path is `~/.config/funcgraph/config.ini`; override it with `FG_CONFIG`. Only supplied keys are updated. |
| `init --default` | Set this as the default preset for the wrapper. |
| `init --vmlinux`, `--kernel-src`, `--module-dirs`, `--module-srcs`, `--path-prefix`, `--btf` | Save the corresponding [funcgraph](#funcgraph) symbol, path and type options. `init` accepts one value per option; quote a list of paths as a single argument. |
| `init --base-url`, `--source-browser`, `--source-browser-rev`, `--source-url`, `--source-rev`, `--overhead` | Save the corresponding source, revision and overhead options. Setting `--source-browser` without `--base-url` clears the preset's previous custom link base. |
| `init --report-mode`, `--sidecar-threshold`, `--windowed-compression` | Save the corresponding output options. |
| `init --cross-compile PREFIX` | Save a `CROSS_COMPILE` toolchain prefix. An existing environment variable takes priority. |
| `init --llvm VALUE` | Save the `LLVM` toolchain selection. An existing environment variable takes priority. |
| `init -h` / `init --help` | Show preset-editing options. |
| `presets` | List presets; `*` marks the wrapper's default. No options required. |

`fgreport kernelshark [OPTIONS] [TRACE.dat]` opens the [optional native desktop build](../integrations/kernelshark/README.md) without creating an HTML report. Omit the path to show the start page. To open `trace.dat` in the current directory directly, pass its name explicitly.

If your Linux x86_64 wheel [includes KernelShark](../integrations/kernelshark/README.md#check-which-wheel-you-have--核对-wheel-内容), the installed command uses it without registration. Otherwise, run `./start /path/to/trace.dat` in the extracted archive or [register the archive for the installed command](../integrations/kernelshark/preview-guide.en.md#use-an-installed-fgreport-from-any-directory). An explicit `--checkout` overrides either choice for one launch. In a built checkout, use its own `./fgreport`. See [`Bundled KernelShark is unavailable`](../integrations/kernelshark/README.md#bundled-kernelshark-is-unavailable).

| Argument | Meaning |
| --- | --- |
| `-p NAME` / `--preset NAME` | Select a startup preset instead of `FG_PRESET` or the configured default. |
| `-P` / `--no-preset` | Start without selecting a preset; base configuration can still apply. |
| `--config FILE` | Override `FG_CONFIG` or the default configuration file. |
| `--checkout DIR` | Override the packaged or registered KernelShark build. Pass the built checkout or extracted archive root, not `build/kernelshark/`. |
| `--session FILE` | Open a named workspace saved by KernelShark (**File → Sessions → Export Session**). Do not pass a trace, `--restore-last-session`, or desktop registration options. The session references the original recordings by absolute path and modification time; see [how to restore a referenced recording](../integrations/kernelshark/preview-guide.en.md#restore-a-recording-referenced-by-a-session). |
| `--restore-last-session` | Reopen the last workspace. If no session was saved, show the start page. Do not pass a trace or combine this with desktop registration. |
| `--install-desktop` | Add or refresh the current user's application menu entry, including **Restore Last Session**. When using an external build, also register its directory for installed launchers without a bundled desktop. When using the wheel's desktop, leave any external registration unchanged. Do not pass a trace. With `update-mime-database` and `update-desktop-database`, also registers **Open With** for trace-cmd recordings by file signature. Explicit `--config`, `--preset` or `--no-preset` apply only to the shortcut. |
| `--uninstall-desktop` | Remove the current user's desktop integration and forget the registered directory. Does not require a build and does not accept trace, config or preset options. |
| `-h` / `--help` | Show launcher options. |

## fgcapture

`fgcapture [MODE] [OPTIONS] [-- COMMAND ARGS...]`. Default kernel mode forwards arguments to `fgcapture.sh`. Kernel and mixed capture require root and tracefs; user mode needs suitable instrumentation and uftrace, not tracefs. Start with a short, repeatable workload and a small set of events. See the [capture guide](capture.md) for complete examples.

Kernel text and mixed capture refuse to record when `tracing_on` is not `0`; they do not take over existing sessions. `--raw` uses a separate instance.

| Argument | Mode and meaning |
| --- | --- |
| `--kernel` | Optional: kernel mode is the default. Record a kernel function graph as text without rebuilding the target application. |
| `--user` | Record user space only to a uftrace directory. |
| `--mixed` | Record user and kernel functions and available scheduling and exec/exit events in one run, to a uftrace directory. |
| `-- COMMAND ARGS...` | Run the target with these arguments; required for user/mixed. Kernel mode limits function tracing to the command and its children, but this does not automatically PID-filter extra events. |
| `-o FILE` | Kernel text destination, default `./ftrace.txt`. Kernel mode only accepts the short spelling. |
| `-o DIR` / `--output DIR` | New user/mixed recording directory, default `user.data` / `mixed.data`; refuses to overwrite. Capture evidence goes into a sibling directory with `.fgcapture` appended to the name. |
| `-d SECONDS` | Kernel only. Record for this long when no command is given; defaults to 1 second. |
| `-p PID[,PID]` | Kernel only. Limit function tracing to these PIDs, not the extra event stream. |
| `-g FUNC[,FUNC]` / `--graph LIST` | Select kernel call-tree roots. Kernel mode uses `-g`; mixed also accepts the long form and defaults to architecture-specific syscall roots. |
| `-n FUNC[,FUNC]` / `--notrace LIST` | Exclude kernel call trees rooted at these functions. Kernel mode uses `-n`; mixed also accepts the long form. |
| `-b KB` | Per-CPU buffer size for kernel and mixed modes, default 16,384 KiB. Not used in user mode. |
| `--kernel-depth N` | Maximum kernel call depth in mixed mode, default 8. Not a kernel-script option. |
| `--args` / `--no-args` | Request arguments by default. Disabling leaves kernel retval/retaddr available, disables automatic user arguments and returns, and also disables kernel args in mixed mode. |
| `--sched` | Enable available scheduling and exec/exit events in kernel mode, enabled by default in mixed mode. In user mode, request native perf scheduling records. |
| `--no-sched` | Disable scheduling in user/mixed; mixed still keeps available exec/exit records. For the kernel script, omit `--sched` instead. |
| `-e SELECTOR` / `--event SELECTOR` | Add a trace event in kernel/mixed, repeatable. Use `SYSTEM:EVENT`, a whole `SYSTEM` or a quoted glob such as `'kvm:kvm_*'`. |
| `--uftrace-bin PATH` | Override recorder auto-selection for user/mixed only. |
| `-A SPEC` / `--argument SPEC` | Forward an additional argument specification to uftrace in user/mixed; repeatable. |
| `-R SPEC` / `--retval SPEC` | Forward an additional return specification to uftrace in user/mixed; repeatable. |
| `--calibrate` | Kernel only. Run tracing overhead calibration and write the result into the text header for use by the report. |
| `--keep` | Kernel only. Do not restore the previous tracefs settings. Avoid for routine capture. |
| `-h` / `--help` | Show Python entry-point help. Use `fgcapture.sh --help` for kernel options. |

`fgcapture.sh` retains this kernel interface, accepts `-e` / `--event` (including `--event=SELECTOR`), and delegates `--user` / `--mixed` to `fgcapture`. The kernel script accepts the `FG_TRACEFS` environment override; mixed mode locates tracefs separately.

Kernel text capture can return `0` after writing the file even when the workload reports a nonzero status in `command exited with N`. See [how to check what was saved](capture.md#check-what-was-saved-after-a-capture-error).

### Binary kernel capture

After a nonzero exit, [check whether this run saved a `.dat`](capture.md#check-or-retry-a-raw-capture) before running capture again.

| Argument | Meaning with `fgcapture --raw` |
| --- | --- |
| `--raw` | Save a `trace.dat` instead of text. Records system-wide scheduling and available wakeup, blocked-reason, exec and exit events by default. Requires root, tracefs instances and `trace-cmd`. |
| `-o FILE` / `--output FILE` | New destination, default `trace.dat`; never overwrites. |
| `--open-kernelshark` | Check the bundled KernelShark build before requesting elevation, then open the saved trace as your desktop user. Run without `sudo` from a graphical session. Omit this flag to record only; a nonzero capture or workload status skips the launch. |
| `-d SECONDS` | Time to record without a command (default 1; accepts decimals). |
| `-- COMMAND ARGS...` | Alternative to `-d`; the command runs with the capture process's privileges and sets duration, not a PID filter. A failed workload keeps a successfully exported trace and returns the workload status. |
| `-b KB` | Ring buffer size per CPU in KiB; defaults to the kernel's instance size. A full buffer can overwrite older entries. |
| `-e SELECTOR` / `--event SELECTOR` | Add a kernel tracepoint, subsystem or quoted glob; repeatable. |
| `--function-graph` | Also record function calls; requires `-g` and per-instance kernel graph controls. No top-level fallback. |
| `-g FUNC[,FUNC]` / `--graph LIST` | Select function-graph roots by name or glob. |
| `--kernel-depth N` | Maximum graph depth (default 8); only with `--function-graph`. |
| `--trace-cmd-bin PATH` | Use a specific recorder instead of `trace-cmd` on `PATH`. |
| `-h` / `--help` | Show raw capture help. |

## funcgraph

The underlying converter. Unlike `fgreport`, it doesn't automatically enable Timeline, folding or filtering. Pass these options after `--` on `fgreport` instead of switching entry points if you only need an override.

| Input and configuration | Meaning and defaults |
| --- | --- |
| `TRACE ...` | ftrace text, a trace-cmd container or FuncGraph JSONL. Decompresses `.gz`, `.xz`, `.lzma`, and `.bz2` files by suffix; `-` reads uncompressed data from stdin. Multiple text inputs can be merged by time. |
| `--input-format auto/text/raw/uftrace` | Choose the primary input format; default is `auto`. The `uftrace` file format means FuncGraph JSONL, not a recording directory. The `--compare` baseline is auto-detected; [check both files separately](raw-input.md#require-original-containers-on-both-sides) if both must be binary. |
| `--uftrace DIR` | Decode a recording directory with patched uftrace, instead of positional input. |
| `--uftrace-bin PATH` | Override the recorder executable; defaults to the bundled executable, then uftrace on PATH. |
| `--raw-instance NAME` | Choose a named trace-cmd buffer, including for the Compare baseline. Pass `--raw-instance=` to ignore the configured name and [restore automatic selection](raw-input.md#select-a-recording-buffer). |
| `--config FILE` | Use this INI, otherwise look for `./funcgraph.ini` then `~/.config/funcgraph/config.ini`. |
| `--preset NAME` | Load `[preset NAME]` from the INI. Explicit options override preset values. |
| `--no-config` | Ignore configuration files. |
| `--verbose` | Print additional parsing and diagnostic information. |
| `-h` / `--help` | Show help. |

| Output and views | Meaning and defaults |
| --- | --- |
| `--output PATH` | Output HTML or a dedicated report directory, default `ftrace_viz.html`. The parent directory must exist. |
| `--report-mode MODE` | `single`: one HTML with Full Text; `single-windowed`: offline HTML with on-demand Text; `sidecar`: split resources in a directory; `auto`: choose split resources by threshold. Explicit modes other than `single` require `--timeline`. `single-windowed` still opens Text if no Timeline data remains. If omitted, output offline HTML, automatically gzip-windowed with Timeline and at least 75,000 Text rows. |
| `--windowed-compression none/gzip` | Compression for embedded Text and sources in `single-windowed`. Defaults to gzip at 75,000 Text rows after filtering, otherwise `none`. Use `none` if your browser does not support `DecompressionStream`. |
| `--sidecar-threshold BYTES` | Required for `auto`. Split only when the full, uncompressed UTF-8 HTML is **larger** than this nonnegative byte count. This is not the input file size. |
| `--timeline` | Add a task/CPU Timeline. |
| `--enable-fold` | Enable folding of paired calls in Text. |
| `--filter` | Enable interactive filtering (CPU, PID, event type and other fields) without reducing saved report data. |
| `--compare BASE_TRACE` | Add a per-function comparison against an existing baseline file. |
| `--export FILE.json/FILE.csv` | Export multiple metrics in JSON or per-function statistics in CSV. With `--compare`, this exports only Current, not deltas. [Verify both outputs before using them](examples.md#check-whether-compare-and-export-both-succeeded). |
| `--no-text-view` | Omit per-line Text; needs Timeline or Compare. Also skips normal source resolution unless requested. |
| `--text-view` | Keep Text even if configuration or a preset disables it; can be passed after `fgreport … --`. |
| `--keep-source` | With `--timeline --no-text-view`, keep resolved source and inline frames for Timeline. |
| `--overhead CHILD_NS[,SELF_NS]` | Set overhead correction in nanoseconds per child call and per call itself. Defaults to the capture header's calibration when present; does not rewrite recorded timing. |

| Conversion-time filter | Meaning |
| --- | --- |
| `--pid PID[,PID]` | Keep selected tasks by PID. For trace-cmd scheduling records, see [how to keep wait evidence](raw-input.md#keep-wait-evidence-when-focusing-on-one-pid). |
| `--comm RE[,RE]` | Select tasks with regular expressions on `comm`. |
| `--cpu N[,N]` | Select call trees by the CPU at entry; descendants or exits may still appear on other CPUs after migration so the call tree stays intact. |
| `--time-range START:END` | Keep whole call trees by root entry time, not by interval overlap. Use absolute seconds or offsets from the first input timestamp, e.g. `+2ms:+5ms`. Either endpoint can be omitted. This option does not exclude [roots with no entry timestamp](examples.md#why-trimming-doesnt-work-without-timestamps). |
| `--graph RE[,RE]` | Keep call trees rooted at matching functions. |
| `--notrace RE[,RE]` | Drop call trees rooted at matching functions. |

These filters apply to ftrace text and decoded trace-cmd input, not uftrace directories or JSONL. Compare uses the same conditions on both sides. Clearing browser filters won't restore omitted data. Try the [filtering and trimming walkthrough](examples.md#choose-between-find-filter-and-trimming) before generating a smaller report.

| Initial view (keeps all report data) | Meaning |
| --- | --- |
| `--initial-timeline-range START:END` / `--initial-timeline-range fit` | Open the report on Timeline. Use two timestamps in the shared absolute trace clock, such as `1200ns:2600ns`, or `fit` for the overview. Without a shared absolute clock, a requested interval warns and falls back to the overview. Does not filter events. Requires `--timeline`. See the [viewport example](examples.md#open-a-report-at-a-specific-interval). |
| `--initial-timeline-color context/function/cpu` | Open Timeline with this slice coloring. The browser can change it without filtering any events. Defaults to Context if omitted or CPU data is unavailable. Requires `--timeline`. |
| `--initial-timeline-cpu N` | Initially show calls entered on CPU N and waits that switched out on CPU N. Choose **All CPUs** in Timeline **Tools** to clear it. Unlike `--cpu`, this does not discard data. Requires `--timeline`. |
| `--initial-timeline-depth N` | Initially show calls through recorded depth N (inclusive; the root is depth 0). Deeper calls stay in the report and waits remain visible. Choose **All levels** in Timeline **Tools** to clear it. Requires `--timeline`. |
| `--initial-raw-call CPU:OFFSET` | Open Timeline with the call at the given trace-cmd entry record selected. KernelShark fills this in for **Open with selected call**. Requires `--timeline` and one trace-cmd container. Does not change the opening zoom or match by name if the record is absent. |
| `--initial-raw-wait OUT,IN,WAKE,PHASE` | KernelShark fills this in for **Open with selected wait phase**. Supply the exact switch-out, switch-in and wake records as `CPU:OFFSET`; use `-` when no wake was recorded. `PHASE` is `off-cpu` (before wakeup, or the entire wait without a wake) or `runnable` (wakeup to resume). Requires `--timeline` and one trace-cmd container. Missing or filtered-out records do not match a different wait. |

| Source, symbols and types | Meaning and defaults |
| --- | --- |
| `--vmlinux FILE` | ELF matching the recorded kernel, for source, links and default BTF. Optional for replay. |
| `--kernel-src DIR` | Local kernel source root. |
| `--user-src DIR` | Local source root for recorded user source. [Choose it from the recorded path](uftrace.md#choose-the-user-source-root); it does not rewrite absolute paths. |
| `--module-dirs DIR ...` | Search these directories for kernel `.ko` files. |
| `--module-srcs DIR ...` | Kernel module source roots. |
| `--auto-search` | Also search common module locations. |
| `--path-prefix PREFIX ...` | Strip alternate build-time prefixes for kernel/module source paths. Does not remap uftrace user-source paths. |
| `--entry-offset N` | Add a byte offset to the function entry address, default 0, for builds with instrumented entries. |
| `--fast` | Use the `fastfaddr2line` implementation for `vmlinux` resolution; requires `pyelftools`. |
| `--use-external` | Force the kernel tree's external `faddr2line`; `--fast` wins if both are set. |
| `--highlight-code` | Highlight embedded C source; requires Pygments. |
| `--func-links` | Link resolvable function names to source locations. |
| `--source-browser github/elixir` | Select how online source links are constructed; defaults to GitHub. |
| `--source-browser-rev REV` | Online link tag, branch or commit; defaults to GitHub `master` or Elixir `latest`. Does not select embedded source. |
| `--base-url URL` | Custom online source link base, overriding the built-in browser URL. |
| `--module-url URL:MOD1,MOD2` | Set an online base for the selected modules; repeatable. |
| `--source-url TEMPLATE` | Fetch embedded source using a URL template with `{path}` and optional `{rev}`. |
| `--source-rev REV` | Fill the URL template revision; without `--source-url`, use `git show REV:path` from `--kernel-src`. |
| `--source-cache DIR` | Cache directory for fetched sources, default `~/.cache/funcgraph/src`. |
| `--tail-calls` | With `--timeline`, `--vmlinux`, `pyelftools` and objdump, supplement the report with static tail-jump evidence, not proof that the jump executed. |
| `--btf FILE ...` | Supply raw BTF or ELF files containing BTF; by default, use available BTF from the kernel and resolved modules. |
| `--no-btf` | Disable BTF; fall back to numeric return-value heuristics. |

## fgview

| Argument | Meaning |
| --- | --- |
| `REPORT` | An existing HTML file or a dedicated report directory containing `index.html`. A plain HTML can normally be opened directly in the browser. |
| `--port PORT` | Listen on this loopback port; default `0` selects an available port. |
| `--open` | Open the default browser; otherwise only print the URL. |
| `--version` | Print the FuncGraph version. |
| `-h` / `--help` | Show help. |

Serve only the report path, not your whole workspace or source tree. Press `Ctrl+C` to stop.

## fguftrace

`fguftrace [COMMAND OPTIONS...]` forwards arguments unchanged to the bundled uftrace or, if not bundled, the executable on PATH. Use `fguftrace --help` for general help, `fguftrace record --help` or `fguftrace dump --help` for command-specific options, and `fguftrace --version` for the version. See [uftrace integration](uftrace.md) for FuncGraph's patched export options, including `dump --fgraph --srcline -d DIR`. Normal report generation handles the export for you. `--uftrace-bin PATH` belongs to `fgcapture`, `fgreport` and `funcgraph`, not this launcher.

## fastfaddr2line

Standalone source-address resolver; most users access it through `funcgraph --fast` or `fgreport`.

| Argument | Meaning |
| --- | --- |
| `EXECUTABLE` | ELF to resolve against, default `vmlinux`. |
| `ADDRESS ...` | A function name, `func+0xOFFSET` or `func+0xOFFSET/0xLENGTH`, e.g. `vfs_read+0x10/0x100`. |
| `-e FILE` / `--exe FILE` | Can override the ELF when placed after `<ELF> <queries...>`; it does not replace the leading ELF positional, which would still consume the first query. Prefer the positional form alone. |
| `-f` / `--functions` | Compatibility flag; function names are already shown by default. |
| `-s` / `--basenames` | Show file basenames instead of paths. |
| `-i` / `--inlines` | Compatibility flag; inline frames are already requested by default. |
| `-p` / `--pretty-print` | Compatibility flag; human-readable output is already the default. |
| `-l` / `--list` | Show source context instead of the normal location listing. |
| `-C` / `--demangle` | Accepted, but currently does not enable C++ name demangling. |
| `-v` / `--verbose` | Enable detailed logging. |
| `--path-prefix PREFIX` | Map build-time source prefixes; repeatable. |
| `--module-srcs DIR` | Add module source roots; repeatable. |
| `--entry-offset N` | Add a byte offset to function entries, default 0. |
| `-h` / `--help` | Show help. |
