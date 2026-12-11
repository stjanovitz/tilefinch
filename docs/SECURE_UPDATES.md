# Secure in-app updates

For contributors and release engineers. Tilefinch can download and install a
new browser release over Wi-Fi without removing the Memory Stick. Open
**Settings → Updates → Version and update** to check manually. Tilefinch shows
the available version and release note before downloading, and it never
installs or restarts without confirmation. Its optional background check only
looks for signed release metadata while Wi-Fi is already connected; it never
downloads the update package by itself.

Stable also offers **Square → Previous versions** on this page (see
[Previous signed versions](#previous-signed-versions)); choosing one still
needs an explicit check, download, install and restart.

An update is installed into the inactive of two browser slots. The small
launcher verifies the candidate before its first start, keeps the previous
slot intact, and rolls back on the next launch if the new browser does not
reach its health checkpoint. Holding L during startup selects the previous
version. The user's profile, bookmarks, downloads, and other shared data live
outside both browser slots.

Stable is the default channel. Stable and Beta accept only releases authorized
by Tilefinch's embedded public key; the private signing key is never shipped to
the PSP or stored in this repository. The Developer channel is a separate,
explicitly selected mode for testing a contributor's unsigned build from a URL
entered on the device. It retains A/B installation and rollback, but it does
not provide authenticity or a code sandbox.

The implementation combines a fixed
binary manifest, signed package size and SHA-256, per-file digests, a
sequence-number anti-rollback floor, redundant state records, and a stable A/B
launcher. The release preset embeds `trust/root-v1.tfur`; Stable and Beta chain
to that record, while Developer remains unreachable until both its local URL
and channel selection are configured. The host fault suite, production-root
proof, package cut, and isolated HTTPS PPSSPP flow provide deterministic
qualification. Publishing also requires the offline signing and post-upload
checks in [Release process](RELEASE_PROCESS.md).

## Security guarantees

**Stable and Beta require a valid signature end to end and cannot be talked
out of it.** Both fetch from fixed GitHub HTTPS endpoints compiled into the
build; neither reads a configurable URL. Every candidate is rejected unless
its root chain replays from the embedded anchor and its manifest meets the
release threshold, and the signed manifest is what authorizes the package's
exact size and SHA-256, then every extracted file's exact path, size, offset
and digest. New manifests name exactly one browser target. Verification
requires it to equal the Stable or Beta role selected locally before the
request. Previously published Stable envelopes have a bounded migration
exception described below. A failure on the selected channel stays a
failure: there is no fallback to another channel or to an unsigned path.

**An older release requires an explicit local selection.** Ordinary update
checks retain the monotonic sequence floor and reject downgrades. Selecting a
row under Previous versions records a one-trial downgrade intent in the
integrity-checked A/B journal. The in-app verifier and launcher then relax only
the sequence comparison for that exact pending signed candidate. Root-chain,
signature, expiry, platform, launcher-protocol, package-size, package-hash,
and per-file verification remain unchanged. The pending marker is consumed
before historical code starts, keeping the schema-1 trial record readable by
older releases; an explicit launcher retry reconstructs it from the pinned
candidate/floor pair. The candidate is cleared when the trial is accepted or
discarded. A remote response cannot select a row or set the journal bit.

**Nothing remote can turn the unsigned mode on.** The Developer channel needs
two independent local acts by the person holding the device: a URL entered in
the native **Developer URL** option (or hand-written into
`data/boot-overrides.cfg` on the Memory Stick), and then Developer chosen as
the **Update channel** under **Settings → Advanced & experimental → Experimental**. No server response, redirect,
release asset, page, script, or update payload can supply either one. A user
who never configures a URL is never offered Developer by the channel selector
and never leaves the signed path.

**A malformed endpoint cannot brick the browser.** The in-app editor refuses
it before writing; an unusable value found in a hand-edited file is treated as
absent -- logged, ignored, channel hidden -- and the browser boots normally.

## Cryptographic channel separation

New browser manifests carry a mandatory `stable`, `beta`, or `developer` target in
their authenticated bytes. Stable and Beta clients compare that value with the
locally selected channel after signature verification and before offering or
downloading the package. Metadata copied between their distribution endpoints
therefore fails with `wrong-target`, even when its release signature, expiry,
sequence, and package digest are otherwise valid.

The installer repeats the comparison at its handoff boundary and writes the
locally selected target plus the signed manifest digest to the slot's `TARGET`
marker. Before a trial, the launcher reads that marker as its expected role,
re-verifies the signed manifest, and requires both values and the digest to
match. Developer uses the same marker and exact-role check while retaining its
explicitly unsigned trust policy. Optional components have independent
manifest domains and do not use browser targets.

Stable also accepts the exact, already-published v0.1.0–v0.1.57 envelopes
that predate this field. Their public release asset SHA-256 digests are
frozen in the browser. An entry supplies only the missing Stable role:
the original signature, root, expiry, selected tag, and sequence checks
still apply. Beta does not accept unbound metadata, and adding a newer
asset or tag to GitHub does not extend the frozen list.

## Security objective

On Stable and Beta, an attacker who controls a network path, CDN response,
GitHub account, or release asset must not be able to make the PSP execute an
unsigned browser or choose a downgrade. A historical signed release is a
separate explicit local choice. Developer is an explicit local exception,
described below, that the same attacker cannot reach: it requires a URL
entered on the PSP or written to its Memory Stick, and a deliberate selection
in Settings. On every
channel, interruption, cancellation, a full Memory Stick, or a bad new build
must leave the previous browser launchable.

The design does not claim to withstand a physical attacker who can replace
the Memory Stick's root `EBOOT.PBP`. The PSP provides no suitable protected
storage in which this homebrew can anchor a stronger local trust root.

TLS, GitHub's reported asset digest, immutable releases, and GitHub artifact
attestations are useful independent evidence. They are not the device trust
root. The device trusts only public signing keys embedded in a small stable
launcher and the release metadata those keys authorize.

## User experience

Updating is manual, from **Settings → Updates → Version and update**. The page
adds no network request, package scan, or release-metadata read to ordinary
startup beyond the optional, rate-limited background check described under
[Background update-available check](#background-update-available-check). The
stable launcher necessarily reads at most two fixed 174-byte state records
(and, while a trial has not finished starting, one 174-byte
`update-declined` copy) before choosing a slot, and it does not hash the
active slot. You choose when to check, review a signed release, explicitly
download it, and explicitly restart into it.

The page begins with:

```text
CURRENT       1.2.2 (46)
CHECK FOR UPDATE
```

The number in parentheses is the signed release sequence, a monotonic integer
that release tooling assigns separately from the version (see
[Signed metadata](#signed-metadata)). No request happens until
`CHECK FOR UPDATE` is activated. A valid newer release changes the page to:

```text
AVAILABLE     1.2.3 (47)
DOWNLOAD      15.8 MB
SIGNED NOTES  Safer, faster updates.
DOWNLOAD UPDATE
```

The PSP screen shows a bounded inert summary of the signed notes; the complete
512-byte field remains available to release tooling. Download progress is
measured as verified bytes over the signed expected size. Circle acknowledges
cancellation immediately and the bounded network job stops at its next
cooperative boundary. A successfully staged update offers
`RESTART TO UPDATE`; Tilefinch never silently installs or restarts.

Errors remain distinct. In particular, an invalid signature, expired
metadata, an older release, insufficient space, and an ordinary network
failure must not be collapsed into “up to date.”

### Previous signed versions

On Stable, Square queries GitHub's public Releases API and shows up to eight
earlier stable releases which advertise Tilefinch's signed metadata asset. The
bounded response and list live only in RAM for this explicit operation; no
release catalog is persisted. Cross returns to the ordinary update page with
the chosen version named; checking it fetches
`releases/download/v<version>/tilefinch-update-v1.tfum`. Old metadata must
still be within its signed expiry window. An expired historical release is
reported as expired rather than silently weakening freshness checks.
Historical metadata must carry the signed `stable` target or match an
exact envelope on the frozen Stable migration list. This does not renew
expired releases or relax tag or signature checks.

Installation remains an A/B trial. Shared profile data is not rolled back,
and the newer slot remains the previous slot until the older build proves
healthy. After a deliberate downgrade, Stable's normal Latest check can offer
the newer signed sequence again.

### Stable, beta, and developer channels

Stable is the default and retains the fixed GitHub `latest` metadata URL.
The **Update channel** row under **Settings → Advanced & experimental → Experimental** can opt into Beta, whose signed
metadata lives at the distinct fixed `releases/download/beta/` endpoint.
Changing channels clears any in-memory offer before creating a new client.

Developer is a deliberately conspicuous third choice, reached only through
the two local acts in [Security guarantees](#security-guarantees):

1. **A locally entered endpoint.** The **Developer URL** row under **Settings
   → Advanced & experimental → Experimental** accepts a bounded public
   `https://` TFUM endpoint and transactionally
   writes the same `developer_update_url=` key to shared
   `data/boot-overrides.cfg`. It may alternatively be hand-edited off-device,
   over USB or by moving the card. Page content and remote responses cannot
   invoke the editor or supply the value.
   `developer_package_url=` may separately name the TFUP package; it is set
   only in the configuration file. When it is empty, the package named by the
   manifest is resolved beside the metadata.
2. **An explicit UI selection.** With a usable URL present, Developer appears
   in the **Update channel** row and must be chosen. Without one, the channel
   selector skips it.

`https://` is required, not merely preferred. This is the only channel whose
payload carries no signature, so a cleartext endpoint would let anything on
the network path substitute the package with nothing downstream able to
notice, and the per-hop redirect validator runs only for HTTPS requests.
Both places that admit a developer URL -- boot-configuration validation and
update-client construction -- refuse a non-HTTPS one, and the resolved URL is
re-checked after share-link rewriting.

The in-app editor validates before writing, and boot clears a bad
hand-edited value, logs one line, and continues. A bad metadata URL hides the
channel; a bad package URL alone keeps the channel and falls back to
same-directory package lookup.

Developer is intentionally an **unsigned-code mode** for a user who chooses to
test a contributor's build without asking a release-key holder to sign it.
Tilefinch sends no cookies or authorization and rejects URL credentials,
fragments, control bytes, root rotations, and signature-like records. Generic
endpoints retain same-origin redirects. Recognized OneDrive and SharePoint
links may cross origins along Microsoft/CDN redirects, still under the browser
transport's eight-hop ceiling. Every Developer request accepts only HTTPS
redirect targets, so no hop can downgrade to cleartext. The bounded TFUM still
authorizes an exact TFUP size and SHA-256, and the TFUP authorizes every
allowed file's exact path, size, offset, and SHA-256.

Developer remains transactional: it extracts only into the inactive slot,
marks that slot explicitly as `DEVELOPER`, journals a pending trial, and has
the stable launcher re-check the metadata digest, package digest, file table,
and every installed file before the first boot. The trial must become healthy
or the next launch rolls back; holding L still starts the previous slot.
Unsigned trials do not advance or replace the signed anti-rollback floor, so
returning to Stable/Beta cannot be blocked by an arbitrary contributor
sequence number.

This is crash safety, not authenticity or sandboxing. Whoever controls the
configured Developer endpoint can supply arbitrary PSP code, read or alter
shared browser data, and report itself healthy. A/B rollback protects against
a build that crashes or never reaches the health checkpoint; it cannot make
malicious native code safe.

Every channel needs the one-time launcher and A/B installation. Stable and
Beta additionally need an embedded public root and an offline signature;
Developer works in a root-empty contributor build and never needs or reads a
private key.

### Background update-available check

Each boot arms at most one optional background check for new release
metadata. It fires only after the boot has fully succeeded, nothing is
loading or playing, the user has been idle for the house autohide interval,
and Wi-Fi is already connected — the check never initiates a network join
of its own. It contacts only the fixed release-metadata URL
(`tilefinch-update-v1.tfum`); the package is never downloaded in the
background. Completed checks are at least seven days apart (at most once a
week), timed by the persisted profile record; a check that fails, is
cancelled, or cannot run does not advance that cadence and produces no UI.
A stored last-check time in the future (a wrong RTC) resets the cadence
rather than blocking it. When a check verifies a newer signed release, a
one-time `UPDATE READY - SEE OPTIONS` notice appears and the **Version and
update** row reads `New` until the running build's own sequence catches up.
**Settings → Updates → Update check** (default on) disarms the
whole feature; a root-empty build can contact only its explicitly configured
Developer endpoint, and a hermetic trace replay never contacts the network.

## Installation layout

The first updater-capable release needs a one-time manual installation. A
currently running, single root EBOOT cannot replace itself while preserving a
launchable file through every possible power loss.

The installation is a frozen root `EBOOT.PBP` (the stable launcher and trust
root), two browser slots `slot-a/` and `slot-b/`, the shared mutable `data/`
directory, and optional signed `components/` outside both slots. Each slot
holds the browser `EBOOT.PBP`, its signed `slot.tfum`, and the allowlisted
assets of the [release package](#release-package). The file-by-file map, with
size bounds and replacement disciplines, is in
[Memory Stick storage](STORAGE.md#layout-map).

The launcher chooses a slot and starts it through the CFW
`sctrlKernelLoadExecVSHMs2()` Memory Stick handoff. The ordinary user-mode
`sceKernelLoadExec()` call cannot reliably start another homebrew EBOOT on
post-1.xx hardware; it remains only as a compatibility fallback for PPSSPP and
environments that implement the standard call but not the CFW extension. A
supported CFW is consequently part of the launcher platform contract, not
just a prerequisite for initially starting homebrew. If both calls return,
the launcher keeps its checked framebuffer visible and displays both result
codes instead of failing to a blank screen.

The launcher displays its first complete frame before sampling safe-start
input. Safe start is a pre-held chord: the user begins holding L while
selecting Tilefinch from the XMB, and the launcher samples it repeatedly over
an 80-millisecond window while it reads the bounded update journal. The fast
path completes only after `sceCtrl` has returned a valid sample; if it has not,
the launcher continues polling for at most another 80 milliseconds rather
than silently treating missing controller data as an unheld button. It does
not reserve a separate half-second reaction delay on every boot. On the
initial manual installation there is no previous slot yet, so L is
acknowledged but continues into slot A; a previous version exists only after
the first successful A/B update.

A slotted browser splits its paths (`src/install_paths.c`):

- immutable program resources and the signed boot defaults are relative to
  the slot EBOOT;
- user boot overrides, profile, cache, storage, recovery, and updater state use
  the shared installation `data/` directory.

Signed defaults and mutable overrides are separate files. An update may replace
`slot-*/boot-defaults.cfg`, while `data/boot-overrides.cfg` survives and wins
for user-selectable values such as the Wi-Fi profile and home URL. An existing
`boot-live.cfg` beside the root launcher is migrated into the shared overrides
without resetting those values.

The browser derives its slot and installation root from its own `argv[0]`.
Launcher-provided slot and data-directory arguments are advisory and must
agree with that derived identity; missing or malformed arguments cannot
prevent a trial from recording health. Changing slots therefore never appears
to erase user state. Each slot carries its own copy of the immutable assets.

Tilefinch requires custom firmware that can hand off between homebrew EBOOTs
through the calls above, and device validation covers the supported CFW set.
On a firmware that refuses that handoff, the safe fallback is a manual-copy
update, not a weaker in-place installer.

### Startup compatibility

Browser slots are ordinary `EBOOT.PBP` packages with the 64 MB memory-mode
metadata and the protocol-1 file list, so older installed launchers receive
the same signed updates without a separate legacy feed. The in-app updater
never overwrites the root launcher: getting a newer launcher's startup
improvements means copying the root `EBOOT.PBP` from a verified install
archive once, preserving both slots and `data/`.

A matching launcher can start the browser without a second firmware restart,
from a build-paired `startup-<sha256>.prx` in a fresh install's slot A or from
the derived `data/startup-module.prx` cache that it or the updater prepares
from the selected slot. Neither file is a signature authority or an update
slot: identity markers and a reuse receipt keep the copies from being mixed
up, but nothing verifies them on each boot. Missing, mismatched or refused
copies use ordinary package startup. Pre-held L and the recovery screen always
use it and also delete the copies, so a copy that loads but never starts the
browser is not used again after one safe start. The copies bypass none of
signed installation, trial health, anti-rollback or per-file verification, and
deleting them is safe. Their size bounds, receipts and reclaim rules are in
[Memory Stick storage](STORAGE.md#data--settings-and-session) and its [slots
section](STORAGE.md#dataupdate-and-the-slots--signed-updates).

## Cryptographic trust

P-256 ECDSA over SHA-256 is the smallest practical choice for this build. The
PSP image already links the required Mbed TLS P-256, ECDSA verification, and
streaming SHA-256 routines for HTTPS (the pinned version is in
[PSP transport](engineering/PSP_TRANSPORT.md)), so the updater does not need a
second cryptographic library.

Trust follows a TUF-inspired split:

- an offline root role authorizes root and release keys;
- an offline release role signs update manifests;
- each distinct key counts at most once toward a threshold.

The shipped root v1 uses a 1-of-1 root and a 1-of-1 release role (see
[Root v1 provenance](#root-v1-provenance)). A compromise of the single release
key can authorize a malicious release until a newer root revokes it. No
private key belongs in the repository, an EBOOT, a GitHub account, or a
GitHub Actions secret. CI may produce unsigned artifacts; offline release
signing occurs only after their hashes are independently checked.

Public keys are 65-byte uncompressed SEC1 P-256 points. A key identifier is:

```text
SHA256("tilefinch:p256-key:v1\0" || public_key)
```

Detached signatures are fixed-width, 64-byte big-endian `r || s` values.
Verification rejects zero or out-of-range components, duplicate key IDs, and
non-canonical high-S signatures.

Low-S canonicalization is also a hard producer requirement. The offline
signing tool must normalize every valid ECDSA result with `s = n - s` whenever
the signer returns high-S; raw mbed TLS signing output cannot be published
unchanged. Golden vectors must contain one high-S signature that verification
rejects and its mathematically equivalent normalized low-S signature that
passes.

## Signed metadata

Every stable release publishes a fixed-name metadata asset:

```text
tilefinch-update-v1.tfum
```

The client fetches it from GitHub's stable latest-release URL. The complete
envelope is capped before allocation and contains:

```text
magic[8]                 "TFUMv1\0"
envelope_schema:u16be
root_update_count:u8
root_update[]            complete bounded chain from embedded root v1
manifest_length:u16be
manifest_bytes[]
signature_count:u8
signature[] {
  key_id[32]
  signature_r_s[64]
}
```

The signed manifest itself is a fixed-order binary record, not JSON. This
avoids canonicalization, duplicate-key, numeric-conversion, and
page-replaceable-parser ambiguity:

```text
manifest_schema:u16be
root_version:u32be
release_sequence:u64be
expires_unix:u64be
minimum_launcher_protocol:u16be
platform:u16be
package_format:u16be
package_size:u64be
package_sha256[32]
version_length:u8
version_ascii[]           display only, at most 31 bytes
tag_length:u8
tag_ascii[]               at most 63 safe ASCII bytes
asset_length:u8
asset_ascii[]             at most 95 safe ASCII bytes
notes_length:u16be
notes_utf8[]              at most 512 bytes
```

For browser package format 1, `notes_utf8` begins with bounded machine fields:
`Decoder ABI N; rebuild if different. Update target ROLE; `, followed by the
display notes. `ROLE` is exactly `stable`, `beta`, or `developer`; the parser
removes both prefixes before display and rejects an unknown target. Encoding
the field in the existing signed notes bytes keeps protocol-1 envelope
parsing compatible. New downloaded browser metadata needs a target, apart from
the exact Stable envelopes listed above. Voice and glyph component manifests
do not carry this prefix.

The signature digest is:

```text
SHA256("tilefinch:update-manifest:v1\0" || manifest_bytes)
```

The parser verifies the envelope and signature before interpreting
page-visible strings. It rejects unknown schemas, trailing bytes, overflow,
bad UTF-8, unsafe asset/tag characters, the wrong PSP platform, packages above
the configured ceiling, and unsupported launcher protocols.

`notes_utf8` is displayed only after verification and only through an inert,
bounded UI text path: no HTML, Markdown, ANSI escapes, control sequences, or
format-string interpretation. Unsupported glyphs are replaced rather than
delegated to page rendering.

Security comparisons use the monotonically increasing `release_sequence`,
never semantic version ordering. A lower sequence is a downgrade. The same
sequence with a different package hash is equivocation and is rejected.
Merely fetching or offering metadata does not advance persistent anti-rollback
state. A candidate is compared with the currently installed known-good slot,
and the persistent sequence/hash advances only when a trial is confirmed
healthy. This prevents an accidentally signed but uninstalled large sequence
from poisoning all later checks. At most one offered candidate pair is retained
in memory. Once staged, the same pair lives in that candidate's signed
`slot.tfum` and is checked on retry; neither case creates an unbounded
equivocation history.

The journal copies are integrity-checked but cannot provide protected
storage. If both are lost, the frozen launcher can only seed the floor from
its own compiled release sequence, which may be older than the active
browser. The running browser therefore raises a recovered journal to its own
compiled sequence before update checks whenever it is the active known-good
slot and no trial is in progress. Until that browser has run, an attacker able
to corrupt both records can replay a correctly signed release newer than the
launcher but older than the active browser. This is within the documented
mutable-Memory-Stick limit, not protected anti-rollback storage.

Root metadata is also a canonical bounded record containing its version,
expiry, thresholds, and root/release public-key sets. Root version `N+1` must
be signed by both the old root threshold and the new root threshold. Versions
cannot be skipped. This preserves continuity during key rotation.

Every fetched update envelope and installed `slot.tfum` carries the complete
ordered root chain from the launcher's embedded v1 root through the manifest's
declared root version, capped at eight rotations and a small fixed byte
ceiling. It is not a trusted delta and no accepted root is trusted merely
because it appears in mutable `data/`. The browser and launcher re-parse and
re-verify the entire chain from the embedded anchor whenever it authorizes a
manifest. Consequently the stable launcher contains the bounded root-envelope
parser, threshold/uniqueness rules, chain walker, and ECDSA verifier—not only a
single-signature primitive. The few-kilobyte chain is duplicated in metadata
and slots in exchange for avoiding a mutable root-authority database.

Non-terminal root envelopes are checked for signatures, thresholds, and exact
version continuity, but their expiry dates are not compared with the current
clock while replaying the chain. The terminal root and release
manifest must satisfy the current freshness policy. Otherwise an honestly
rotated chain would become unusable as soon as any superseded root expired.

The exact root record is:

```text
root_schema:u16be             1
root_version:u32be
expires_unix:u64be
root_threshold:u8
release_threshold:u8
root_key_count:u8             1..6
release_key_count:u8          1..6
root_key[] {
  key_id[32]
  public_point[65]
}
release_key[] {
  key_id[32]
  public_point[65]
}
```

Every `root_update[]` item in TFUM is:

```text
root_record_length:u16be
root_record[]
old_signature_count:u8
old_root_signature[] { key_id[32], signature_r_s[64] }
new_signature_count:u8
new_root_signature[] { key_id[32], signature_r_s[64] }
```

Both lists sign
`SHA256("tilefinch:root-metadata:v1\0" || root_record)`. The first must
satisfy the preceding root threshold and the second the new root threshold.
Each list is independently duplicate-key checked.

Expiry detects stale signed metadata only when the PSP has a usable clock. If
freshness cannot be established, the UI says so; authenticity alone is not
reported as “latest.” An attacker can always withhold updates, and no signing
format can turn that denial of service into availability.

## Release package

A release is an uncompressed sequential `TFUP` package rather than ZIP or TAR:

- at most 32 MiB and 64 files;
- fixed bounded table followed by concatenated payloads;
- exact size and SHA-256 for the package and every file;
- at most 128 bytes per relative path;
- no symlinks, absolute paths, backslashes, empty components, `.` or `..`;
- no duplicate or prefix-colliding paths;
- an allowlist of EBOOT, fonts, TLS roots, signed boot defaults, and the
  slot's WebAssembly and voice PRX modules.

The whole-package size and digest are signed. The download pass verifies both
while retaining the bounded package table in RAM. The installer can therefore
avoid rereading and rehashing the whole package; it still hashes every payload
against the retained table while extracting, so same-size corruption after the
download fails before promotion. A standalone installer without that retained
proof—or a download that could not retain a well-formed table under its RAM
bound—falls back to the complete package verification pass. Per-file digests
also give the launcher a bounded way to revalidate a pending slot. Compression
would need independent compressed and expanded limits.

Voice recognition is a separate signed component, not a second browser
bundle. Its `TFVMv1` envelope uses the
`tilefinch:voice-component-manifest:v1` signature domain and authorizes only a
`TFVPv1` package (format 2). TFVP has its own bounded allowlist:
`model-info.tfv`, `model/`, and `LICENSES/`; a browser TFUM cannot authorize a
voice package and a voice TFVM cannot authorize a browser slot. The installer
hashes the complete package and every file before writing signed metadata and
`READY` last, then promotes `candidate.tmp → active` while retaining one
`previous` generation. Interrupted promotion resolves `active` first and
`previous` second. The signed envelope stored with the installed component is
re-verified to recover its sequence/hash anti-rollback floor; it is not read
at browser boot, only when the user opens the Experimental voice controls.
Removal first persists the disabled voice preference, then an `UNINSTALLED`
tombstone, and only then deletes either generation. The resolver honors that
marker before `active`, `previous`, or a legacy slot-local model, so power loss
during cleanup cannot resurrect speech input. Only promotion of a newly
verified component clears the marker.

The model is fetched from public, credential-free GitHub release assets in a
dedicated `tilefinch-models` repository. It uses the same embedded root of
trust but an independent monotonic component sequence. Browser updates never
copy, delete, or verify the shared component and therefore neither duplicate
its roughly 9 MB payload nor add it to the trial-boot hashing cost.

The user-built software video decoder follows the same A/B separation but is
not a downloadable signed component: its three files live in
`components/swdec/`, outside both browser slots, and are never included in an
official TFUP. Browser manifests prefix their already-signed release notes
with the decoder ABI expected by that version. The parser removes that marker
from ordinary display text and warns **Decoder rebuild needed** only when an
installed component advertises a different ABI. This extends the existing
manifest record without a schema change, so older clients still verify it.

Optional glyph packs use the same component repository and public root but a
third, non-interchangeable authority: `TFGMv1` envelopes sign the
`tilefinch:glyph-component-manifest:v1` domain and authorize only raw bounded
`TFGFv1` packages (format 3). Fixed asset names identify Japanese, Simplified
Chinese, Traditional Chinese, Korean, Cyrillic, Extended Latin, and color
emoji, plus Arabic, Hebrew, Devanagari and Bengali-Assamese page-text packs.
Each pack has its own monotonic sequence and component ID; the installer
verifies the signed size and digest, parses the complete bounded index, writes
`READY` last, and then promotes `candidate.tmp → active` while retaining one
`previous` generation. An `UNINSTALLED` marker suppresses both generations
after interrupted removal. Packs are built from redistributable Noto inputs
and never read PSP firmware fonts.

Every browser slot keeps its embedded monochrome CJK/emoji fallback, which
does not depend on these packs. What boot and rendering read from installed
packs (nothing at boot with the default Embedded setting; afterwards only
bounded, verified reads of a pack a page needs; never a write) is in
[Memory Stick storage](STORAGE.md#components--optional-signed-data).

The [in-page language-pack offer](TEXT_BIDI.md#in-page-install-offer) is not a
second installer. Page content can only make a script count in the parser
census; the pack, its label, its size and its asset names come from the
compiled-in catalog. The first Cross runs only the signed metadata check to
show the verified size, and only a second Cross requests the package, through
the same path, signature check, free-space preflight and promotion as
**Settings → Appearance → Language & emoji**.

`slot.tfum` is not a TFUP payload: putting the envelope inside the package
whose hash its own manifest signs would be circular. After package and
per-file verification, the installer writes the already verified envelope as
`slot.tfum`, writes the locally selected role and manifest digest as `TARGET`,
then writes `READY` last.

The canonical TFUP v1 wire layout is:

```text
magic[8]                      "TFUPv1\0\0"
package_schema:u16be          1
file_count:u16be              1..64
table_length:u32be
file[] {
  path_length:u8
  path_ascii[]
  payload_length:u64be
  payload_sha256[32]
  payload_offset:u64be
}
payloads[]                    exact table order, no padding
```

Offsets must be contiguous, begin immediately after the table, and end at the
signed package size. This removes sparse-file, overlap, and aliasing cases from
the extractor.

`tools/tilefinch_update_tool.py` is the offline producer for these records.
It shells out to a local OpenSSL only for private-key operations and
normalizes every signature to low-S before writing it. Its `root`, `pack`,
`manifest`, `root-update`, and `envelope` commands are deliberately separate
so an offline signing ceremony can inspect the package and manifest between
steps. Test keys are generated only by the host test; production private keys
are never generated or stored by the build.

## Dedicated network path

The updater is a native bounded client. It is not exposed to page JavaScript
and receives no page URL, cookies, authorization, Origin, Referer, cache
entries, or DOM callbacks.

For metadata it requests:

```text
https://github.com/stjanovitz/tilefinch/releases/latest/download/tilefinch-update-v1.tfum
```

Every hop must remain HTTPS on port 443. Redirects are manually capped and
limited to exact `github.com` or a label-boundary subdomain of
`githubusercontent.com`; userinfo and IP-literal hosts are rejected. The
request uses identity encoding so byte counts and hashes describe the
transferred object exactly.

After Stable/Beta signature verification, the client constructs the immutable,
tag-specific package URL from the signed safe tag and asset name:

```text
https://github.com/stjanovitz/tilefinch/releases/download/{tag}/{asset}
```

This closes a race in which “latest” changes between metadata and package
requests. The package streams through 16 KiB callbacks into the inactive
staging slot while SHA-256 advances (per-frame pacing is under
[Power-loss-safe A/B transaction](#power-loss-safe-ab-transaction)). A
response length is useful defense-in-depth, but only the signed exact size and
digest authorize the package.

An interrupted download starts again from the beginning; saved hash state is
never trusted.

A PSP must not contain a personal access token. In-app distribution therefore
requires public release assets: the GitHub owner and repository they are
fetched from are compiled into Tilefinch (`TILEFINCH_UPDATE_REPOSITORY_OWNER`
and `TILEFINCH_UPDATE_REPOSITORY_NAME`), and the client sends no credentials.

## Power-loss-safe A/B transaction

While slot A is active:

1. Clear stale `slot-b.tmp` and `slot-b.old` trees left by a failed install;
   never modify A or shared user data.
2. Check free space for the manifest-bounded package, extracted slot, and safety margin.
3. Stream to `data/update/package.part`, then close and synchronize it.
4. Verify signed metadata (Stable/Beta) or the explicit unsigned Developer
   envelope. The completed download supplies its exact size/hash proof and
   retained package table to the installer; a standalone install re-verifies
   the complete package here.
5. Extract into `slot-b.tmp`, verifying every allowed file.
6. Write `slot.tfum`, the package table, a target-and-manifest-hash `TARGET`
   marker, an unsigned `DEVELOPER` marker when applicable, and a manifest-hash
   `READY` marker last.
7. Synchronize the directory/device.
8. If the journal labels B as the previous slot (or as an earlier staged
   candidate), first write a record that no longer names it.
9. Replace only the inactive B directory.
10. Write a pending boot-choice record through the redundant state journal.
11. Restart through the stable launcher.

The target is chosen from the journal on the Memory Stick when the install
starts, not from a copy taken earlier in the session: the browser's own
trial-health confirmation also writes the journal. The target is never the
slot the browser runs from. After safe start runs the previous slot, or during
a trial that is not yet confirmed, that is the only other slot, so the Update
screen shows `RESTART TO UPDATE` and installs nothing. Before it removes
`slot-b.tmp`/`slot-b.old` and again before its first rename, the installer
re-reads the journal and stops with the same message unless it is still the
state the install started from. A check started while the journal has moved
on is judged against the new installed release, so the build that just passed
its trial is not offered as new.

Free-space discovery is a hard admission gate. Validation builds report
`tilefinch-update-storage: boot-probe=...` from the actual PSP filesystem and
the update page reports the directory-specific result again. A failed or
zero-block `statvfs()` result fails closed as `NOT ENOUGH FREE SPACE`; PPSSPP
and physical-device release qualification must therefore show an `ok` probe
with a nonzero byte count.

Download delivery, fallback package verification, and extraction advance in
16 KiB irreducible units. Download delivery and the dedicated install page may
run up to four ready units in one frame, but each stops after a 2 ms advisory
batch budget, so the network is not held to one unit per frame and one input
gap never has to absorb four slow Memory Stick operations. Validation
records the number of install units and the longest unit on completion; the UI
also reports progress during the fallback verification phase.

The two updater-state records contain a generation, active slot, pending slot,
trial state, and checksum. Each state transition replaces the older copy
through a temporary file and a rename, then synchronizes the device, and
retains the other valid generation. The launcher selects the newest valid record; it never relies on
one FAT rename being an atomic transaction. A fresh manual installation with
no journal boots slot A from the same in-memory default instead of forcing a
Memory Stick device sync before first use. The first update transaction
persists that default together with its pending trial before the candidate can
run.

Some real firmware and Memory Stick driver combinations reject every device
sync even though the checked writes and renames before it succeeded. Each
updater sync follows completed work and is only a durability hint: a
rejected sync never reports a committed
journal state or a promoted slot as failed, and never sends the launcher to
recovery over a journal that already says the trial started. Safety does not
rest on the sync, because the dual-copy journal and the launcher's full slot
verification keep the previously healthy slot launchable. On such a device,
though, a power cut soon after a transition can roll the journal back one
generation; in particular the started-trial record, and with it the recovery
screen after a hung trial, is only as durable as the driver makes it.

Before first execution, the launcher independently verifies the pending slot's
complete root chain, signed manifest, target marker, and files. The role and
manifest digest must match the installer-written marker. A slot staged by an
older updater may have no `TARGET`. The launcher can still start or retry it
only if its exact candidate sequence and package digest match the existing
pending journal and all previous signature, expiry, `READY`, and file checks
pass. For an older explicitly unsigned Developer trial, the journal must use
the Developer sentinel and the `DEVELOPER` receipt must also match. A present
but malformed or unreadable `TARGET` is not eligible for the fallback.
It records that a trial is starting and then loads the slot. The
browser marks itself healthy after
stable chrome is presented and the main loop has either accepted one user
input or remained responsive, presenting and heartbeating, for ten seconds.
This keeps the vulnerable power-loss window modest without declaring health
at process entry.

If the next launcher run finds an unconfirmed trial, it returns to the previous
slot but retains the already staged and verified candidate, so an ordinary
power-off during a healthy trial does not force another large download. Its
recovery screen offers X `TRY UPDATE AGAIN` and Square `DISCARD UPDATE`.
Retry returns through the same verify-and-journal-started path as a first
trial; it never directly executes a pending slot, so the browser can always
record health against a `STARTED` trial.

O, or the screen's ten-second timeout, starts the current version and asks
only once:

- The launcher writes `data/update-declined`, a copy of the `STARTED` journal
  record. While the journal is byte-identical to that copy, boots start the
  active slot the ordinary way (faster-startup copy included) and the
  candidate stays staged. Nothing is written when the display could not show
  the screen.
- **Settings → Updates → Version and update** then shows
  `UPDATE DID NOT FINISH STARTING` with the same two choices: X `TRY AGAIN`
  journals the trial as pending again, exactly as the screen's X does, and
  offers `RESTART TO UPDATE`; Square discards it. The page offers no check or
  download until one is chosen, and it re-reads the journal first and acts
  only while the journal still holds that trial. It shows the choice whenever
  the journal holds a started trial of a slot the browser is not running
  from, so it also resolves the screen of a launcher that predates the file.
- The file never changes the journal, whose format and reserved bits stay as
  older launchers read them. Every later journal record, a retried trial's
  new `STARTED` record included, differs from the copy, so a leftover file
  never hides another trial's screen. A cut while it is written leaves no
  file, the earlier one, or a torn one that does not match, and the next boot
  asks again. The file's write discipline is in
  [Memory Stick storage](STORAGE.md#dataupdate-and-the-slots--signed-updates).

Holding L at startup chooses the previous known-good slot when there is one.
A slot that an update has been staged into is not one: the installer drops
that label before it replaces the slot, discarding or rejecting a trial drops
it too, and the launcher ignores a previous slot that is also the pending
slot (as journals written by older builds can say). Without a known-good
previous slot, L never starts a pending candidate: it starts the active slot,
or shows the recovery screen after a trial that did not finish.

Full manifest, root-chain, package, and per-file verification occurs when
entering or retrying a pending trial. An ordinary boot of the active
known-good slot performs no full-slot hashing and simply hands off to its
EBOOT. This is intentional: physical Memory Stick modification is outside the
threat model, and per-boot verification of a roughly 15 MiB slot would violate
the no-added-startup-work requirement.

The previous slot is retained until a later update is staged into it. From
then until that update's trial is confirmed healthy there is no previous
version; the confirmation makes the formerly active slot the previous one. The
root launcher does not update itself in-app. A launcher flaw, exhausted root
threshold, both slots being lost, or an incompatible initial layout requires a
manual reinstall.

The launcher remains deliberately independent of browser UI and layout code.
It uses the same checked, next-frame, cache-coherent PSP display module as the
browser rather than owning a second scanout implementation. If mode setup or
frame publication is rejected, it skips the otherwise visible ten-second
recovery window and immediately takes the known-good default instead of
waiting on a blind screen.
Its `.text` has a 256 KiB ceiling, with a measured handoff-time ratchet, so the
always-executed trust root cannot quietly become a second browser or add
unbounded startup latency.

## Build and release workflow

The official PSP preset embeds the checked-in public binary trust record at
`trust/root-v1.tfur`. The file contains no private signing material, and the
preset fails configuration if it is missing. A custom or rotated public root
can still be supplied explicitly:

```sh
cmake --preset psp \
  -DTILEFINCH_UPDATE_ROOT_V1=/path/to/alternate-root-v1.tfur \
  -DTILEFINCH_RELEASE_SEQUENCE=47 \
  -DTILEFINCH_UPDATE_REPOSITORY_OWNER=public-owner \
  -DTILEFINCH_UPDATE_REPOSITORY_NAME=tilefinch-releases
cmake --build build-preset-psp --target tilefinch-psp-install-tree
```

The exact one-time installation tree is then
`build-preset-psp/tilefinch-install/Tilefinch/`. The normal browser target
alone is not an updater-capable installation because it omits the stable root
launcher and A/B directory layout.

The offline producer is intentionally multi-step:

```sh
python3 tools/tilefinch_update_tool.py pack \
  --directory release-slot --output tilefinch-psp.tfup
python3 tools/tilefinch_update_tool.py manifest \
  --package tilefinch-psp.tfup --root-version 1 --sequence 47 \
  --expires 2000000000 --version 1.2.3 --tag v1.2.3 \
  --asset tilefinch-psp.tfup --decoder-abi 3 --target stable \
  --notes release-notes.txt \
  --output manifest.tfum-body
python3 tools/tilefinch_update_tool.py envelope \
  --manifest manifest.tfum-body --release-key /offline/release-key.pem \
  --output tilefinch-update-v1.tfum
```

`--notes` names a file whose bytes become the signed notes, not literal
text. The notes are at most 512 inert UTF-8 bytes: the tool rejects any byte
below 0x20 and 0x7F, so a newline fails, and for a browser manifest the limit
includes both the `Decoder ABI N; rebuild if different. ` and
`Update target ROLE; ` prefixes the tool adds.

For an unsigned contributor build, use the same bounded `pack` step and create
the browser manifest with `--target developer`, then deliberately omit all key
operations:

```sh
python3 tools/tilefinch_update_tool.py developer-envelope \
  --manifest manifest.tfum-body --output tilefinch-update-v1.tfum
```

Host that TFUM and its named TFUP in the same directory, enter the TFUM URL
as the **Developer URL** under **Settings → Advanced & experimental →
Experimental**, and select Developer. The
same value can also be set as `developer_update_url=` by editing the file.
Alternatively, share each file separately from OneDrive and set both links in
the configuration file:

```ini
developer_update_url=https://1drv.ms/...metadata-share...
developer_package_url=https://1drv.ms/...package-share...
```

Recognized `1drv.ms`, `onedrive.live.com`, and `*.sharepoint.com` links are
converted to `download=1` without editing the file's other query parameters.
Both shares must be public to anyone with the link and must allow downloads.
Microsoft endpoints that reject the PSP transport's initial TLS 1.3 handshake
receive the fetch layer's single verified TLS 1.2 compatibility retry; this
does not relax certificate checks or permit cleartext redirects.
The package share is the generated TFUP, not a standalone browser EBOOT: the
inactive slot also needs its fonts, roots, configuration defaults, and other
allowlisted assets for a rollback-safe trial. This command cannot add root
rotations or signatures; the device accepts its output only on the explicitly
selected Developer channel.

`release-slot` contains only the signed slot allowlist, beginning with the
browser `EBOOT.PBP`; it does not contain launcher, user data, `slot.tfum`,
`slot.tfut`, `TARGET`, or `READY`. The envelope command normalizes signatures
to low-S.
For a rotated root, supply each ordered `--root-update` artifact. Upload the
TFUP and fixed-name TFUM assets to the same immutable public GitHub release
whose signed tag and asset names appear in the manifest.

### Root v1 provenance

Only the public `trust/root-v1.tfur` record is checked in; the private root and
release keys remain offline and outside the repository. The record uses a 1-of-1
root / 1-of-1 release configuration expiring 2030-01-01 UTC:

- root key id
  `7d4647aad05820b7630702fea8fb8147a1485cb3e7073b2352cf1935ce03bd80`
- release key id
  `256eaffc6c058b757d91998c16b1ff04e88c30a801afcf4020bf722b5fec0a03`
- `root-v1.tfur` SHA-256
  `0eb708ab00b966a70d7220555718ec421158c1f14df2c506616e54fd27c51777`

This 1-of-1 configuration makes the one offline root key a single recovery
dependency. Compromise requires a signed rotation while the release threshold
can still be met; loss without an available threshold requires manual
reinstallation. A future 2-of-3 root and release role can improve
operational resilience without changing the device verifier or the formats.

The ceremony is rehearsed end-to-end by
`tilefinch-update-root-proof-tests` (tests/test_update_root_proof.c): an
updater-enabled build verifies a real signed envelope against the embedded
root, runs the rejections listed under [Validation gates](#validation-gates),
and walks the A/B trial. The test skips unless the build embeds a root and
`TILEFINCH_PROOF_ENVELOPE`, `TILEFINCH_PROOF_WRONG_ENVELOPE`, and
`TILEFINCH_PROOF_PACKAGE` point at rehearsal artifacts; see
[Release process](RELEASE_PROCESS.md) for producing them.

## Validation gates

The signed release path requires all deterministic gates below. A multi-key
root configuration additionally requires a rotation and key-loss rehearsal
which demonstrates that the remaining threshold can authorize the next root.

Host fuzzing and fault injection must cover malformed lengths, overflow,
duplicate threshold keys, invalid/high-S signatures, wrong platform, expired
or stale sequences, wrong or missing browser targets,
same-sequence/different-hash metadata, cleartext and off-host redirects,
truncated packages, malicious paths, ENOSPC at every write, and termination
after every close, sync, rename, and state transition.
It must also cover a missing/corrupt root-chain member, exceeding the root
rotation cap, loss or corruption of launcher arguments, power-off before trial
health, retrying a retained candidate, and proving that merely viewed metadata
does not ratchet the installed sequence.

The central invariant is:

> After every injected failure, the previously healthy slot still launches.

The installer sweep interrupts staged writes, file/device syncs,
inactive-slot renames, and every redundant-journal operation, once with every
device sync accepted and once with every one rejected. A transition
that was already durably journaled may recover as a valid pending trial; in
all cases the previously active slot and its bytes must remain available.

The real-root proof must bind the exact TFUP bytes to the signed envelope and
reject a wrong key, tampered bytes, downgrade, equivocation, and expiry. The
isolated HTTPS PPSSPP run then covers signed metadata fetch, package streaming,
inactive-slot installation, launcher verification, trial start, and health
confirmation without requiring public assets.

The PSP `.text`, launcher `.text`, heap reserve, first-frame time, launcher
handoff time, and ordinary no-check boot path remain ratcheted. Wi-Fi loss,
full Memory Stick, physical power interruption, a deliberately crashing trial,
retry without re-download, the L-button recovery path, and supported-CFW
LoadExec behavior are valuable device investigations. They become required
when a release changes their code paths; otherwise they remain the optional
hardware panel recorded in [Release process](RELEASE_PROCESS.md).

## Primary references

- [GitHub immutable releases](https://docs.github.com/en/code-security/concepts/supply-chain-security/immutable-releases)
- [GitHub release REST API](https://docs.github.com/en/rest/releases/releases)
- [GitHub release asset downloads and redirects](https://docs.github.com/en/rest/releases/assets)
- [GitHub release asset links](https://docs.github.com/en/repositories/releasing-projects-on-github/linking-to-releases)
- [GitHub artifact attestations](https://docs.github.com/en/actions/concepts/security/artifact-attestations)
- [The Update Framework specification](https://theupdateframework.github.io/specification/latest/)
- [Mbed TLS 3.6 ECDSA API](https://github.com/Mbed-TLS/mbedtls/blob/mbedtls-3.6.7/include/mbedtls/ecdsa.h)
- [Mbed TLS 3.6 SHA-256 API](https://github.com/Mbed-TLS/mbedtls/blob/mbedtls-3.6.7/include/mbedtls/sha256.h)
- [PSPSDK LoadExec API](https://pspdev.github.io/pspsdk/group__LoadExec.html)
