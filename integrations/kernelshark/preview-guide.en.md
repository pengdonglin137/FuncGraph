# FuncGraph desktop preview: first run

This Linux x86_64 preview includes KernelShark, the FuncGraph plugin, a trace-cmd decoder, and synthetic recordings. It is not a Python wheel. After installing the host runtime, launch the viewer as your regular desktop user, without `sudo`. The archive's Chinese guide is `打开说明.md`.

## Before you start

- **Want a preview without installing anything?** Open `离线交互报告.html` from the extracted archive in a browser. It needs no Qt, decoder, or server. For your own `.dat`, see [convert a trace-cmd recording to HTML](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/raw-input.md#quick-start).
- **Want the native viewer?** The release archive is built and tested on **Ubuntu 24.04 x86_64** and requires a graphical desktop. Ubuntu 22.04 cannot launch this build; the filename only identifies the architecture, not compatibility with every Linux distribution. Use a compatible desktop or [build on your target system](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark#build-the-bundled-ui--构建仓库自带的界面).

On Ubuntu 24.04, install any missing runtime packages before running `./start`:

```bash
sudo apt install python3 libqt5widgets5t64 libqt5network5t64 libglut3.12 \
    libglu1-mesa libjson-c5 fonts-freefont-ttf
```

## One minute: open a demo and inspect a call

Extract the whole archive and start it from `FuncGraph-Desktop-Preview`. Run the other commands in this guide from the same directory:

```bash
tar -xzf FuncGraph-Desktop-Preview-linux-x86_64.tar.gz
cd FuncGraph-Desktop-Preview
./start
```

1. Select `read_value` in **FuncGraph Timeline**. If the slice is too narrow, zoom in. Hover to read a complete name instead of relying on the label.
2. Read about this invocation in **Selection Details**, then switch to **Call Tree** to see how it is nested. To check the underlying recording, return to the details and use **Events → Entry event** or **Return event**.
3. To view the same demo without running the desktop app, open `离线交互报告.html` from the archive directly in a browser. No local server is needed.

## Exercise 1: make Events follow the timeline

```bash
./start Demo/events-browsing.dat --no-preset
```

1. Right-click the time ruler and select **Follow timeline in Events**. The **Events** time menu also offers **Follow visible timeline**.
2. Put the pointer over the timeline. Hold `Ctrl` and scroll to zoom, or hold `Shift` and scroll to pan. **Events** lists matching events in the visible time range. Hovering over an in-range row draws a line on the timeline without changing the selection or A/B markers.
3. To keep this time range for reference, select **Capture visible range** instead. Later zooming won't change that range. **All time** removes only the time restriction, not CPU, event type, or task filters. **Move timeline** works the other way: it controls whether selecting an event moves the timeline, not whether the table follows it.

In Events, press `C` to return to the selected event. If the table is narrow, use **Tools → Show all columns** and scroll horizontally for the complete fields. If the visible window has no matches, check whether other filters are still active.

## Exercise 2: jump from an inline slice to source

```bash
./start --inline-demo
```

The demo selects `read_value` and shows its caller source. In **Source**, click **Inline tracks** (under **More** in a narrow pane). Select `prepare` or `decode` in the timeline and check that the source pane jumps to the corresponding line. Inline frames are source context recovered from debug information, not separately recorded calls. Do not count them as extra calls.

The example uses bundled source and DWARF. In addition to the desktop runtime, it needs `addr2line` and `pyelftools` in the `python3` environment used by the launcher. It does not need your kernel image or preset. On Ubuntu 24.04:

```bash
sudo apt install binutils python3-pyelftools
```

## Open your own recording

```bash
./start /path/to/trace.dat --no-preset
```

Use the path to a trace-cmd container. For ftrace text, uftrace directories, or JSONL, use the [HTML reporting workflow](https://github.com/pengdonglin137/FuncGraph#already-have-a-trace-generate-a-report-directly). A scheduling-only `.dat` can show events and waits, but it does not contain function calls. Press `Ctrl+K`, find a task or PID, and choose **Open FuncGraph Timeline**. If you have a CPU result selected, choose a task instead.

For source, use a [kernel preset](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark#kernel-preset--内核预设) with the matching image and source tree. To share the analysis, choose **HTML report…** (in **View** if the toolbar button doesn't fit), set **Output** to **Save as…**, and click **Generate Report**. Review arguments, file paths, and source before sharing.

## If something does not start

| Symptom | Next step |
| --- | --- |
| `GLIBC_… not found` or `GLIBCXX_… not found` | The host's system libraries are too old for this build. Use a compatible system or rebuild on the target; do not replace system libraries or create compatibility symlinks. |
| Missing `libglut.so.3.12`, `libGLU.so.1`, or `FreeSans.ttf` on Ubuntu 24.04 | Install the runtime packages in [Before you start](#before-you-start), then run `./start --app` to see any remaining error. |
| Qt cannot connect to a display or initialize its platform plugin | Run `./start --app` from a terminal inside your graphical session as your regular user. A headless SSH session does not provide a desktop; use the HTML report instead. |
| Want to check the extracted launcher and plugin files | Run `./start --app --check-launch`. It checks launch files without starting Qt. Passing it does not prove the host can open the GUI. |
| The ordinary demo opens but the inline demo lacks source | Check terminal errors, `addr2line`, and whether `python3` can import `pyelftools`. Make sure you extracted the whole `Demo/Inline` directory. |
| A recording opens, but a task has no complete calls | Run `./start --empty-task-demo` and choose **Try PID 42** to see the difference. For your own trace, check the selected task, buffer, and capture settings. Scheduler events alone do not include `function_graph` calls. |

For more practice, press `?` in Events, Call Tree, or the timeline for shortcuts in that view. Use `Ctrl+Shift+P` to search for commands. See the [desktop integration reference](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark) for more controls, presets, and build options.
