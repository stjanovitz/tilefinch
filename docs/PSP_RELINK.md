# Rebuilding with replacement PSP libraries

Use the **Source code** download on the same Tilefinch release together
with the **relink** ZIP. See `BUILD.txt` in the latter for the public tag,
release sequence, toolchain revisions and upstream sources. These are
development files, not Memory Stick assets.

The PSP browser and launcher link pthread-embedded (LGPL; see
`pthread-embedded/COPYING.LIB`). The included library source is unmodified.
You may change the library, relink and run your local build, and debug your
changes. Tilefinch's license preserves these rights regardless of revenue.

The optional XMB plugin is a separate PRX, not linked into the browser.
Its Tilefinch source files (`src/psp_xmb_redirect.c`,
`src/xmb_redirect_policy.c`, `internal/include/tilefinch/xmb_redirect_policy.h`)
are MIT. For the linked plugin observe GPLv3; see `psp-cfw-sdk/COPYING`.
Only the relevant upstream CFW kernel import source, headers and build
files are included here, not unrelated precompiled libraries. The plugin
target and packaging rules are in `cmake/TilefinchTargets.cmake`.

## Steps

1. Install a compatible [PSPDEV](https://github.com/pspdev/pspdev)
   toolchain with the PSP CFW SDK. Use a **disposable copy** for all the
   steps below: they replace libraries and headers in that copy. Extract
   the release source and the relink ZIP into different fresh directories.
2. Make any desired library edits in the extracted relink directory.
   Run the following **from that directory**:

```sh
export PSPDEV=/absolute/path/to/disposable/pspdev
export PATH="$PSPDEV/bin:$PATH"
make -C pthread-embedded/platform/psp install DESTDIR="$PSPDEV/psp"
make -C psp-cfw-sdk/src/SystemCtrlForKernel
cp psp-cfw-sdk/src/SystemCtrlForKernel/libpspsystemctrl_kernel.a "$PSPDEV/psp/sdk/lib/"
cp psp-cfw-sdk/include/*.h "$PSPDEV/psp/sdk/include/"
```

3. From the extracted Tilefinch source root, follow `docs/DEVELOPMENT.md`
   for host build prerequisites. Set `SEQUENCE` to the release sequence
   in `BUILD.txt`. The build fetches pinned dependencies. The normal PSP
   preset uses the checked-in public update root. No private signing
   materials, performance profiles or captured pages are needed.

```sh
./scripts/fetch-psp-transport-deps.sh
cmake --preset psp -DTILEFINCH_RELEASE_SEQUENCE="${SEQUENCE:?set release sequence}" \
  -DTILEFINCH_PSP_ENABLE_SWDEC_COMPONENT=OFF
cmake --build build-preset-psp --target tilefinch-psp-install-tree -j4
```

4. Use `build-preset-psp/tilefinch-install/Tilefinch` as a fresh local
   installation following the project README. Back up an existing
   installation first. Do not put this build in an official signed update
   slot. The XMB plugin is optional; see the README for installation.
   Rebuild in fresh directories after further changes. The rebuilt app
   need not match the optimized release byte for byte.
