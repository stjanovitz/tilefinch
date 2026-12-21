# Compare libtilefinch build presets

This page is for developers choosing a
[libtilefinch SDK preset](../../docs/libtilefinch/MODULES.md#choose-a-preset)
who want to compare them on their own host.

For identical application updates across vanilla JS, React, Preact, Vue
and Svelte, run the separate [framework comparison](frameworks/README.md).

From the repository root on macOS or Linux with /proc, install the
[SDK build prerequisites](../../docs/libtilefinch/GETTING_STARTED.md#1-build-and-install)
and run:

```sh
python3 benchmarks/libtilefinch/run.py --output build-dashboard-results
```

Choose a new output directory for each run. The command builds the four
[SDK presets](../../docs/libtilefinch/MODULES.md#choose-a-preset) in
separate temporary trees and installs each stripped library. Initial
configuration needs network access for pinned dependencies. No display,
network connection or application bundle is needed at measurement time.

- Use `-j 4` to limit compile jobs, or `--rounds 4` for a smoke check.
  `--rounds` takes a multiple of four from 4 to 600; the default is 24.
  One round runs each preset in a new process.
  Each block of four rounds balances every position, after one discarded
  warm-up per preset. The default covers all 24 orders.
- Read `report.md` for the comparison. `samples.json` records build options,
  binary hashes, API version and feature masks, the common RGB565 frame
  hashes, and raw timings, waits, step counts and bytes. Record the source
  revision separately if running from an archive. Use an otherwise idle
  machine with consistent power settings, and repeat a run before acting
  on small differences. CTest checks the analysis, not timing thresholds.

## What the numbers mean

The same C executable uses the installed view API to load a local 800×480
HTML dashboard with JavaScript, DOM and Canvas 2D in a 16 MiB context.
The minimal SDK has no application bridge, so this deliberately compares
the common rendering path, not the cost of calling a native service.
Each run switches circuits 64 times with pointer down/up events. Both
a status light and a chart must show the requested color in a ready frame.
The runner also compares complete frame checksums outside the timed
intervals, verifies the loaded library and checks for zero context charges
and views after closing the dashboard.

- **Size** counts the stripped installed shared object once, plus the
  identical client including its embedded page. It excludes other shared
  libraries, SDK headers, licenses and debug files. This isn't the total
  size of a deployable OS image.
- **RAM** reports the whole process's resident high water mark through
  the last interaction (Linux VmHWM, macOS resident_size_max) and the
  SDK's peak context charge separately. RSS can include shared mappings;
  the budget excludes fixed control blocks and system allocations. Do not
  add the numbers, or compare RSS across operating systems as if it were
  private physical memory.
- **Startup** starts just before launching the process or at entry to
  `main`. Both use the system monotonic clock and end at the first verified
  frame, not process exit. This measures fresh processes with warm files,
  not a cold boot.
- **Input** starts immediately before pointer down and ends at verified
  rendered feedback. The host wakes on input and respects the SDK's next
  wake-up time between steps. Sleep time is included and also recorded
  separately. The first tap is reported separately and included in the
  pooled distribution. This excludes finger dwell, device event delivery,
  display transfer and scanout; it is not a glass-to-glass measurement.

Run on the intended target for sizing decisions. Neither the PSP build
nor an emulator is involved.
