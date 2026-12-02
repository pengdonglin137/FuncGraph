# FuncGraph desktop preview: first run

This Linux x86_64 preview includes KernelShark, the FuncGraph plugin, a trace-cmd decoder, and synthetic recordings. It is not a Python wheel. You can open a demo without installing or compiling the app, recording a trace, or using `sudo`. The archive's Chinese guide is `打开说明.md`.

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

The example uses bundled source and DWARF. In addition to the desktop runtime, it needs `addr2line` (binutils) and `pyelftools` in the `python3` environment. It does not need your kernel image or preset.

## Open your own recording

```bash
./start /path/to/trace.dat --no-preset
```

Use the path to a trace-cmd container. For ftrace text, uftrace directories, or JSONL, use the [HTML reporting workflow](https://github.com/pengdonglin137/FuncGraph#already-have-a-trace-generate-a-report-directly). A scheduling-only `.dat` can show events and waits, but it does not contain function calls. Press `Ctrl+K`, find a task or PID, and choose **Open FuncGraph Timeline**. If you have a CPU result selected, choose a task instead.

For source, use a [kernel preset](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark#kernel-preset--内核预设) with the matching image and source tree. To share the analysis, choose **HTML report…** (in **View** if the toolbar button doesn't fit), set **Output** to **Save as…**, and click **Generate Report**. Review arguments, file paths, and source before sharing.

## If something does not start

| Symptom | Next step |
| --- | --- |
| No window, a missing library, or a Qt platform error | Run `./start --app` in a terminal in your Linux graphical session and read the first error. The host needs compatible Linux libraries, Python 3.8+, Qt 5, OpenGL/GLUT, and json-c. The archive bundles its decoder, not a complete desktop runtime. Do not start the viewer with `sudo`. |
| You want to check that the archive was fully extracted and the launcher and plugin are present | Run `./start --app --check-launch`. It checks launch files without opening a window. It does not prove that the Qt runtime or graphical session works. |
| The ordinary demo opens but the inline demo lacks source | Check terminal errors, `addr2line`, and whether `python3` can import `pyelftools`. Make sure you extracted the whole `Demo/Inline` directory. |
| A recording opens, but a task has no complete calls | Run `./start --empty-task-demo` and choose **Try PID 42** to see the difference. For your own trace, check the selected task, buffer, and capture settings. Scheduler events alone do not include `function_graph` calls. |

For more practice, press `?` in Events, Call Tree, or the timeline for shortcuts in that view. Use `Ctrl+Shift+P` to search for commands. See the [desktop integration reference](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark) for more controls, presets, and build options.
