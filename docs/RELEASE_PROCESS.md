# Release process

How a Tilefinch binary release is cut. The mechanical part is
`scripts/cut-release.sh`; everything that requires credentials or private
keys is deliberately manual and listed at the end. The signing formats,
trust model, and update-channel behavior the release must satisfy are
specified in [SECURE_UPDATES.md](SECURE_UPDATES.md); this page is only the
operational sequence.

## What a release is

A release is one commit, one version, and one monotonic release sequence:

- **Version** (`MAJOR.MINOR.PATCH`, for example `0.1.0`) is the
  human-facing name. It must match the `project()` version in
  `CMakeLists.txt` and the finalized CHANGELOG section.
- **Release sequence** (`TILEFINCH_RELEASE_SEQUENCE`) is the unsigned
  integer the updater compares for downgrade protection. It increases by
  one for every signed release and never repeats or goes backward, even
  across version branches. Sequence order, not version order, is what the
  device trusts during ordinary checks. The native Previous versions picker
  may explicitly authorize one older signed sequence for one A/B trial; it
  does not change release numbering or permit a remote downgrade.

This production process covers signed Stable/Beta releases. Contributor
Developer builds use the separate `developer-envelope` workflow in
[SECURE_UPDATES.md](SECURE_UPDATES.md); they do not consume or advance the
signed release sequence.

A same-version reissue requires explicit authorization to replace its public
commit/tag and assets. Keep the human-facing version, but consume a new signed
release sequence so installed copies recognize the update. Preserve the original
source refs, artifacts and metadata privately; run the complete release gates
again. Construct the replacement squash on the previous release's cleaned
public parent, not on the full development graph. Upload the new package before
its signed metadata, and verify the final public bytes and higher-sequence update
acceptance. Never reuse the old sequence for changed bytes.

The shipped artifacts are:

| Artifact | Purpose |
|---|---|
| `tilefinch-v<version>-psp.zip` | First-install zip; unpacks into `PSP/GAME/` on the Memory Stick |
| `tilefinch-v<version>-relink.zip` | PSP library sources and instructions, alongside the matching public tag's Source code download |
| `tilefinch-psp-v<version>.tfup` | Update package built from the staged slot, unsigned until the offline ceremony |
| `tilefinch-update-v1.tfum` | Signed release metadata (fixed name; produced offline, never by the script) |
| `SHA256SUMS.txt` | Digests of both ZIPs and TFUP for independent verification before signing |

The first-install zip also carries the optional ARK-4 XMB redirect at
`TILEFINCH/OPTIONAL/tilefinch_xmb.prx`. It is not part of the signed TFUP slot:
installing it into `/SEPLUGINS` is an explicit CFW-level user choice, while
ordinary in-app updates continue to replace only Tilefinch's A/B app slots.

The official zip and TFUP never contain `tilefinch-swdec.prx` or
`swdec-meload.prx`. The cut script forces the decoder build option off and
fails if either file appears in the staged tree. The separately buildable
decoder add-on is user-managed and is not a release asset.

## Prerequisites

- A clean working tree on the release commit; the script refuses to run
  otherwise.
- An ordinary host environment (not a network-restricted sandbox): the host
  suite's localhost redirect test must actually run, not report `Skipped`.
- `PSPDEV` pointing at a current PSPDEV toolchain (`psp-gcc` 15.x).
- `python3` and CMake ≥ 3.21 on `PATH`.
- For an updater-capable release: the public `root-v1.tfur` record exported
  by the offline key ceremony (the private keys stay offline; the build
  embeds only the public record). Building without a trust root is allowed
  but must be requested explicitly with `--no-update-root`.
- **Dependency refresh sweep** per release: re-snapshot the Public
  Suffix List and `certs/roots.pem`; run the native-Mbed-TLS top-site and
  resource-origin audit documented in `certs/README.md`; check pinned curl,
  Mbed TLS, nghttp2, zlib, FreeType, and lexbor for security releases; and diff the
  pinned Bellard QuickJS commit against upstream master for memory-safety
  fixes — the shipping engine has no CVE feed, so this manual diff is
  its only advisory stream.
- For the owned PSP transport, verify the pinned zlib archive against
  `third_party/psp_transport/dependencies.lock`, check that the final link
  uses that one archive for HTTP, PNG, fonts and diagnostics, and compare
  the packaged zlib notice with the pinned source's notice.

- **Redistribution and relinking:** verify the actual link inputs and
  [license scope](LICENSING.md) for this build. For the PSP's statically
  linked pthread-embedded, preserve the exact library source, modifications,
  build instructions, tool versions, and matching application source or
  relinkable objects and other inputs needed to rebuild with a modified
  library. Check both launcher and browser, including the actual linked
  archives from the toolchain. From a clean, relocated directory, test
  relinking each against a replacement library without the original build
  path, private training inputs or signing material. Offer these materials
  alongside the ZIP and update downloads, or document and verify another
  route under [LGPL §6](https://opensource.org/license/lgpl-2-1).
  Inspect the update's `fonts/NOTICES.txt` as well as the ZIP's `NOTICES/`.
  Do not publish until verified; the notice manifest alone is insufficient.
- **Separate components:** the optional XMB redirect PRX links
  `pspsystemctrl_kernel`. Verify the exact CFW SDK license and permission
  for those stubs. Absent a documented exception, require GPL-compatible
  distribution of that plugin with corresponding source, stub sources and
  build instructions before shipping it. Do not assume the SDK's separate
  IPL MIT terms cover kernel imports. If distributing the optional FFmpeg
  decoder independently, include its patched sources, change notices,
  configuration and materials to relink the component.
- **Provenance:** check corresponding MPL data sources against the packaged
  snapshots. Check attribution and modified-file notices for source being
  distributed. Verify rights for engine contributions per
  [CONTRIBUTING](../CONTRIBUTING.md#how-to-agree), including human authorship
  and permissions for assisted work. Before the public squash, cross-check
  the private record of contributor approvals, terms revisions and covered
  commits against the release candidate. Keep that record private.

### PSP library sources

Cache these two **unmodified** PSPDEV archives in addition to the normal
transport dependencies. The cut runs offline for this step:

```sh
curl -fL https://codeload.github.com/pspdev/pthread-embedded/tar.gz/97fe4ce006b420894f2bcaeb530d1f1f53111fc2 -o third_party/cache/pthread-embedded.tar.gz
curl -fL https://codeload.github.com/pspdev/psp-cfw-sdk/tar.gz/07bc03ad4ab5583196b31b1042f0b539c2ad11d1 -o third_party/cache/psp-cfw-sdk.tar.gz
```

`tools/psp_relink.py` pins both digests. It rebuilds the library and
kernel stubs in a temporary directory, compares installed headers and
native archive contents with PSPDEV and includes only the needed CFW
files, not unrelated binary libraries. Compiler LTO metadata and unused
stub symbols differ across builds; the native check doesn't establish
that a custom toolchain has unmodified LTO inputs. Verify build provenance
and linked paths separately. A mismatch stops packaging: review upstream
pins and notices or supply the actual corresponding sources and edits.

Before signing, follow [the rebuild instructions](PSP_RELINK.md) with the
companion and a clean export of the exact prospective **public** tag.
Change the disposable library (for example add an identifiable symbol
inside `pthread_init`) and confirm with `psp-nm` in the unstripped launcher
and browser module that the replacement was used. Verify the XMB target
also uses the rebuilt kernel import archive. The companion is not a copy
of Tilefinch: confirm the public tag includes all source and build scripts
and that any required external inputs remain available. Preserve access
to matching materials for superseded as well as current binaries.

## Public source preparation

Before the next public squash/push, preserve the complete development history
in the private backup. Keep raw browsing journeys and per-release development
or maintenance journals in the private work area, not under `docs/engineering/`
in the public tree. In particular, public commits must not contain
`BROWSING_JOURNEYS.md`, `PERFORMANCE_LEDGER.md`, `MEMORY_EXPERIMENTS.md`,
`STATE_MACHINES.md` or any
`RELEASE_*_CHECKS.md` file. The ignore rules
prevent ordinary staging, and the cut script rejects a prospective release if
one was force-added.
Remove or replace public documentation links to private logs before publishing,
while retaining the logs in the private backup for future development. This
requirement does not authorize rewriting already-published history.

Public investigation pages may summarize findings, measurement limits, and
conditions for revisiting rejected approaches; the ledgers themselves, local
evidence paths, and internal branch references stay private
([AGENTS.md](../AGENTS.md#verification-discipline)). The cut script rejects
local user or scratch paths, work-area paths and internal branch names in any
tracked Markdown file or keyed input script. Ignored files are not
included by an ordinary Git push, so copy both local ledgers into the private
backup explicitly, along with the private state-machine audit when present.

An explicitly approved public-history cleanup must use an isolated mirror,
preserve all original refs in the private archive, and verify every rewritten
tree and author/committer/tag date before a lease-guarded atomic push. Release
assets and signed update packages stay unchanged. Old public commit IDs change;
clones should be recreated or carefully rebased, never merged back into the
cleaned public history. Keep the full development graph private and construct
future public squash commits on the cleaned public branch. Never bulk-push
development-checkout tags: they may retain pre-cleanup history.

## Step 1 — finalize the changelog

`CHANGELOG.md` accumulates changes under `## Unreleased`. At cut time, by
hand, on the release commit:

1. Rename `## Unreleased` to `## <version> — <YYYY-MM-DD>`.
2. Add a fresh, empty `## Unreleased` section above it.
3. Commit. The script verifies a `## <version>` heading exists and fails
   the cut if this step was skipped.

The version in `CMakeLists.txt` (`project(psp_browser_tilefinch VERSION …)`)
must be bumped and committed in the same way; the script cross-checks it
against the version argument.

### Scheduling and measuring verification

The cut and local update scripts use the [shared compute pool](DEVELOPMENT.md#sharing-a-host-between-worktrees)
at `$HOME/.tilefinch-compute` (eight jobs, 8192 MiB). Set
`TILEFINCH_RELEASE_POOL` (absolute path), `TILEFINCH_RELEASE_CPUS` and
`TILEFINCH_RELEASE_MIB` to match other participants. Set `PSP_BROWSER_JOBS`
to a smaller positive number for a smaller build reservation; the reserved
memory scales proportionally. This is admission control, not an OS limit.
The host suite, standalone fidelity check, update journey and profile-training
command below take the entire pool, including when using fewer workers.
Unrelated processes are not controlled. Do not wrap a scheduled script in
another pool reservation or share a build directory between jobs.

Keep stderr with the private verification log. Each `release-stage` JSON
line reports the label, exit status, queue wait, wall time after admission,
child CPU seconds and OS-reported maximum child RSS in KiB (not simultaneous
memory across the process tree). Stage metrics exclude command arguments and
are not verification receipts. A failed stage still stops the cut.

For fresh configurations, scheduled commands default to a private source
archive cache in `third_party/cache/archives`. To share across trusted local
worktrees, export `TILEFINCH_ARCHIVE_CACHE` as an absolute, user-only path
outside the build trees. Use `-DTILEFINCH_ARCHIVE_CACHE=` to disable it in
an existing CMake tree. FetchContent checks each pinned SHA-256 before
extracting a download into a fresh tree. A per-digest lock covers download
and extraction. Source overrides, transport pins and Git checkouts remain
separate. Never share extracted sources, patched trees or generated files.
Keep the independent public-source rebuild independent of release caches.

Before starting a cut in a new maintainer checkout, configure the optional
host suites explicitly. A fresh release preset alone does not enable them:

```sh
python3 scripts/release_stage.py host-config cmake --preset release \
    -DTILEFINCH_ENABLE_PRIVATE_TESTS=ON -DPSP_BROWSER_USE_BELLARD_QUICKJS=ON \
    -DTILEFINCH_BUILD_EMBED_API=ON -DTILEFINCH_BUILD_SDL_FRONTEND=ON \
    -DPSP_BROWSER_BUILD_HOST_MEDIA_LAB=ON \
    -DTILEFINCH_UPDATE_ROOT_V1=/offline-export/root-v1.tfur
ctest --test-dir build-preset-release -N
```

Compare registered names against the last verified release. Resolve missing
dependencies and check that the browser fixtures can find Playwright before
running the full suite. Use the same public trust root as the updater-enabled
cut; the [proof test](#rehearsing-the-signing-ceremony) also needs the signed
fixtures. Listing tests does not execute or replace any gate.

## Step 2 — train the JavaScript engine profile

Release builds of the JavaScript engine use profile feedback (PGO); daily
development builds do not. The profile is valid only for the exact engine
sources, headers, compiler and flags it was trained on, and only for builds
configured from the checkout path it was trained from, so train it from the
release commit, after the changelog commit, in the checkout that cuts the
release:

```sh
python3 scripts/release_stage.py training-config cmake --preset psp \
    -B build-pgo-gen -DTILEFINCH_ALLOW_BUILD_DIR=ON \
    -DTILEFINCH_PSP_VALIDATION_LOG=ON -DPSP_BROWSER_QUICKJS_PGO_GENERATE=ON \
    -DPSP_BROWSER_EXECUTION_CENSUS=OFF \
    -DPSP_BROWSER_ENABLE_PSP_VOICE=OFF \
    -DPSP_BROWSER_PSP_TEXT_LIMIT_OVERRIDE=9000000
python3 scripts/release_stage.py training-build cmake --build build-pgo-gen --target psp-browser-script
python3 scripts/release_stage.py profile-training scripts/train-quickjs-pgo.sh \
    build-pgo-gen build-pgo-profile perf/traces
```

Training replays the chatgpt-ask journey under PPSSPP (about two minutes;
it needs a logged-in GUI session, so it cannot run in CI) and never touches
a device. Disable the validation-only execution census while training: its
engine hooks are absent from shipping builds and would produce an incompatible
profile. Leave the optional voice component out of this training-only image;
the replay does not exercise it, and the shipping package still builds it.
The training journey's own settings do not change shipping defaults or user
settings. Pass the directory to the cut script with `--quickjs-pgo
build-pgo-profile`; configure refuses a profile whose fingerprint does not
match the engine being built, because a stale profile makes the engine
larger and slower than none. The training script also records the
instrumented build's source directory as `source-dir=` in the profile's
`PROVENANCE`, and configure refuses the profile when this build is
configured from any other path, naming both paths. GCC's per-function
profile checks hash each engine source's path as the compiler is given it,
so another checkout, or the same folder reached through a symlink, would
otherwise fail the engine compile with about two thousand
`coverage-mismatch` and `missing-profile` errors. Train in the checkout that
builds, or build from the checkout that trained. A profile whose
`PROVENANCE` has no `source-dir=` (trained before the script recorded it)
is accepted with a configure warning that the folder cannot be checked.
`--no-quickjs-pgo` builds without a profile, as a deliberate choice. The
options added only when a profile is used, such as `-fno-unroll-loops`
([JavaScript runtime](engineering/JS_RUNTIME.md#build)), are not part of the
fingerprint, so changing them needs no retrain.

Then check that the profile does not grow the image:

```sh
scripts/check-quickjs-pgo-size.sh build-pgo-profile
```

It builds a shipping tree with the profile and one without it under
`build-pgo-size/`, and fails unless the profiled `.text` is at most both the
shipping `.text` limit and the `.text` without a profile. Run it after every
retrain, and whenever a merge touches `third_party/quickjs`, the engine
patches or the engine flags (in `cmake/TilefinchDependencies.cmake`). A
failure means profile feedback grew the engine: limit the pass that grew it
in the PGO-use options, or release with `--no-quickjs-pgo`. With
`--trees PGO_TREE BASE_TREE` it compares two shipping trees that are already
built. The cut script's own build enforces only the limit, through the
ordinary `.text` ratchet.

## Step 3 — run the cut script

```sh
export PSPDEV=/path/to/pspdev
scripts/cut-release.sh --update-root /offline-export/root-v1.tfur \
    --quickjs-pgo build-pgo-profile 0.1.0 1
```

or, for a deliberately updater-disabled build:

```sh
scripts/cut-release.sh --no-update-root --quickjs-pgo build-pgo-profile 0.1.0 1
```

`--update-owner` / `--update-repo` override the GitHub location compiled
into the update client when the signed releases are published somewhere
other than the CMake defaults (see "Dedicated network path" in
SECURE_UPDATES.md; the device stores no GitHub token, so the release
location must be public).

The script stops at the first failure. In order it:

1. Validates arguments, toolchain, and required tools.
2. Verifies the git tree is clean and records the commit.
3. Cross-checks the version against `CMakeLists.txt` and `CHANGELOG.md`, checks
   for the fidelity inputs, checks the training directory when supplied, and
   verifies relink source pins and SDK revision metadata. The final relink
   still rebuilds and compares both native archives with deterministic
   archive headers, so the comparison does not depend on the current second.
4. Runs the host release gate: `cmake --preset release`, full build, and
   the complete ctest suite in `build-preset-release`.
5. Re-runs the fidelity floor ratchet on its own and fails the cut on a
   skip marker, "No tests were found", or anything red, because CTest
   counts that Release-only, skippable test's skip as a pass.
6. Deletes `build-preset-psp` and configures the PSP release from scratch
   with the given release sequence (and trust root, when provided), explicitly
   forcing the optional decoder component off so no stale object or cache
   variable can leak into a release.
7. Builds `tilefinch-psp-install-tree`: launcher and browser EBOOTs, both
   `.text` ratchets, staged fonts/TLS roots, and the staged
   notices tree. `cmake/StagePspInstall.cmake` fails this build if any
   file in `cmake/PspNoticesManifest.cmake` is missing.
8. Scans both staged EBOOTs and fails if compiler-expanded strings disclose
   the release builder's source tree or home directory. PSP builds map project,
   dependency-build, and toolchain paths to stable virtual prefixes before
   compilation; this check prevents a dependency or build-path change from
   silently undoing that privacy boundary.
9. Independently re-checks every notices-manifest entry against the staged
   tree, then packages `dist/tilefinch-v<version>/`: the install zip, the
   unsigned TFUP built from the staged `slot-a` (so first-install and
   update bytes are identical), the relink companion ZIP, `SHA256SUMS.txt`,
   and `RELEASE-INFO.txt`.
10. Prints the remaining manual steps and exits. It never signs, tags,
   or publishes.

The normal release deliberately contains no voice model. The independent
`tilefinch-voice-component-package` PSP target stages the checked model,
compiled dictionary sidecars, ABI marker, and redistribution notices, then
emits `build-preset-psp/voice-component/tilefinch-voice-en-us-v1.tfvp`.
That artifact has its own sequence and release ceremony in the public
`tilefinch-models` asset repository; it is never added to the browser zip or
TFUP.

### Retrying a cut on the same machine

Use `scripts/cut-release.sh --resume` with the usual arguments **from the
first attempt** to checkpoint host verification. Without this option every
host test runs normally. Use a dedicated clean checkout, the same local
account and an unchanged host installation. Configure all release suites
and supply the signed rehearsal fixtures first: this mode refuses a skipped
enabled test. Do not edit inputs or run other commands in the same tree
during a cut.

The host build still runs. CTest keeps the ordinary tests together and runs
each independent serial reference-browser group separately. It compares
the result of each group to the registered tests, including disabled ones.
Only a completely passing group earns a private checkpoint, valid for four
hours under `build-preset-release/Testing/release-checkpoints`. A retry
checks the commit, checkout, job count, environment, test inventory, built
commands, local fixtures and tools again. A changed fingerprint, expired
or missing checkpoint requires fresh execution. Never transfer checkpoints
or treat them as signed evidence. If the OS, installed libraries or external
services have changed, omit `--resume` and verify from scratch.

The standalone fidelity ratchet, clean PSP build, verification of staged
files and relink inputs, independent rebuild, device and update journeys,
privacy review and signing are never satisfied by these checkpoints. A
partial distribution still blocks a cut; inspect it separately.

For a shared machine experiencing spurious timing failures under load,
configure the host preset with `-DTILEFINCH_TEST_CONTENTION_GUARD=ON`
before starting a cut. This reserves extra CTest slots for three heavy
tests and runs two short timing checks alone. It can lengthen an otherwise
healthy run; the default is OFF. It changes neither deadlines nor coverage.
Changing this setting invalidates existing checkpoints.

## Step 4 — offline signing, tag, and GitHub release

These remain manual because they require the offline release key or GitHub
credentials, which the build environment must never hold:

1. **Sign the update package** on the offline signing machine following
   the "Build and release workflow" in SECURE_UPDATES.md: independently
   verify the TFUP digest against `SHA256SUMS.txt`, produce the manifest
   with the same version, tag, asset name, and sequence the script used and
   `--target stable` (or `--target beta` for the Beta feed),
   choose an expiry, and produce `tilefinch-update-v1.tfum` with the
   offline release key. The tool normalizes signatures to low-S.
2. **Tag** the release commit (`git tag -a v<version>`) and push the tag.
3. **Draft the GitHub release** for that tag: paste the `## <version>`
   section from `CHANGELOG.md` as the notes, upload both ZIPs, the TFUP, the
   signed `tilefinch-update-v1.tfum` (its name is fixed — the device
   fetches it from the stable latest-release URL), and `SHA256SUMS.txt`,
   verify matching application source is available on that release, then publish.
4. **Verify after publishing** that the latest-release metadata URL serves
   the new envelope and that an installed previous release sees and
   installs the update.
5. **Review local storage** with `python3 scripts/storage.py report`.
   Retain the latest three distribution sets and all compatibility fixtures.
   Older packages are review candidates only: verify the published copies
   against their checksums and confirm they are not needed for tests or
   active work. Keep unique evidence, shared dependencies and active builds.
   Retire [managed experiments](DEVELOPMENT.md#local-experiments) only after
   confirming integration and verifying their archives.

Production enablement of the update channel additionally requires the
validation gates listed in SECURE_UPDATES.md ("Validation gates"): the key
ceremony and rotation rehearsal, the emulator and physical power-loss
matrix, and physical-device qualification of the release build.

## Optional voice-component release

The component uses the browser's embedded public root, but a different magic,
signature domain, package format, allowlist, and monotonic sequence. Build its
unsigned package after the PSP configure has produced the exact fixed maps:

```sh
cmake --build build-preset-psp --target tilefinch-voice-component-package
```

On the offline signing machine, create the component manifest and envelope
with `--component` on both commands. The manifest asset must be
`tilefinch-voice-en-us-v1.tfvp`; publish the signed envelope under the fixed
name `tilefinch-voice-en-us-v1.tfvm` alongside the package in the component
repository's GitHub release:

```sh
python3 tools/tilefinch_update_tool.py manifest --component \
  --package tilefinch-voice-en-us-v1.tfvp --root-version 1 \
  --sequence <component-sequence> --expires <unix-time> \
  --launcher-protocol 1 --version <model-version> --tag <release-tag> \
  --asset tilefinch-voice-en-us-v1.tfvp --notes <notes.txt> \
  --output voice.manifest
python3 tools/tilefinch_update_tool.py envelope --component \
  --manifest voice.manifest --release-key <offline-key.pem> \
  --output tilefinch-voice-en-us-v1.tfvm
```

GitHub release assets are suitable: the package is well below GitHub's asset
limit. The `tilefinch-models` release repository
must be public because the PSP client deliberately stores no GitHub token and
sends no credentials.

Before signing, inspect the staged component and require all three license
payloads: `LICENSES/ALPHA_CEPHEI_LICENSE.txt`,
`LICENSES/CMUDICT_LICENSE.txt`, and `LICENSES/CMUDICT_NOTICE.md`. The packaging
target treats any missing payload or notice as a build failure; this check is
part of the component release gate, not a post-publication cleanup.

## Optional glyph-pack release

Language and color-emoji packs live in the same public `tilefinch-models`
release repository but cannot be authorized by a browser or voice manifest.
The models repository owns the pinned producer, regional codepoint manifests,
TFGF wire-format contract, and user-facing install instructions. Source fonts
and generated packs remain release inputs/artifacts rather than Git content.

Native interface translations are also hosted by `tilefinch-models`, under
`translations/ui/vN/` on its `main` branch. Publish the exact generated `.tful`
files exported by the browser revision's generator before distributing a build that pins them;
verify each public download's SHA-256 against `src/generated/ui_languages.inc`.
Keep published models-repository version paths immutable. Do not commit generated
`.tful` downloads to the browser repository; host tests generate them in the build
directory. Translation sources, generation and layout tests remain
in the browser repository. This data publication does not require a browser
binary release.

Build each pack with that repository's `tools/build_glyph_pack.py`, using the
metric form ([Glyph components](TEXT_BIDI.md#glyph-components)) for an alphabet
rather than fitted cells, then use the exact main-repository revision being
released to create its manifest and envelope:

```sh
python3 tools/tilefinch_update_tool.py manifest --glyph-component \
  --package tilefinch-glyph-ja-v1.tfgf --root-version 1 \
  --sequence <component-sequence> --expires <unix-time> \
  --launcher-protocol 1 --version <pack-version> --tag <release-tag> \
  --asset tilefinch-glyph-ja-v1.tfgf --output glyph-ja.manifest
python3 tools/tilefinch_update_tool.py envelope --glyph-component \
  --manifest glyph-ja.manifest --release-key <offline-key.pem> \
  --output tilefinch-glyph-ja-v1.tfgm
```

Repeat with the fixed names for `zh-hans`, `zh-hant`, `ko`, `emoji-color`,
`cyrillic`, `latin-extended`, `arabic`, `hebrew`, `devanagari`, and
`bengali-assamese`. For Hindi,
use the models producer's explicit offline shaping path and the exact browser
revision's active `translations/ui/vN/hi.sequences`; require all interface clusters
to resolve and inspect real menu captures before signing. The newest models release
must contain every current
voice and glyph asset pair because the device deliberately fetches
fixed names from `releases/latest/download`. Before publishing, require a
byte-identical producer rebuild; verify the embedded source-font SHA-256 and
complete OFL; verify every final envelope with the embedded public root; and
qualify install, restart, representative rendering, removal, and interrupted
install/removal in the isolated PPSSPP harness. A physical-PSP soak is needed
only when shared storage, power, or raster machinery changes. The default
embedded fallback must remain readable through every failure case.

## Rehearsing the signing ceremony

`tilefinch-update-root-proof-tests` proves a ceremony's real artifacts
end-to-end on the host before anything is published. To rehearse:

1. Build an updater-enabled host configuration
   (`-DTILEFINCH_UPDATE_ROOT_V1=<root-v1.tfur>`).
2. Produce a package and signed envelope with the real keys per
   SECURE_UPDATES.md ("Build and release workflow"), plus one envelope for
   the same manifest signed by a freshly generated throwaway P-256 key
   (`openssl ecparam -name prime256v1 -genkey -noout -out wrong-key.pem`).
   The rehearsal manifest uses `--target stable --sequence 2` against an
   assumed installed sequence of 1.
3. Run the test with the artifact paths:

```sh
TILEFINCH_PROOF_ENVELOPE=<tilefinch-update-v1.tfum> \
TILEFINCH_PROOF_WRONG_ENVELOPE=<wrong-key.tfum> \
TILEFINCH_PROOF_PACKAGE=<tilefinch-psp.tfup> \
  ./<build>/tilefinch-update-root-proof-tests
```

It verifies the embedded root against the envelope's signature and the
exact packed bytes, and demonstrates wrong-key, tampered-byte, downgrade,
equivocation, and expiry rejection plus the A/B trial and recovery walk.
Without the environment variables (or in an updater-disabled build) the
test skips, so ordinary suite runs are unaffected. See "Root v1 provenance"
in SECURE_UPDATES.md for the ceremony record.

## Basic view release journey

The host gate always runs `tilefinch-basic-view-journey` against synthetic
offline responses. It opens a headline's article and goes Back to the same
Basic view, scroll and focus. It also submits a typed search over a real
document transition, checks the exact query in the request, and goes Back
through the cooperative navigation path to the still-editable query. For a
release candidate, also run the offline site journey against a qualified
private census corpus. Use a news article with a collapsed site menu, a
catalog/product with navigation before its main area, a reference page with
an authored skip link, and a page with a labelled search submit action.
For example, with the current maintainer corpus:

```sh
python3 scripts/check-basic-view-journeys.py \
  --lab build-preset-release/psp-browser-interactive-lab \
  --corpus "$PRIVATE_CENSUS_CORPUS" --out "$PRIVATE_RELEASE_RESULTS/basic-view" \
  --article bbc-article --catalog amazon --reference mdn --form openstreetmap \
  --submit-label Go
```

Use a fresh output directory, not a live service or an authenticated
capture. The runner rejects incomplete traces and checks the D-pad path,
opening and closing a disclosure in place, local jumps without a reload,
exact scroll/focus and frame restoration on Back, and a visible form action.
Keep the captures, logs and screenshots in private release evidence. If a
capture no longer supplies the relevant markup, replace it with a qualified
one for the same scenario; do not turn off the check.

On the PSP before release, run the USB-only cross-document gate. Build
`psp-browser-script-dev-prx` in the validation tree first, leave PSPLink open,
and provide a complete private trace with the anonymous HTML GET of a
headlines page and the exact successful response for one of its article links.
Use the number of D-pad Down presses to reach that article in Basic view.

```sh
python3 scripts/run-psplink-basic-view.py \
  --trace "$PRIVATE_HEADLINES_TRACE" \
  --headlines-url "$HEADLINES_URL" --article-url "$ARTICLE_URL" \
  --headline-stops "$ARTICLE_DOWN_PRESSES" \
  --out "$PRIVATE_RELEASE_RESULTS/psp-basic-view"
```

All journeys must pass on the same validation binary. The headline journey
requires a different committed document, then the same Basic view, headline
focus, and nonzero scroll on Back. The synthetic form journey verifies the
original request, then appends one character to the restored field and
verifies the edited request. Two more synthetic journeys check that a moved
headline is revealed but a replacement is not armed, and that an edited
dropdown submits the same value after its options are reordered. A
same-page fragment jump, replay miss, or
aborted script fails the gate. The runner keeps its profile, logs and replay
files in the fresh private output directory; it needs no Wi-Fi or Memory
Stick writes. A document-only trace qualifies navigation, not full fidelity.

### PSP responsiveness census

Run after the Basic view journey on the same validation build. Supply eight
to twelve fixed, anonymous, signed-out replay directories from the private
census. Include article, news, catalog, reference and interactive pages with
multiple rows of links and several screens of scrollable content. Keep the
ordered case names and exact traces with the private results. Each case needs
`meta.json` with its HTTPS URL and a complete keyed `capture/` trace.

```sh
python3 scripts/run-psplink-responsiveness.py \
  --corpus "$PRIVATE_CENSUS_CORPUS" \
  --out "$PRIVATE_RELEASE_RESULTS/psp-response" \
  "$ARTICLE_CASE" "$NEWS_CASE" "$CATALOG_CASE" "$REFERENCE_CASE" \
  "$FORUM_CASE" "$CODE_CASE" "$SPORTS_CASE" "$HEADLINES_CASE"
```

Use a fresh private destination. The normal run uses the browser's default
JavaScript policy with site data disabled. Use `--no-js` in a separate
directory for a script-off control, never as a substitute. The runner keeps
the validation module digest and each script, launch, module list, raw report
and timing summary.
For a separate loading-time run on a page with a scrollable preview, pass
`--preview-scroll`. The validation build requests a page turn at the first
scrollable preview. Require a successful presentation at the moved position
before the interactive loop starts. Compare `preview_scroll_us` separately:
this is an owner-thread request, not a physical button sample, and changes
the starting position for the subsequent input sequence.
Use `--recheck` with the same arguments to inspect saved reports without a
PSP; this does not repeat the live bridge or binary checks.

1. Check that the initial Down, timed Right and early page scroll are
   followed by a held direction, reversal, page scroll, burst and return.
   Investigate missing responses and unexpected navigation. Require continued
   focus and scrolling on the original document. Check the target after
   reversal through the burst and return; inspect any index change for
   document edits before attributing it to focus loss. Review boundary presses and
   superseded frames separately; neither is a completed movement.
2. Compare first-visible and complete response pairs (microseconds) by
   page and action. If there is no earlier native ring, completion with
   an on-screen focus rectangle is the upper bound. An offscreen target or
   authored indicator without a native visibility receipt needs visual review
   and is not a latency sample. A superseded preview is recorded separately.
   Scheduled presses include waiting to be sampled; do not add that delay
   twice. Check for busy edges and supervisor delivery
   across the set; an idle-only run cannot qualify responsiveness under load.
   Include the wait before the first page edge separately from input latency.
   Review script timeouts, early exits and replay gaps even when input passes.
   Initial preview and load times are navigation milestones, not the time
   of the first possible user interaction. The script starts in the interactive
   loop and can overlap ongoing layout, image and script work.
3. Repeat outliers on the same PSP and traces. For a performance decision,
   use alternating runs with a runtime switch on one binary. Preserve the
   separate fidelity and visual checks: the timing script skips focus-frame
   hashes because reading VRAM delays subsequent presses. The measured
   endpoint is software presentation, not physical display scanout.

## Private local PPSSPP qualification

A signed update can be exercised end to end before any release asset is
public. The qualification creates throwaway signing keys and a
throwaway TLS certificate authority, builds a validation-only PSP install
which embeds their public halves, serves the exact TFUM and TFUP from a
loopback HTTPS origin, and runs the stable launcher in an isolated PPSSPP
home:

```sh
export PSPDEV=/path/to/pspdev
export PATH="$PSPDEV/bin:$PATH"
export PPSSPP=/path/to/PPSSPPSDL
scripts/run-ppsspp-update-e2e.sh
```

The run must fetch and verify signed metadata, stream the package into the
transactional installer, leave the active slot intact, cold-start the stable
launcher, independently verify the pending slot, start its trial, and confirm
health from the candidate. Results are written to
`build-preset-psp-update-e2e/ppsspp-network-latest/`. The temporary private
keys, local CA, served package, and isolated PPSSPP home are deleted when the
run ends; none belongs in `dist/` or source control.

This proves the on-device TLS verifier, signed Stable client, package hash,
installer, redundant journal, launcher, and health transition without
contacting GitHub at all. It does not qualify the
production signing keys, GitHub availability, power-loss behavior, or PSP
firmware. Those remain separate release gates.

`tools/local_update_server.py` is deliberately not a general file server. It
exposes exactly one metadata file and one package, supports byte ranges, caps
requests, and has deterministic `drop-package-once`, `truncate-package`, and
`corrupt-metadata` modes for fault work. Its TLS/range/allowlist/fault
contracts are covered by `tilefinch-local-update-server-tests`; destructive
installer power-loss sweeps remain in the pure host updater tests.

## Recorded update route on a PSP

A PSP whose Wi-Fi does not work can still run the shipping update session,
client, signature and hash checks, installer and journal: the browser runs
from `host0:` in PSPLink memory mode and replays the signed metadata and
package from a response-keyed trace. `scripts/make-update-replay.py` writes
that trace from a TFUM and TFUP, plus `update-route.cfg`, which names a
separate test install on the Memory Stick (never `ms0:/PSP/GAME/TILEFINCH`;
format in `src/psp_update_route.h`). Only the update session uses that
install's paths; the rest of the run stays on `host0:`. The boot file sets
`trace=`, `trace_keyed=1`, `validation_update_auto=1` and
`validation_update_url=` to the trace's metadata URL. The run logs
`tilefinch-update-route:` lines: the journal before and after, each client and
installer stage, and the install's files. With `journal_only=1` in the
sidecar it only reports the journal and files and writes nothing on the
stick. The trial, health confirmation, L-held safe start and recovery then
run from the XMB, through the test install's own launcher.

Keys, builds and signatures are throwaway, as in the PPSSPP qualification:
both the installed build and the candidate embed a throwaway root with
`TILEFINCH_UPDATE_ROOT_V1`, so nothing here can touch the release keys and a
package signed for the route installs only into an install built for it.
`tests/test_update_replay_route.py` runs the trace maker, replay, client and
installer on the host against a temporary A/B install.
To repeat that host check with the exact staged payload rather than the
synthetic fixture, pass `--candidate-slot` with the install tree's `slot-a`
directory. The probe uses disposable signing keys, compares the installed
files byte-for-byte and checks that the first-install-only startup PRX stays
out of the update. It does not boot the pending slot.

## Optional page comparison

Before a release that changes layout, styles or painting, compare the small
pages in `tests/page-cases/` with Chromium's recorded layout, and with its
screens when they have been recorded on this machine:

```sh
python3 benchmarks/run-page-cases.py
```

It uses the Release host build and is not a release requirement. See
[Page cases](FIDELITY.md#page-cases) for reading its result.

## Optional device investigations

The deterministic host, PSP cross-build, package, and emulator gates above are
the release requirements. The following hardware panels are useful when a
change touches their subsystem, but are not required for every release:

- Expand the media matrix across 240p/360p, 23.976/24/29.97/30 fps,
  repeated stalls, preview seeking, every close point, forced codec/DMA
  timeouts, and long-run latency/skew baselines.
- Exercise forced AP loss through apctl rejoin, full network-stack restart,
  and the final Offline state.
- Exercise a fault-injected transport lease wedge through retain, late
  release, and recovery.
- Run a compressed network stack-fatigue sequence of repeated
  open/navigate/close cycles.
- Exercise the physical power switch through suspend and resume.
