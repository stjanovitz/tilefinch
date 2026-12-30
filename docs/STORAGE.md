# Memory Stick storage

For contributors. What Tilefinch writes to the Memory Stick, how large each
file can get, what reclaims it, and what happens to it on a power cut. The
stick is FAT with no journal and roughly 1 MB/s writes, so every writer here is
explicit about its replacement discipline. User-facing guidance ("where your
data lives", what is safe to delete) is in the root
[TROUBLESHOOTING](../TROUBLESHOOTING.md#where-your-data-lives); this page is
the engineering contract behind it.

## Install shapes

A slotted install (the shipped layout) lives at `ms0:/PSP/GAME/TILEFINCH/`:

```
TILEFINCH/
  EBOOT.PBP          frozen launcher (never rewritten by updates)
  slot-a/  slot-b/   program slots; one is active, the other is the
                     rollback copy or the update staging target
  data/              everything the browser writes at runtime
```

`install_paths.c` derives this from `argv[0]`: a program running from
`slot-a/` or `slot-b/` uses the shared sibling `data/` directory. Any other
location (development, flat installs) is unslotted: the data directory is the
program directory itself, and the same file names apply beside the EBOOT.

## Replacement disciplines

FAT on the PSP does not rename onto an existing file, so "write tmp, rename
over" alone does not work once a file exists. Three disciplines are in use;
each file below names the one it uses.

- **tmp + remove + rename** — write `<file>.tmp`, close, try `rename`; when
  that fails (on PSP, whenever `<file>` exists) move `<file>` to
  `<file>.old`, rename the tmp into place and remove `<file>.old`. If that
  second rename fails, `<file>.old` is moved back, so a failed write never
  costs the previous generation. A power cut between the two renames leaves
  `<file>.old` and the completed `.tmp`. Last-page checkpoints and download
  validators read the previous committed `.old` only when the primary is
  absent. They still validate the record, never trust a stage and never
  fall back past a corrupt or inaccessible primary. This rule does not
  apply to credentials or the update journal.
- **backup rotation** — write `<file>.tmp`, rotate `<file>` to `<file>.bak`
  (on FAT the rotation removes the older backup first and retries), rename the
  tmp into place, and roll the backup back if that rename fails. A power cut
  at any point leaves at least one complete generation, and the loader falls
  back to `.bak` when the primary is missing or unreadable — a failed checksum
  for the formats that carry one, a failed parse for `profile.cfg`.
- **newer formats** — a header that says a later release wrote the file
  (an older version started under **Previous versions**) is not damage. For
  `library.bin`, `http-cache.bin`, `local-storage.bin` and always-kept site
  logs the loader does not fall back past such a file, saves refuse to replace
  or rotate it, and nothing it names is swept; the data is back when the later
  release runs again. Until then the offline library shows `OFFLINE LIBRARY
  UNAVAILABLE - UPDATE TILEFINCH`, the cache and local storage start empty and
  are not saved at exit, and that site cannot use Memory Stick storage. An
  always-kept log whose header names another origin (two origins whose names
  hash alike) is kept the same way: it is never truncated, replaced or
  removed for the colliding site, which cannot keep data on the Memory Stick.
- **dual-copy journal** — two fixed-size records (`update-state.0`/`.1`) with
  a generation counter; every store writes the older copy via tmp + rename,
  syncs the file and then the device, and the loader selects the valid record
  with the higher generation. This is the strongest discipline and guards the
  update state machine.

Writers with a disposable staging file hand the open stream and write result
to `tilefinch_platform_finish_file`. It checks the stream and close before
publishing, and discards only the stage on failure. Writers that must retain
their stage for retry use `tilefinch_platform_replace_file` directly. A
missing stage must not consume a good backup, and an I/O error must not be
treated as permission to remove an existing generation.

A rename must name two entries of one directory. The PSP firmware's
`rename()` reports success for a target in another directory but leaves the
file in the source directory under the target's name, and PPSSPP does the
same. The language-pack, voice and update installers share their file steps
in `src/component_store.c`, whose rename refuses a pair whose parent
directories differ.

Every free-space query in the tree goes through
`tilefinch_update_query_free_space()` (`src/update_storage.c`), which reduces
the path to the device string (`ms0:`) on PSP — full directory paths are
rejected by the device service — and uses the full path on host builds.

## Layout map

Sizes are hard bounds from the code, not typical sizes; typical sizes are far
smaller. "Writer" names the owning source file.

### `data/` — settings and session

The launcher or the updater may keep `startup-module.prx` (at most 16 MiB)
and an equally bounded `startup-module.tmp` during replacement. These are derived
executable cache files, not user data. Creation/adoption compares all bytes
with the selected slot's packaged module, then writes `startup-module.prx.receipt`
(less than 1 KiB). Subsequent boots trust matching slot/path and file metadata
without rescanning either executable. This intentionally does not detect
same-metadata corruption; pre-held L and the recovery screen bypass the cache
and remove it (and a fresh install's bundled module), so a damaged copy cannot
wedge the next ordinary boot, which prepares it again. Cache hits
write nothing, and failed preparation uses the ordinary package.
All three files may be deleted safely; none is restored as an update authority.
An explicitly requested app download reclaims them before checking free space;
background version checks leave them alone.

| Path | Writer | Size bound | Evicted by | Discipline |
|---|---|---|---|---|
| `profile.cfg` (+`.bak`) | `browser_profile.c` | ~0.5 MB per generation (100 history + 32 bookmarks + 16 resume points, every field length-capped); typically a few KB | replaced on every save | backup rotation; the loader falls back to `.bak` when the primary is missing, unreadable or unparsable, and then removes an unparsable primary; while a generation only failed to open or read, saves are refused (boot shows `SETTINGS UNREADABLE - NOT SAVING`) and each refused save reads it again: once it is gone or damaged saving resumes, and if it reads intact it is kept for the next boot and this run's changes are not saved |
| `recovery.cfg` | `browser_profile.c` | one checksummed line (≤ ~3.2 KB) | cleared on clean navigation state; ignored if checksum fails | tmp + remove + rename |
| `tabs-session.bin` (+`.bak`) | `browser_tabs.c` | ≤ ~82 KB per generation (5 tabs × 16 KB payload + headers) | rewritten at exit; removed when "restore last page" is off | backup rotation; restore falls back to `.bak`; a session that could not be read is never saved over (boot shows `LAST TABS UNREADABLE - NOT SAVING`): each refused save reads it again, saving resumes once it is gone or invalid, and one that reads intact is kept for the next boot |
| `tab-hibernation.bin` | `browser_tabs.c` | ≤ 16 KB + 16 B header | removed on rehydrate, on disabling hibernation, and at clean exit | tmp + remove + rename |
| `http-cache.bin` (+`.bak`) | `session_persistence.c` | ≤ 5 MB per generation (payload further capped by the 1/2/4 MB cache setting) | user setting 0 removes it; "clear cache" removes it | backup rotation; a torn primary is removed after `.bak` recovery |
| `local-storage.bin` (+`.bak`) | `session_persistence.c` | ≤ 5 MB per generation | disabling the setting removes it; "clear local storage" removes it | backup rotation, as above |
| `youtube-login.bin` | `youtube_login.c` | ≤ 256 KiB | Sign out, clear cookies/YouTube site data, Never save, or Cookies & storage off | opt-in only; checksum, exclusive `.tmp` write and rename (remove + rename when FAT refuses replacement); no backup or exit write |
| `tls-sessions.bin` (+`.bak`) | `tls_session_store.c` | ≤ 64 KB per generation (≤ 16 hosts × 2 sessions × 4 KB) | "clear HTTP caches" removes it; pruned of expired entries at load and save | backup rotation; a torn primary is removed after `.bak` recovery, and the whole file is a plain miss on any checksum, store-version, or Mbed-TLS-version-pin mismatch |
| `entropy-seed.bin` | `psp_entropy.c` | 48 B | replaced once per boot, when the TLS entropy pool first seeds | direct overwrite; a torn, damaged or all-zero file is ignored (it is mixed in but never credited, so losing it costs nothing; see [PSP_TRANSPORT.md](engineering/PSP_TRANSPORT.md#entropy)) |
| `site-storage/p-<sha256-128>` | `session_site_storage.c` | per site, ≤ 4 MB live data, enforcing a 1 MiB Memory Stick free-space reserve; the log is compacted before it passes twice the dead-record threshold plus live data | **Settings → Device & storage → Site data & storage** deletes one; so does the site's **Clear data for this site** | append-only checksummed log keyed by a 128-bit SHA-256 origin hash (with one-time migration from legacy 64-bit FNV filenames); compaction writes `.tmp`, moves the log to `.bak`, renames the `.tmp` into place and removes the `.bak`; a load that finds no log recovers the `.tmp`, else the `.bak` |
| `site-storage/s-NN`, `session-files` | `session_site_storage.c` | as above | deleted at exit; after a crash, at the next boot (only when the `session-files` marker exists) | as above |
| `script-cache/<build>-<hash>.tfsc`, `script-cache/index.tfsi` | `session_script_disk.c` | 8 MB of packs in all (each at most 2 MiB, at most 256), enforcing a 1 MiB Memory Stick free-space reserve, plus an index of at most 9 KB; one `.tmp` pack while a write is in flight | **Keep compiled scripts** off (removes them all), **Clear compiled scripts**, **Clear HTTP caches**, a site's **Clear data for this site** (its packs), least recently used first when full, and the sweep (another build's packs, stray `.tmp`, packs the index does not name) | each pack: written to `.tmp` in idle slices, then remove + rename; index: tmp + remove + rename, and a loader that finds only a complete `index.tfsi.tmp` uses it; a pack or index that fails its CRC-32 is a miss and is removed |
| `boot-overrides.cfg` | `psp_boot_config.c` | ≤ 16 KiB for an in-app save to edit it | user-managed; an in-app save changes only the keys it sets | `.tmp`, then replaces the file, the previous generation kept as `.bak` (read at boot when the file is missing, unreadable or rejected); an in-app save that cannot read a file that is there writes nothing and shows "... NOT SAVED" |
| `tilefinch-last-error.txt` | `psp_script_main.c` | one bounded device-error snapshot (redacted URL ≤ 511 bytes with userinfo/query/fragment stripped, detail ≤ 1023 bytes) | disabling **Save error reports** removes it; a newer saved failure replaces it | tmp + remove + rename; ordinary failures write only when opted in, while a fatal startup failure writes once regardless because the diagnostic UI may never become available |
| `themes/*.tfth` | user-provided (two examples ship with first installs) | ≤ 64 directory entries visited and ≤ 12 valid files retained per chooser scan; each file ≤ 2 KiB, ≤ 24 lines of 95 bytes | user-managed | read-only; the directory is scanned only in the chooser and only the selected file is read at boot |
| `theme.tfth` | legacy user-provided theme | ≤ 2 KiB, ≤ 24 lines of 95 bytes | user-managed | read-only compatibility path for an older Custom selection |
| `adblock.txt`, `adblock-allow.txt` | user-provided | read-only | user-managed | n/a |
| `custom-roots.pem` | user-provided | ≤ 64 KiB, ≤ 64 certificates | user-managed | read-only; read at boot only when **Custom root CAs** is on (see [the trust bundle](../certs/README.md)) |

Last-page recovery observes the committed document, URL revision and scroll.
After two seconds without change it attempts a checkpoint, waiting at least
30 seconds between periodic attempts even on write failure. Explicit saves
do not wait for that timer. Neither path records internal pages or a
temporary Wi-Fi sign-in session.

### Compiled script caches

Compiled QuickJS bytecode of page scripts is kept for the session in two
in-memory tables (`session.c`, `BrowserScriptBytecodeTable`), one for ES
modules and one for classic external scripts. By default neither is written
to the Memory Stick (`http-cache.bin` holds response bodies only): installed
offline apps carry their own bytecode, and the opt-in **Keep compiled
scripts** tier below is the only other on-card bytecode.

| Table | Ceiling | Key | Dropped by |
|---|---|---|---|
| ES modules | 1 MiB (512 KiB strict profile), `BrowserConfig.module_bytecode_cache_limit` | module-map name, response URL, top-level site, strip flags, SHA-256 of the exact source | LRU to admit a store, clear cache, optional-memory reclaim, the Budget reclaim hook, teardown |
| Classic external scripts | 3 MiB (1.5 MiB strict profile), `BrowserConfig.classic_bytecode_cache_limit`; a script over 768 KiB of source is not stored | compile name, request URL, top-level site, ResourceLoader segment ordinal, compile type, SHA-256 of the exact source | as above |
| Lazy webpack bundle records (not bytecode; below) | 96 KiB, `BROWSER_LAZY_BUNDLE_RECORD_DEFAULT_BYTES` | a fixed record name, request URL, top-level site, record format, SHA-256 of the exact source | as above, and the reclaims take them last |

Both are charged to the page Budget as `SESSION` memory, at most 128 entries
each, and the table itself is allocated on the first store. An entry outlives
the HTTP response it was compiled from, which the smaller response cache
(shared with images and stylesheets) would evict before a revisit. A lookup
hashes the fetched bytes and
reuses bytecode only for byte-identical source; bytecode is never used to
satisfy a request. Before the page Budget refuses an allocation, the engine's
reclaim hook evicts least-recently-used entries from the fuller table, and the
script loader makes room the same way before it caps or skips a page script
for memory pressure, so the caches can slow nothing but a later revisit. A store needs 3 MiB of Budget
headroom beyond the copy and `64 KiB + 4 x source` of JavaScript heap, and
entries the current document used are not evicted to admit more of the same
load (the first scripts of a load are kept and hit on the next).

A script is normally stored after the load, not during it: the load only
hashes the source and keeps the compiled script, and the page's idle work
serializes one queued script per quiet turn into its table. A ResourceLoader
segment's evaluation runs the compile its preflight queued. Classic scripts
and modules share one queue of at most 128 entries. A classic script that
finds it full is not queued (the next visit compiles it again); a module
stores the oldest queued entry first, during the load. A module serialized
while its graph is still loading is smaller than at idle, so a graph of more
modules than the queue holds keeps more of its compile work in the table's
bytes that way, and an entry the table has no room for is dropped without
being serialized. The queue is the page's own JavaScript memory: a page left
before its idle turns stores the oldest queued scripts, up to 256 KiB of
their source, as it closes and drops the rest (the next visit compiles those
again and stores them then); a cache clear and JavaScript heap pressure drop
queued stores too. Because a classic script is serialized after it has run,
the functions it called during the load are stored compiled rather than as
text to compile on first call: the entry is larger than one stored at compile
time, and a revisit skips those compiles.

A lazily split webpack bundle (`js_lazy_webpack.c`; see
[Lazy webpack bundles](engineering/SCRIPT_MEMORY.md#lazy-webpack-bundles)) has
no bytecode in these tables; its factories compile when they first run. Every
load of one plans the whole bundle (a lexer pass that finds the factories). A
bundle record (`src/session_lazy_bundle.c`) keeps the plan of one exact byte
sequence: the factory table (32 bytes plus 12 per factory). It says nothing
about the factories' syntax, which is checked when each factory first
compiles, on every load. A later load of the same bytes on the same site
skips the planner; anything else, including a record from another bytecode
ABI, engine build, release or record format, plans as a first visit does. A
lookup hashes the
bytes only when a record for the same site, URL and length exists, so a
first visit hashes nothing; the record of a first visit is queued with a
reference to the response body and digested at idle, 64 KiB per quiet turn,
then stored. The queue (at most 16 records and 8 MiB of referenced bodies)
belongs to the session and is dropped by a cache clear, a site's data clear
and teardown. Both reclaims go to it first: a queued record holding the last
reference to its body has its digest finished there and then (CPU only, no
allocation) and lets the body go, so memory pressure costs the deferred
hash, not the record. No-store responses are never recorded.

A response whose `Cache-Control` carries `no-store` runs from source every
time, whether it is a classic script, a module root or an imported module;
its bytecode is not kept (it contains source text, for
`Function.prototype.toString`: every classic script's, and that of modules
under 8 KiB, which keep their text for that reason; larger modules are
compiled without it). `data:` and `blob:` scripts, opaque-origin
documents and captive sign-ins never use the classic table. Installed offline
apps keep their own source-bound bytecode in `.app.pack` (see
[`data/offline/`](#dataoffline--offline-library)); restored into the response
cache for the app's launch, it is consulted before the table.

#### Keep compiled scripts (persistent tier, off by default)

**Settings → Device & storage → Site data & storage → Keep compiled
scripts** keeps the compiled scripts of the two tables, and the lazy webpack
bundle records, in `data/script-cache/` across restarts, so a page visited before an exit or a
power-off restores its scripts instead of compiling them. It is off by
default; the row shows the space its files use, **Clear compiled scripts**
empties it, and turning it off removes its files. boot.cfg's
`module_cache_dir=` (and `module_cache_write=1`) names another directory
for development and then takes precedence over the menu.

- One pack per group of records that share a table, compile name, URL and
  top-level site: a MediaWiki `load.php` response and its segments are one
  file. A pack holds each record's segment ordinal, compile flags, source
  length and SHA-256 with its bytecode, and ends with a CRC-32 of the file.
  The file name starts with this build's engine fingerprint, and the group
  hash covers the fingerprint, pointer width and bytecode ABI, so packs of
  another build are never read and are swept.
- The index (`index.tfsi`) lists the packs with their size, a hash of their
  top-level site and when they were last used. It is read once, the first
  time the tier is used; a script it does not name costs no card access.
- On a RAM miss for a script whose group the index names, the whole pack is
  read at most once per page load, its CRC checked, and its records copied
  into the RAM table, where the lookup finds them by source digest exactly as a RAM
  hit (after the same fetch, CSP, SRI, CORS and MIME admission). A module
  record the RAM table has no room for (the current load's own records are
  never evicted for it) is restored straight from the pack it was read in,
  with the same length, flags and source digest check, and kept nowhere. A
  pack that fails the check, or whose bytecode does not restore, is removed
  and the script compiles.
- A page with more module bytecode than the module table holds (dozens of
  modules) would otherwise keep only its first modules.
  While the tier may write, a module the table cannot take is serialized
  into a write queue instead, and an unwritten module record that another
  load evicts from the table moves to the queue rather than being lost. The
  queue holds at most 64 records and twice the module table's ceiling, is
  charged to the page Budget as optional memory, is the first thing the
  Budget reclaim hook frees after deferred bundle records, gives way alone
  (by what is needed) before a full layout rebuild short of memory reclaims
  the page's other caches, and is emptied by every clear (**Clear compiled
  scripts**, **Clear HTTP caches**, a site's **Clear data for this site**,
  turning the tier off or site data being blocked). On a page whose script
  heap needs that memory before the load goes idle, the queued records are
  dropped and the page keeps what it kept without the queue.
- Writing is idle work only: after the page's idle turns have stored its
  scripts in RAM, further idle turns write the RAM records not yet on the
  card and then the queued module records, 16 KiB per turn, to
  `<pack>.tmp`, and rename it into place when it is complete; the index is
  saved once nothing is left to write. Before a write, least recently used
  packs are removed, one per turn, until the new pack fits under 8 MB and
  256 files. A group larger than 2 MiB stays in RAM
  only.
- The first idle turns of a session that writes sweep the directory in
  bounded slices (8 entries, 2 ms) and remove other builds' packs, stray
  `.tmp` files, `.tfmb` per-module record files (a layout this tier never
  reads) and packs the index does not name (a pack published just before a
  crash or power cut).
- Nothing is written during a captive sign-in or while **Cookies & storage**
  blocks site data, and no-store responses, `data:`/`blob:` scripts and
  opaque-origin documents never reach the tables it writes from.

It is off by default because it writes to the Memory Stick on its own,
during the idle turns of pages you only read: card writes and wear, and up
to 8 MB of space, that nobody asked for. The writes wait until the page's
scripts have run and been stored in RAM, so they do not hold up the load,
but the card stays busy for those idle turns after it. A later visit, after
a restart, reads each pack it needs once instead of compiling the scripts in
it. Every entry is checked before use: a pack must name this build's
engine fingerprint and bytecode ABI and pass its CRC-32, and a record is used
only for byte-identical source (its SHA-256) after the same fetch, CSP, SRI,
CORS and MIME admission as a fresh script. A pack that fails is removed and
its scripts compile, so a stale or damaged entry costs a card read, never
a wrong script (the CRC-32 catches damage, not a deliberate forgery; see
[Security model](SECURITY_MODEL.md)). What it saves is the compile time of
the scripts that are unchanged since the last visit: little on a page that
compiles little or whose scripts change between visits, more on a
script-heavy page revisited after a restart.

### Site storage

`localStorage`, `sessionStorage`, and the origin-private file system
(`navigator.storage.getDirectory()`) share one store in the browser session,
kept per origin and allocated on the first write. By default everything is
in RAM:

- Same-origin documents in one tab share its `sessionStorage`, including
  across navigation and tab hibernation. Other tabs have separate session
  entries. Closing a tab retires them; `localStorage` and OPFS remain
  shared by the origin.
- Each origin starts with a 32 KiB allowance (keys and values both count).
  When a write would pass it, the allowance doubles in the background, up to
  512 KiB per site and 1 MiB across all sites, but only while at least 3 MiB
  of the browser's budget would stay free. An OPFS file in RAM is at most
  64 KiB. A site can count on 256 items; past that the byte allowance and the
  browser's budget decide, up to 16,384 per site and 32,768 in all.
- A site that cannot grow gets `QuotaExceededError` for that write, and the
  browser offers the Memory Stick once: the prompt names the site, how much
  it has stored and needs, the 4 MiB Memory Stick limit, and the free space.
  **X** keeps the site on the stick for this session, **Triangle** always,
  **O** keeps it in RAM for the rest of the session. The page may need a
  reload to retry what failed.
- On the Memory Stick a site may store 4 MiB (1 MiB per value, 512 KiB per OPFS
  file). Only its keys and file offsets stay in RAM; values are read when
  the page asks. A this-session file is deleted at exit. An always-kept
  site is loaded on its first use each boot, without its `sessionStorage`.

**Permissions & controls → Site storage** sets a site's standing choice:
Ask (the default), Memory Stick, or RAM only (never offered).
**Settings → Device & storage → Site data & storage** lists the sites holding
data with their size and place; Left/Right changes a site's choice there, and
X opens it to change the choice or delete its data after a confirmation. The
same screen turns the offer off for every site and holds the caches,
**Save RAM storage at exit**, and the clear-all actions. **Clear data for this
site** empties a site but keeps its choice. **Clear local storage** removes every site's
`localStorage`, in RAM, in the snapshot, and on the Memory Stick; sites keep
their choice and their OPFS files. **Clear session storage** covers every
site's `sessionStorage` and the OPFS of sites not kept always.

The Memory Stick files are append-only logs. Each record header carries a
checksum over the header and key, so the index loads without reading
values; each value carries its own checksum, checked when read. A torn or
damaged record ends the load, and the next append overwrites it; a read
error fails the load and leaves the file as it is. Dead
records are compacted away at load and before the log grows too large. A
clear (a page's `localStorage.clear()` or `sessionStorage.clear()`, or
**Clear local storage**) rewrites the site's log without the cleared values,
or deletes it when nothing is left, so cleared values do not stay readable on
the card; **Clear local storage** reports failure when it cannot. A single
`removeItem` only logs the removal: its old value stays in the log until the
next compaction. sessionStorage records found in an always-kept log at load
(written in an earlier session) are compacted away at once. A log is
version 1, which older releases read, until it holds an empty key or a key
with a NUL character; it is then marked version 2, which a release that
reads only version 1 leaves untouched instead of misreading. Every compaction writes the lowest version its live
records need, so a `sessionStorage` key, dead after the next load, never
keeps a site at version 2. A captive-portal session gets an empty RAM-only store of its own, and the
**Save RAM storage at exit** snapshot never includes a site on the Memory
Stick. That snapshot is off by default, so without a per-site choice nothing
a page stores reaches the Memory Stick.

#### Saved video login (opt-in)

The native video provider offers to save a newly verified login. The default
is **Ask**, with **Not now** selected. **Always** is an explicit remembered
choice; **Never** removes the saved file and suppresses future prompts.
`data/youtube-login.bin` contains only the provider's secure, unpartitioned
cookies, never a password or the sign-in service's cookies. It is bounded to
256 KiB and the session cookie-entry limit, checksummed, and replaced through a
temporary file. There is no backup copy. The checksum detects corruption; it
does not encrypt or authenticate the file. Anyone holding the card may be able
to use the saved session.

Restoration is transactional at boot; invalid, expired, or budget-refused
data cannot overwrite a live cookie jar. Failed saving leaves the current
session working. Ordinary refreshes and exit do not write this file.
Sign out, clearing cookies, clearing the provider's site data, selecting
Never, or disabling Cookies & storage removes it. Preference changes use the
existing profile-saving path independently of the credential file.

### Exit saves and other `data/` files

Each discipline can briefly hold up to three generations of a file
(`.tmp` + `.bak` + primary) while a save is in flight; budget accordingly for
the two 5 MB site-data stores. Stale `.tmp` files from an interrupted save are
truncated and reused by the next save of the same file.

`http-cache.bin` and `local-storage.bin` are written **only during the exit
cleanup** — there is no periodic mid-session save — so a power cut during a
session loses everything cached or stored since the last clean exit, even
though the files themselves are backup-rotated and always readable. The exit
save pre-flights free space and reports a refusal or failure on screen
(see [Free-space requirements](#free-space-requirements)) instead of only
logging `site-data-save … save-failed`.

When booting to native HOME, neither file is read before the first interactive
frame. Restoration is sequential and transactional in bounded 16 KiB idle
slices: a target store is unchanged until the whole file validates. Local
storage must finish before the first real navigation proceeds; an unfinished
cache restore is cancelled when navigation starts, because the cache is an
optimization and must not overwrite responses produced by the new page. If
navigation cancels a cache snapshot before it was read, exit keeps that
on-disk generation instead of rotating an empty live cache over it. Likewise,
when `local-storage.bin` could not be read (an I/O error, a memory or limit
refusal, or a load that could not start or finish), exit leaves that file and
its `.bak` untouched, so localStorage written in that session is not kept and
the next boot reads the snapshot again; clearing local storage in that session
retires the snapshot as usual. Booting directly to a page retains synchronous restoration so author script
observes the persisted local-storage state from its first instruction; a
snapshot that restore could not read is kept at exit the same way. Profile
settings and bookmarks live in `profile.cfg` and remain part of the pre-HOME
load because the native UI needs them.

Playback-position saving is opt-in under Settings → Video → Save playback
position (Off for new and older profiles). While enabled, progress is updated
in RAM about every ten seconds and persisted on player close/navigation,
suspend, completion, or clean exit—not on every playback tick. Clear playback
positions forgets the saved list; switching saving Off also clears it. Continued
playback can create a new position only while saving is enabled. These are
separate from the Resume saves option for interrupted offline downloads.

The content blocker's cumulative total is session-only. It is shown in the
current UI but is neither loaded from nor written to `profile.cfg`, so a page
which blocks requests does not turn a cosmetic statistic into a profile save.

Failure-report saving is opt-in under Settings → Device & storage → Save error
reports. With it Off, ordinary navigation, network, and media failures remain
on screen and do not touch the Memory Stick. Turning it Off also removes the
old snapshot. Fatal startup failures retain a one-shot on-card report because
the Help surface may not be reachable.

By default, `tls-sessions.bin` is written only during explicit suspend or
controlled-exit flushes (curl's session cache is dumped there through
`curl_easy_ssls_export`) and read back once when the transport is first
brought up, on the owned PSP transport only. The global **TLS ticket saving**
preference removes and suppresses this file while leaving process-local reuse
enabled. At ≤ 64 KB it is negligible beside the two 5 MB
stores and needs no separate free-space pre-flight; a save that cannot
complete simply leaves the prior generation and the next connection pays a
full handshake. It holds no browsing content, only the opaque TLS resumption
tickets, which are cleared with the caches.

`psp_boot_config_write_overrides()` both creates and edits
`boot-overrides.cfg` (or `boot.cfg` on an install without slots). A settings
save (Wi-Fi profile, developer URL) names the keys it sets: their last lines
are replaced, a missing key is appended, and every other line, comments and
hand-set keys such as `file_kb=` or `module_cache_dir=` included, is kept as
it was. The edit starts from the file the loader would read (the file, else
its `.bak`, else an empty file). A file that is not there, or that is read but
rejected by the loader (a line over 1,600 bytes, an invalid value), was not
in effect, so the save moves on to the `.bak` and then to a fresh file. A file
that is there but cannot be read (any open failure other than "not found",
which on the PSP is firmware error `0x80010002`, or a read error) may be the
one in effect: the save writes nothing and the setting shows "... NOT SAVED".
So does a file too large to edit. The compatibility import calls it only when
the overrides file did not load at boot; when that file is present but
unreadable, the import leaves it alone and the imported values stay active
for that session only (`tilefinch-config: legacy-overrides=active-not-saved`
in a validation log). The new
file is written to `.tmp` and replaces the old one, which becomes `.bak`, so a
complete generation exists at every instant and a power cut costs at most the
change being saved.

### `data/update/` and the slots — signed updates

| Path | Writer | Size bound | Evicted by | Discipline |
|---|---|---|---|---|
| `data/update-state.0` / `.1` (+`.tmp`) | `update_journal.c` | 174 B each | never (rollback state) | dual-copy journal, file + device sync |
| `data/update-declined` (+`.tmp`) | `update_journal.c` (launcher recovery screen) | 174 B | removed when the Update page retries or discards the trial; a leftover copy matches no later journal record and is ignored | tmp + remove + rename, no device sync (a lost copy only shows the recovery screen once more); see [Secure updates](SECURE_UPDATES.md) |
| `data/update/package.part` | `update_client.c` | ≤ 32 MB (manifest-capped) | removed on cancel, on failed verification, and by the install job when it reaches COMPLETE; swept at update-session startup whenever the journal shows no trial in flight; truncated by the next download | single file, verified by size + SHA-256 before use |
| `slot-a/`, `slot-b/` | `update_installer.c` | ≈ package size each (packages store files uncompressed; offsets must sum to the package size) | the non-active slot is replaced by the next update | staged as `slot-X.tmp` (per-file SHA-256 + sync, then `slot.tfum`, `slot.tfut`, 33-byte `TARGET`, and `READY` markers, device sync), promoted by directory rename with `.old` fallback |
| `slot-X.tmp/`, `slot-X.old/` | `update_installer.c` | ≈ package size, transient | removed by the next install attempt (bounded sweep: ≤ 256 entries, depth ≤ 8) | n/a |

Fresh-install slot A also includes one build-paired `startup-<sha256>.prx` (at
most 16 MiB). It is an installed executable, not page data; only the matching
launcher's journal-free default boot uses it. Updates do not ship it and never
depend on this first-install shortcut. An approved app download reclaims
matching bundled duplicates in both slots; the slot PBPs and unrelated files
are left untouched. A bundled module whose startup returns a failure is also
removed so the next boot does not retry it.

Space checks are pre-flight, honest, and use the device-string query:

- **Before downloading** a package: `2 × package_size + 4 MB` free, else
  "NOT ENOUGH FREE SPACE FOR UPDATE" (`update_client.c`).
- **Before extracting** into the staging slot: `package_size + 4 MB` free,
  else "NOT ENOUGH FREE SPACE TO INSTALL" (`update_installer.c`).
- If the stick fills **mid-download** or **mid-extraction** despite the
  margin, the failure is reported as a generic download/extraction error, the
  part file or staging tree is left for the next attempt's cleanup, and both
  slots and the journal are untouched — the running version is never at risk.

Peak stick usage for a staged update, beyond the browser's own data files:
both slots (≈ package size each), `package.part` (≤ package size), and the
staging tree (≈ package size) coexist between download and promotion, with the
retired slot briefly held as `slot-X.old` before its bounded removal. With the
32 MB package ceiling that is ≤ 128 MB absolute; for a release of size *P*,
budget `2 × P + 4 MB` free at download time — the governing pre-flight — on
top of the installed `2 × P` footprint.

### `components/` — optional signed data

Optional components are siblings of the browser slots so A/B browser updates
neither duplicate nor delete them. Voice uses `components/voice-en-us/`;
glyph packs use `components/glyph-ja/`, `glyph-zh-hans/`, `glyph-zh-hant/`,
`glyph-ko/`, `glyph-emoji-color/`, `glyph-cyrillic/`,
`glyph-latin-extended/`, `glyph-arabic/`, `glyph-hebrew/`,
`glyph-devanagari/`, and `glyph-bengali-assamese/`. A user-built
video decoder uses `components/swdec/`
and contains exactly `tilefinch-swdec.prx`, `swdec-meload.prx`, and the small
`component-info.txt` ABI record. Tilefinch never writes or updates those
three files; the user replaces them together after a decoder-ABI change.

Each glyph directory has bounded `candidate.tmp`, `active`, and `previous`
generations. A completed generation contains `pack.tfgf`, the verified signed
envelope/metadata, and a `READY` marker written last. Promotion rotates active
to previous; removal first writes and device-syncs `UNINSTALLED`, then deletes
both generations. The resolver honors that marker before either generation,
so a power cut cannot resurrect a removed pack. The next verified promotion
is the only operation that clears it.

TFGF files are capped at 32 MB, although the published regional packs are
expected around 1 MB and color emoji around 5 MB. With Embedded selected,
Tilefinch performs no glyph-component storage I/O at boot. A selected pack's
signed identity and bounded index are read once. The existing parser text pass
records script-range hints; if a page needs another installed language pack,
the app verifies and attaches at most one candidate per frame, with no more
than two lazy additions and four attached packs total (selected language,
emoji, and the additions). Page rendering queues cache misses and the app pump
reads at most one 16 KiB block per call. A block whose read fails leaves
the queue, so the other blocks are still served; after four failed reads in
a row the pack serves no more glyphs that session and its text falls back as
if it were not installed. This runtime path never writes.
Install/update downloads to `candidate.tmp/glyph-component.part` in the pack's
own directory, creating the directory and emptying `candidate.tmp` only when
the download begins (selecting a pack, as the offer's size question does,
writes nothing), and renames it to `pack.tfgf`
in place, because a staged file never has to move between directories. It
preflights the signed download and candidate space through the PSP-safe
free-space helper. A failed download removes the part; a failed staging leaves
it for a retry until the next attempt or removal empties the directory.

The in-page language-pack offer ([TEXT_BIDI.md](TEXT_BIDI.md#in-page-install-offer))
adds no storage path. Deciding whether to show it reads nothing for ordinary
pages; for a page whose census qualifies it runs the resolver's few `stat`
calls once, and it never writes. Its **Install** is the menu's install above.
Native UI translations live in `data/ui-language/<code>-vN.tful`, at most
128 KiB per supported non-English language plus one installation temporary.
Only explicit installation writes them, and a successful install removes
that language's older-version files; startup verifies the selected file's
SHA-256 against the browser catalog. Missing, incompatible or corrupt data
falls back to English. Painting never reads or writes these files.

**Don't ask again** answers and the **Offer language packs** switch are one
append-only `GLYPHASK` record (a pack bit mask, then 1 for Off) in
`profile.cfg`, written only while something is declined or the switch is
Off; a build that does not know the record skips it. The size question reads signed metadata into
RAM only. Which sites were already offered is session memory
and never persisted.

### `data/offline/` — offline library

| Path | Writer | Size bound | Evicted by | Discipline |
|---|---|---|---|---|
| `library.bin` (+`.bak`) | `offline_library.c` | ≤ 32 KB | never (12-item index) | backup rotation; loader tries primary, `.tmp`, then `.bak` |
| `library.bin.recovered` | `offline_library.c` | 9 bytes (`%08x\n`) | deleted by the load whose complete sweep finds no unlisted file at or below its ID | written before the index that relies on it, only after a damaged newer generation forced recovery from an older one (not when `.tmp` is loaded because the primary is missing); unlisted files of IDs up to the recorded one are kept and those IDs are not reused; orphans above it are swept; an unparsable marker triggers a rescan for the highest ID |
| `<id>.article.html` (+`.bak`) | `offline_library.c` | ≤ 1 MB each | user delete; replaced when the same URL is saved again | backup rotation; length + FNV checksum verified on read; a storage read error stops replacement |
| `<id>.app.html`, `<id>.app.pack`, `<id>.app.icon` | `offline_library.c` | ≤ 1 MB markup + 1.5 MiB/32 same-origin responses + 1 MiB optional source-bound classic-script bytecode + 160 KiB pack metadata + 1 KiB icon | user delete or reinstall | each generation has a fresh id; lengths and FNV checksums gate restore, compiler-ABI mismatch falls back to retained source, and the index publishes before the prior generation is removed; while an app runs, a precompiled script's source is read back from `.app.pack` on demand and verified against a 64-bit FNV hash taken at launch; Library → Saved → Recompile (after an update changed the compiler) writes a complete new generation the same way and removes the old one only after the index names the new one |
| `<id>.video.mp4`, `<id>.audio.mp4` | `offline_download.c` | ≤ 512 MB per stream | user delete | `.part` renamed into place after exact-length ranged download |
| `<id>.video.part`, `<id>.audio.part` | `offline_download.c` | ≤ stream size | resumed, or reclaimed by the orphan sweep | append-only; size re-validated against the index on load |
| `<id>.video.identity` | `offline_download.c` | 32 bytes | removed once the item is Ready; user delete; orphan sweep | SHA-256 of the encoded representation (provider object ID and revision, else the exact media URL); a resume appends only when it matches. A download without one (begun by an older release) resumes when the index's lengths, itags and split flag match, and then gets one. A storage error checking the receipt or payload pauses without discarding the existing bytes |
| `<id>-<stored name>` | `file_download.c` | ≤ 512 MiB each | explicit Delete | published only after a completed, flushed HTTPS stream; the stored name is printable ASCII (below) |
| `<id>.file.gone` | `offline_library.c` | one filename | removed when Delete finishes, or by the next load's sweep | written and flushed before the index drops the item |
| `<id>.file.part`, `<id>.file.meta` (+`.tmp`, `.old`) | `file_download.c` | ≤ 512 MiB body + bounded URL/validator | explicit Delete; orphan metadata/partials swept | matching If-Range and Content-Range and the same final URL (including query, excluding fragment) required for append; no cookies/passwords |
| `PSP/GAME/.tilefinch-unpack-<id>/` | `zip_install.c` | ≤ 256 MiB, 512 entries | cancelled/failed attempt cleanup; manual USB cleanup after power loss | created exclusively after native Install confirmation; complete CRC-checked tree renamed once |
| `PSP/GAME/<app>/` | `zip_install.c` | ≤ 256 MiB installed data, 64 managed installations | confirmed Installed homebrew removal or manual USB cleanup | no overwrite, automatic execution, firmware changes or plugin activation; source ZIP retained |
| `PSP/GAME/<app>/.tilefinch-homebrew` | `zip_install.c` | 80 bytes, or 208 with a title | successful app removal | checked folder name/local ID, no URL or credentials; independent of the ZIP's library record; kept through interrupted removal |

The library holds at most 12 items. Saves are refused up-front with honest
messages when space is short: articles need `1 MB + 256 KB` free
("not enough free Memory Stick space"), video downloads need the remaining
bytes plus an 8 MB reserve (the item is set to *paused*, not failed), and a
web-app install needs its measured package plus 256 KiB. Each
`offline_library_load()` runs a bounded sweep (≤ 128 directory entries) that
deletes recognized library-named files whose id is not in the index, so parts
and articles stranded by a power cut between file publication and index
promotion are reclaimed lazily. Files it does not recognize are never touched.
A load that has to correct the index (an interrupted download reset to
paused, a confirmed missing or incomplete file marked failed, a recovery
from `.tmp` or `.bak`) uses
the corrected index even when it cannot be written, as on a full or
write-protected card, so saved items still open and can be deleted to free
space; the next `offline_library_load()` or change writes it. After a
recovery from `.tmp` or `.bak` that could not be written, that load skips
the sweep.
A downloaded file keeps two names. Its title in the index is the server's
name as UTF-8 (a basename in NFC, with controls, bidi overrides and FAT's
reserved `<>:"|?*` replaced by `_`, cut to 127 bytes between whole
characters with its extension kept), and the Downloads list, **Save file?**
and the browser's pages show it. Its stored name on the Memory Stick is the
title with each non-ASCII byte written as `%XX`, cut between whole
characters to 127 bytes with the extension kept, so the firmware's FAT layer
only ever sees printable ASCII; the 8-digit ID in front keeps every stored
name unique. The firmware reads a file name's other bytes as Shift-JIS: a
PSP creates, opens and removes a file named in UTF-8 or Latin-1 by the same
bytes, but lists it under a different, cut-short name (a UTF-8 Arabic
`عربي.txt` lists as its first seven bytes, a Latin-1 `café.txt` as `caf`),
so a folder listing, or a computer over USB, would not find it by its name.
Every title an earlier release wrote is printable ASCII, which is its own
stored name, so those files are found where they were saved. An index with a
non-ASCII file title is written as version 7; a release that reads at most
version 6 leaves such an index alone instead of looking for the file under its
title.

A downloaded file is published under its stored name (`<id>-<stored name>`),
which the sweep cannot tell from a file it does not own, so Delete first
writes the name to `<id>.file.gone` and removes that note once the file is
gone; the sweep finishes a note left by a power cut (a note without its
closing newline is torn and only removed). A release that does not know the
note ignores it.

### `data/screenshots/` — captures

| Path | Writer | Size bound | Evicted by | Discipline |
|---|---|---|---|---|
| `tilefinch-<date>-<tick>.png` | `screenshot_png.c` | ≈ 385 KB each (480×272, uncompressed PNG) | **nothing** — manual deletion over USB only | tmp + rename (names are unique, so no replacement window) |
| `tilefinch-<...>.png.tmp` | `screenshot_png.c` | ≈ 385 KB, transient | removed when its capture finishes or is cancelled; orphans swept when the directory is opened for the next capture | n/a |

There is no count cap and the in-browser list shows at most 32 entries, so older captures keep consuming space silently. Two things are
bounded: a capture interrupted by a crash strands a `.png.tmp`, and the next
capture sweeps those (bounded walk of ≤ 128 directory entries; only names
this writer could have produced are removed); and each capture pre-flights
free space with `tilefinch_update_query_free_space` before it starts,
refusing with "MEMORY STICK FULL - SCREENSHOT NOT SAVED" when the query
reports under 1 MB. If the query is unavailable the capture proceeds rather
than refusing on a guess, and a write that then fails reports the same
full-stick message when free space is short, or "SCREENSHOT SAVE FAILED"
otherwise.

### Diagnostic builds only

With `TILEFINCH_PSP_VALIDATION_LOG=ON` (off in release builds), a slotted
installation writes `data/tilefinch-validation.txt` and
`data/tilefinch-crash.txt` under the shared `Tilefinch/` directory. A
standalone diagnostic EBOOT writes them beside itself. Each is rotated to a
single `.previous` generation per boot. The crash record is a fixed 512-byte
overwrite-in-place slot; the validation log is append-only and unbounded
within one session. The diagnostic build identifies the directory on its
boot surface and in a startup status message. `dump_frame` boot options write
fixed-name `.ppm` frames beside the EBOOT.

### On-screen diagnostic QR

**Help & diagnostics → Diagnostic QR** is a read-only transport for the existing
logs. A release build reads `tilefinch-last-error.txt` if present. A validation
build can additionally read the current and previous validation/crash logs;
because the current validation log is normally buffered, the explicit
**Build report** action flushes it once before reading. There are no reads on
boot or any frame path, and report paging performs no further Memory Stick
I/O. Closing the screen frees the in-memory compressed bundle. No QR image,
copy, index, or cache is written to storage. See [Diagnostic QR
reports](DIAGNOSTIC_QR.md) for the format and bounds.

## Free-space requirements

Hard-bound figures; the browser refuses (with the quoted message) rather than
degrading when a pre-flight fails.

| Activity | Minimum free space | Enforced by |
|---|---|---|
| Browsing, site data off | ~2 MB (settings, recovery, tab session, all generations) | not enforced; writers fail individually and keep the prior generation |
| Browsing with disk cache and local storage on | + up to 15 MB per enabled store (3 × 5 MB generations during a save; disk-cache payload further capped at 4 MB) | pre-flight in the exit cleanup (`psp_script_main.c`): one new generation per enabled store, sized from what that store would write now (`browser_session_persistence_planned_bytes`) plus 64 KiB for cluster rounding (the configured cache size, or 5 MB for local storage, when a store cannot be sized) — else the save is refused with "MEMORY STICK FULL - SITE DATA NOT SAVED" and the prior generation is kept |
| Keeping a site's storage on the Memory Stick | up to 4 MB per site, plus a transient second copy while its log is compacted | each new log and each write needs its own size plus a 1 MiB reserve free (`session_site_storage.c`), else that write fails; the prompt shows the free space |
| Keep compiled scripts | up to 8 MB, plus one pack (at most 2 MiB) in flight | each pack needs its own size plus a 1 MiB reserve free (`session_script_disk.c`); a pack that does not fit, or that the card refuses, is dropped and that group stays in RAM for the session |
| Saving an offline article | 1.25 MB (1 MB article + 256 KB reserve) | pre-flight in `offline_library_save_article` |
| Recompiling an offline web app | the current markup + pack + icon + 256 KiB | pre-flight and a 256 KiB re-check after the new generation is written, in `offline_library_recompile_web_app` |
| Installing an offline web app | previewed document + typed resource pack + icon + 256 KiB | preview measurement; confirmed pre-flight (document + captured bodies + icon + 256 KiB) and a 256 KiB re-check after the streamed pack is written, in `offline_library_preview_web_app` / `offline_library_save_web_app` |
| Downloading an offline video | remaining stream bytes + 8 MB reserve | pre-flight in `offline_download.c` (pauses, does not fail, the item) |
| Downloading + staging an update for a release of size *P* | `2 × P + 4 MB` (≤ 68 MB at the 32 MB package ceiling) | pre-flights in `update_client.c` and `update_installer.c` |
| Taking a screenshot | 1 MB (one ≈ 385 KB capture plus headroom) | pre-flight in `psp_screenshot_destination`; total stored captures are still unbounded |

## What survives a power cut

- **Always**: both program slots, the update journal, the offline index and
  every published article/video (backup-rotated or immutable), and site data
  (backup-rotated).
- **At-most-one-generation loss**: settings, bookmarks and history
  (`profile.cfg` falls back to `.bak`, so a cut costs at most the save that
  was in flight), tab session (falls back to `.bak`), boot settings
  (`boot-overrides.cfg` falls back to `.bak`), in-flight video `.part`
  progress (re-measured on next load).
- **The last few writes**: an always-kept site's Memory Stick storage.
  Each record is flushed out of the C library's buffer before the write is
  reported done, so a full card or a write error fails that write and
  nothing after it; the card's own write caching is not synced, so a cut can
  still lose the newest records. A torn record is dropped at the next load
  and every record before it survives. A read error while loading fails the
  load (the site's storage is unavailable until a later load succeeds)
  instead of ending the log there.
- **A cache, rebuilt as you browse**: `script-cache/`. A cut during a pack
  write leaves a `.tmp` the next sweep removes; a cut in the index's
  remove-rename window leaves its complete `.tmp`, which the next start
  reads; packs written after the last index save are removed by the next
  sweep and compiled again.
- **Recovered from the previous committed file if present**: `recovery.cfg`
  and the resumable download validator (`.file.meta`).
- **Lost if the cut lands in the remove-rename window**:
  `tab-hibernation.bin` (that tab's history) and `data/update-declined`
  (the safe-start screen shows once more).
