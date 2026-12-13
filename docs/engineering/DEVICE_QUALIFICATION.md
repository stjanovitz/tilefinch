# Device qualification

Tilefinch has three materially different execution environments. Every result
must name the environment which produced it.

| Evidence tier | Proves | Cannot prove |
|---|---|---|
| host Release/sanitizer tests | parser, layout, policy, demux, reducers, allocation, deterministic pixels | PSP ABI cost, SDK behavior, Media Engine output, cache coherency |
| PSP EBOOT under PPSSPP | Allegrex build, target wiring, native chrome/raster paths, controller and emulated SDK flow | real AVC output, WLAN timing, Memory Stick latency, hardware caches |
| physical PSP-3000 | firmware modules, Media Engine pixels/audio, WLAN, DMA/cache maintenance, fragmentation and cadence | no lower tier may substitute for it |

Use `PASS`, `PARTIAL`, and `UNTESTED` according to that table. A PPSSPP media
run is necessarily `PARTIAL` because the emulator does not implement the
firmware decode path Tilefinch uses, nor the Media Engine takeover the
optional software decoder performs.

## Why the tiers remain separate

- Host video uses a substitute backend. The PSP firmware path uses
  `sceMpeg*`, `sceAudiocodec`, DMA, and GE presentation; the optional software
  path takes over the Media Engine with a user-built decoder PRX and publishes
  RGB565 pictures through the same player
  ([route selection](MEDIA_PIPELINE.md#route-selection)).
- PPSSPP accepts some module, pointer, cache, and timing combinations which
  physical firmware rejects.
- A settled screenshot cannot reveal flicker, stale chrome, input latency,
  buffering cadence, or a bad provisional frame.
- Host milliseconds are comparative CPU evidence, not a calibrated 333 MHz
  clock.
- A successful syscall attempt is not a successful outcome; device counters
  record returned status and observed output.

The goal is not to make every edit wait on hardware. It is to assign each
risky boundary the smallest target-native test capable of proving it.

## PSP boundary contracts

### Threads and module loading

Thread state is observed through one PSP wrapper which initializes the SDK
structure size and classifies running, terminal, and query-error results.
Positive timed joins are separate from nonblocking observation; production
code is prevented from calling the fragile forms directly.

Module results are classified per module family. “Already resident” is not the
same as “loaded and owned”: shutdown unloads only modules Tilefinch owns.
Unknown negative results fail closed and retain the exact phase and status in
validation telemetry.

### Network lifecycle

APCTL and the network service rungs are owned by the
[network supervisor](PSP_NETWORK_SUPERVISOR.md). Setup may adopt exact
compatible resident state. Teardown closes transport admission, drains slot
leases, waits for APCTL leave, and unwinds initialized services in reverse
order. It never unloads networking beneath an executing curl or resolver call.

### Media and DMA

Firmware structures have Allegrex-only size and offset assertions. CPU-written
codec inputs receive bounded data-cache writeback before Media Engine access;
DMA/GE readers keep a generation-bearing lease until completion. A timeout
quarantines memory whose reader or writer may still be active.

Codec qualification checks returned module and firmware status, changed output
pixels, audio progress, timestamp ordering, and claimed/staged/displayed frame
identity. An emulator-clean demux/control path is not decoder evidence.

### Memory Stick publication

PSP FAT does not provide POSIX rename-over-existing behavior. Crash-sensitive
writers publish a complete temporary file only after flushing it, and rotate
or remove the explicitly stale generation before rename. A/B records retain
one valid generation through every injected failure point.

The complete write-frequency and recovery contract is in
[Storage](../STORAGE.md).

## Automated target panels

### Media fixture

`validation_media_fixture_auto=1` runs deterministic Baseline 320×240 and Main
640×360 AVC/AAC-LC files through the shipping demux and PSP backend, including
seek, profile change, teardown, and replay. Host tests open the same bytes.
Both fixtures take the firmware path; the software decoder has no embedded
fixture and is qualified on hardware with a user-built component.

```sh
scripts/run-ppsspp-network.sh --media-fixture-test
```

Only hardware may emit a media hardware pass after decoder pixels and audio
actually progress.

Player-chrome qualification covers controls-visible playback, buffering,
seek preview, resolving, and failure panels. Host poisoned-surface tests prove
that the 8888 bridge writes only its declared rectangles and preserves every
pixel outside them. A physical PSP timing comparison should sample hidden and
controls-visible frames through the existing compositing counter, and visual
review should specifically check the bottom bar and its left edge for shimmer
while playback starts, pauses, resumes, and seeks. Host or emulator pixels do
not substitute for that cadence and panel evidence.

### Raster fixture

`validation_raster_fixture_auto=1` renders an embedded atlas through the PSP
font, tile, and RGB565 path. Assertions cover rounded-edge antialiasing,
palette behavior, fallback glyphs, and synthetic italic continuity.

```sh
scripts/run-ppsspp-network.sh --raster-fixture-test --timeout 30
```

The generated frame is a review artifact; structural checks are the automated
verdict.

### Scripted input during work

The live navigation-cancel scenario starts from native HOME, begins an actual
shared-worker navigation, presses Circle while response/parser work is active,
and captures loading, immediate acknowledgement, and settled cancellation.

```sh
scripts/run-ppsspp-input-script.sh \
  --script navigation-cancel-live --runs 2 --allow-network
```

Temporal snapshots first enter a bounded RAM ring and are written after the
run, so storage latency cannot shape the measured response.

For an isolated emulator memory-pressure comparison, set
`PPSSPP_TEST_LIMIT_MB=16` on `run-ppsspp-network.sh` with a captured replay.
The harness validates 12–52 MiB and writes the override only into its
disposable `boot.cfg`; it does not change the device or release preset.
For captures made in a different execution environment,
`PPSSPP_TEST_TRACE_KEYED=1` selects response-keyed replay without changing
the default sequential replay mode.

### PSPLink runs

The preferred physical-device loop serves the PRX, configuration, and logs
through `host0:`. This avoids repeated Memory Stick writes and permits rapid
rebuild/run/collect cycles. See [PSPLink development loop](PSPLINK_DEV_LOOP.md).

For changes to the device view, exercise Wikipedia, Basic view and Back,
search, playback, download cancellation and shutdown. Check input, actual
display output and firmware results. A linked device SDK and passing host
parity tests alone do not establish these behaviors.

Release-style storage paths still require a separate packaged-EBOOT check when
the feature under test depends on Memory Stick semantics.

### File downloads and ZIP installation

Before releasing changes to file downloads or ZIP installation, qualify the
production paths on a physical Memory Stick; host directories and `host0:`
alone do not cover this boundary. Keep test files in an isolated, owned
directory and never execute a downloaded application as part of this check.

- Confirm and complete an HTTPS download; compare its exact length and
  SHA-256 with the expected artifact. Cancelling the save confirmation must
  preserve the incumbent page, scroll and focus without a reload.
- Pause an active transfer, exit normally, restart, and resume with a matching
  validator. Verify exact final bytes and safe restart when a server ignores
  Range or changes its validator.
- Cancel/delete an active download and confirm that its transfer retires and
  only its owned partial file and metadata are removed. Check browsing and
  button responsiveness during transfer and cancellation.
- Exercise insufficient-space admission and a write failure on controlled
  test storage, without filling or damaging unrelated user storage. The item
  must remain retryable, no partial file may be marked complete, and existing
  files must remain unchanged.
- Preview and explicitly install a known test ZIP. Verify the extracted
  lengths/checksums, retained source archive, and complete app folder under
  `PSP/GAME`. Cancel during extraction and verify owned staging cleanup.
- Repeat with an existing destination folder containing a sentinel file.
  Installation must be refused and the folder and sentinel left unchanged.

Record hardware qualification as `UNTESTED` while these checks are deferred;
passing host tests and cross-builds do not make the feature release-qualified.

## Required lifecycle scenarios

Device-sensitive changes select from this matrix:

- cold boot and controlled exit;
- network warmup, foreground demand, cancel during association, and reconnect;
- logical suspend/resume and retained-stack validation;
- page navigation while transport is active;
- media open, startup preroll, playback, buffering, forward/backward seek,
  close/reopen, decoder refusal recovery, and teardown;
- 240p and 360p video, 23.976/24 fps and 30 fps sources;
- software decoder: High-profile and firmware-refused Baseline/Main playback,
  takeover persistence (later streams stay on the software route), the
  432×240 admission refusal after takeover, and suspend/resume detach and
  reattach of the Media Engine;
- voice component admission before and after a media lifetime;
- heavy page plus video near the configured memory boundary;
- signed update trial, health confirmation, rollback, and launcher recovery;
- storage publication and recovery for any changed persistent record.

Physical power-switch and externally controlled AP-loss checks are valuable
platform investigations, but are not automatic release prerequisites unless a
release changes those paths.

## Review rule

Before calling a device boundary covered, record:

1. Which production code path did the test execute?
2. Which dependency was substituted, emulated, or absent?
3. Is the verdict based on a structural invariant, an observed output, or an
   attempt counter?
4. What observation remains reserved for physical hardware?
5. Did validation logging or storage traffic perturb the behavior?

A test which cannot answer those questions stays diagnostic and is labelled
accordingly.
