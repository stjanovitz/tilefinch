# Dashboard compatibility check

This page is for developers checking that dashboards built with common
JavaScript frameworks render the same in a libtilefinch packaged application.

[Install the SDK](../../../docs/libtilefinch/GETTING_STARTED.md#1-build-and-install)
with a preset that includes the application bridge, such as
[`library-panel`](../../../docs/libtilefinch/MODULES.md#choose-a-preset).
From this directory with Node and npm installed, set SDK to its absolute prefix:

```sh
npm ci --ignore-scripts --no-audit --no-fund
npm run build
cmake -S . -B out/client -DCMAKE_PREFIX_PATH="$SDK"
cmake --build out/client
ctest --test-dir out/client --output-on-failure
python3 check.py out/client/check-panel 2048
```

Only the dependency install requires the network. The framework bundles are
generated test inputs, not installed SDK assets. Run the native client against
the same library revision for all five cases. Each fresh process runs an
800×480 local managed app with a 16 MiB context. Three bridge samples then
one real pointer tap alternate the light every operation. The Details button
pushes a history entry and Back uses history traversal. C checks the changed
light, records elapsed host microseconds, then hashes the whole ready frame.
Python compares each hash against vanilla JS, including the numerical reading
and current heading. A missed frame, application error, mismatch or retained
context allocation fails the run. Raw rows under out/ contain action, index,
hash, elapsed microseconds, steps, live and peak context charges in bytes.

This measures host work with simulated 16 ms ticks and no sleep or scanout.
The HTML and compiled scripts are read before timing; their host buffers are
outside the context budget. Compare like machines and builds. This exercises
client rendering and same-document navigation, not SSR or general compatibility.
