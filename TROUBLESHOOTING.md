# Troubleshooting

This page is for PSP owners: fixes for the problems people actually run
into, roughly in the order they meet them. **Menu → …** paths start from the
menu that Select opens in Tilefinch; other paths are in the PSP's own XMB.

## Wi-Fi won't connect

The PSP's Wi-Fi hardware is from another era. With the latest ARK-4 custom
firmware, WPA2 networks work; otherwise the PSP joins only WPA (TKIP) or open
networks. Most routers can offer a WPA/TKIP guest network for it. Set the
network up in the PSP's own **Settings → Network Settings** first, and make
sure its connection test passes there before suspecting the browser.

Tilefinch connects through a saved PSP connection profile, the first one by
default. To use another, choose it in **Menu → Settings → Device & storage →
Wi-Fi profile**. You can also set `network_profile=<N>` (the 1-based position
of the saved connection) in `PSP/GAME/TILEFINCH/data/boot-overrides.cfg`;
create the file if it does not exist, with one `key=value` per line.

For a failure you want to share, turn on **Menu → Settings → Device & storage
→ Wi-Fi diagnostics**, retry the connection, then open **Menu → Help &
diagnostics → Diagnostic QR**. The verbose connection report stays in RAM:
ordinary connections do not write a diagnostic file. It includes connection
phases, firmware error codes, profile number and basic configuration flags,
but no network name, password, IP address or MAC address. Turning the option
Off or exiting clears it.

## A secure page says its certificate failed

Check the PSP's date and time in the XMB under **Settings → Date & Time
Settings**, then retry. HTTPS certificates are valid only for a stated date
range, so a PSP whose clock has reset to an old date can make a valid site
look untrusted.

**Certificate not yet valid**, shown with **Make sure date/time in XMB
Settings is correct**, means the certificate's start date is later than the
date Tilefinch is using. The usual cause is an old or incorrect PSP clock,
not a Wi-Fi password problem. Exit to the PSP's XMB and open **Settings →
Date & Time Settings**. Check the **year**, month, day, time, and time zone
against the current date and local time, then reopen Tilefinch and retry. A
clock that is ahead can instead cause a certificate-expired error.

**PSP clock unavailable** means the clock could not be read or converted to a
supported date; check it in the XMB too.

Tilefinch never bypasses certificate checks and never sets the clock from an
unauthenticated network source. If the clock is right and the error persists,
open **Menu → Help & diagnostics → Diagnostic QR** and share every QR page;
the report includes the exact clock value and the original certificate error.
A site's certificate can also genuinely be dated in the future; if your
clock is correct, do not keep changing it just to make the page load.

## A page won't finish loading

The PSP has 64 MB of memory, and Tilefinch gives every page a fixed share of
it. A page that outgrows its share degrades instead of crashing: its scripts
may stop ("JavaScript stopped at its memory limit") while the page stays
readable and scrollable, or the navigation fails and you keep the page you
were on. Very heavy pages, such as endless feeds or huge articles with
hundreds of images, are the usual cause. Reader-friendly and mobile pages
work best. [Heavy pages](docs/USER_GUIDE.md#heavy-pages) and
[When a page will not load](docs/USER_GUIDE.md#when-a-page-will-not-load)
in the user guide explain what Tilefinch offers in each case.

## YouTube stopped working

YouTube changes its side regularly, which eventually breaks the built-in
provider. Check **Menu → Settings → Updates → Version and update**: provider
fixes ship as signed updates. If no update is available yet, one is probably
on its way.

## A video won't play

Video is decoded by the PSP's Media Engine with the firmware's own decoder.
YouTube plays at 360p (the default, scaled to the screen) or 240p, chosen
under **Menu → Settings → Video → YouTube**. A video the PSP cannot play is
refused before it starts, with the reason shown on the player. Not every
stream format is supported, so a video can still fail because of its codec or
audio track.

The player names the reason a video could not play and what to try. Where
there is one, a short code in the panel's bottom-right corner (such as
`login-required` or `AV WP 800200D2`) identifies the exact failure for a bug
report. For YouTube videos:

- `THIS VIDEO NEEDS SIGN-IN`: YouTube plays it only to a signed-in account,
  or after an age check. Sign in from the YouTube homepage, then press Cross
  to retry.
- `THIS VIDEO ISN'T AVAILABLE`: it is private or removed, blocked in your
  region, a paid title, or YouTube refused it to this player. The second line
  says which. Paid titles (rentals and purchases) never play here.
- `THIS VIDEO HASN'T STARTED YET`: a premiere or live stream that has not
  begun. Try again once it starts.
- `THIS VIDEO IS COPY-PROTECTED`: YouTube offers it only with DRM, as it
  does for its free-with-ads movies and shows. The PSP has no DRM
  decryption, so these never play. Full-length films that channels upload
  as ordinary videos are not protected and play normally.
- `NETWORK PROBLEM`: the request to YouTube failed or timed out. Check the
  Wi-Fi connection, then press Cross to retry.
- `NOT ENOUGH MEMORY FOR VIDEO`: the PSP could not find memory for the
  player. Close other tabs, then retry.

When a page offers several versions of a video, the player tries each one
and then names the reason the last one could not play:

- `OPTIONAL VIDEO DECODER NEEDED`: the video would play at low resolution
  through the optional software decoder, which is not installed. See
  [Optional H.264 High decoder](README.md#optional-h264-high-decoder).
- `VIDEO DECODER COULDN'T START`: the optional decoder is installed but
  could not start. The second line says why: not enough memory, missing
  files, a rebuild needed, or a firmware code. The PSP's own video modules
  failing to start show the same headline with **Retry, or restart
  Tilefinch**.
- `PSP CAN'T PLAY THIS VIDEO FORMAT`: neither decoder can play this video
  and the page offered no version that fits. The second line names the
  cause, such as a B-frame pyramid, more than 3 reference frames, a
  High-profile picture larger than 432x240, a streamed video whose playlist
  is too long, or a live stream format the player does not support.
- `VIDEO SOURCE COULD NOT OPEN` (`AUDIO SOURCE COULD NOT OPEN` for audio):
  the server refused the video's address, or redirected it somewhere the
  player cannot follow. The second line gives the server's status, for
  example `HTTP 302`.

- `STREAM OFFLINE OR NOT AVAILABLE`: a live channel is not streaming right
  now, or the stream's address no longer exists or has ended. Try again when
  the channel is live.

The failure panel also offers Triangle for audio only and Square for 240p
on YouTube videos where those can help. A video that opens slowly says
**Still loading** after about ten seconds, and Circle cancels it.

If the decoder has to be shut down during playback, the player says
`VIDEO DECODER NEEDS APP RESTART` and stops offering Retry: only relaunching
Tilefinch brings the decoder back, so Retry would just fail again.

`PSP aligned codec allocation failed` means the PSP could not set aside the
decoder's working memory before playback began, not that the video format
was rejected. The player first frees what it can from the page and tries
again; if the failure remains, restart Tilefinch and play the video with one
tab open. In a bug report include the exact PSP model, Tilefinch version,
complete firmware version, launch method, and whether the firmware's
extra-memory option is disabled. A free-memory figure alone cannot explain
this failure, because the decoder needs its memory in particular shapes.

For allocation details enable **Menu → Settings → Device & storage → Save
error reports**, reproduce the failure, then export **Help & diagnostics →
Diagnostic QR**. You can also share `data/tilefinch-last-error.txt` from the
Tilefinch installation. Its numeric decoder section is described in
[Diagnostic QR reports](docs/DIAGNOSTIC_QR.md#decoder-allocation-report).
General reports may include the page URL and error text; review them before
posting and never include saved-login or cookie files. Turn report saving
off afterward if you do not want later failures written to the Memory Stick.

## Sending a diagnostic report without removing the Memory Stick

After an error, open **Menu → Help & diagnostics → Diagnostic QR** and press
Cross. Tilefinch compresses the diagnostic log it has already written and
shows it as one or more QR pages.

- Take a clear, straight-on photo of every page, with the page count and
  report ID visible, and share the photos with your report.
- Use the D-pad Left/Right or L/R to change pages, and Up/Down to change
  report parts when there is more than one; Circle goes back.

Building the report changes no log files and writes no QR file to the Memory
Stick. If there is no diagnostic log yet, the screen says so.
[Diagnostic QR reports](docs/DIAGNOSTIC_QR.md) documents the format and an
optional tool for extracting reports on a computer.

## A site looks broken, or images and media are missing

Tilefinch loads pages over HTTPS first and never silently falls back to HTTP.
On an HTTPS page, insecure (HTTP) scripts and frames are always blocked, and
insecure images and media are tried once over HTTPS and blocked if that
fails. Old sites that still depend on plain-HTTP resources can look broken
as a result.

The fixes are per site, under **Menu → Page tools → Site information →
Permissions & controls**:

- **Mixed HTTP (session)** allows HTTP resources on the current site. It lasts
  only until you exit Tilefinch, so a workaround for one old site does not
  quietly weaken HTTPS for good. A site that needs it on every visit needs
  one press each time.
- **Third-party cookies** allows the legacy unpartitioned cookies some sites
  need. This choice is saved, for up to 16 sites.

A page from the internet also cannot reach devices on your home
network (your router's admin page, a NAS, a printer). Typing a local address
into the address bar yourself still works.

## A site misbehaves because of its scripts

If one site's JavaScript makes it slow or broken, you don't have to turn
scripts off everywhere. **Menu → Page tools → Site information →
Permissions & controls → JavaScript** turns scripts off (or back on) for just
that site, while **Menu → Settings → Browsing & input → JavaScript** remains
the global switch.

If a large site stays empty with a script error, check the `file_kb=` line
of your `boot.cfg` (or `data/boot-overrides.cfg`). It is the largest single
script Tilefinch accepts, in KiB, and the default is 4096; a smaller value
refuses the app scripts of many sites. At startup Tilefinch raises a
`file_kb=512` line to the default once and adds a
`#file_kb-migrated-from=512` line to record it. Any other value you set, and
512 set after that line, is left alone.

## A site misbehaves after it updates

With **Keep compiled scripts** on, Tilefinch reuses scripts it compiled on an
earlier visit, but only for exactly the same script text, so an updated site
normally just compiles its new scripts. If a site still misbehaves after an
update (or after a Tilefinch update), clear the compiled-script cache: **Menu
→ Settings → Device & storage → Site data & storage → Clear compiled
scripts**, or turn **Keep compiled scripts** off, which removes its files.
**Clear data for this site** on the site's **Site information** removes only
that site's. Deleting the `data/script-cache/` folder over USB does the same.

## YouTube sign-in does nothing

If Google shows **Couldn't sign you in — This browser or app may not be
secure** and Tilefinch says **Google refused sign-in from this browser**,
Google has declined to sign this browser in. That is Google's decision about
the browser, not a fault in your account or password, and trying again gives
the same answer. Tilefinch does not retry or present itself as another
browser. Searching and watching work without signing in.

If signing in ends on a Google page instead of returning to YouTube, choose
**Menu → Page tools → Continue to YouTube**. Tilefinch counts you as signed
in only once YouTube itself confirms the login; until then it does not offer
to save it, and it never sends your password again by itself.

If sign-in still appears to do nothing, turn on **Menu → Settings → Device &
storage → YouTube sign-in diagnostics**, then try signing in again. Open
**Menu → Help & diagnostics → Diagnostic QR** to share the report. While the
option is on, that QR contains only the sign-in report, not your browsing,
Wi-Fi or error logs.

The option is off each time Tilefinch starts. Its report holds only counts
and numeric status codes, stays in RAM, and is cleared when you turn the
option off. It never includes usernames, passwords, cookies, tokens,
addresses, page content, or error text.

## YouTube doesn't list my other channels

With experimental channel switching enabled, choose **Account → Switch
account → Try again** to refresh the channel list. This does not change
your active channel. **Switch account (Google)** is for a different login.

If it still fails, report the short code, not your account details:
**C1** request setup, **C2** connection, **C3** unreadable or unexpected
response, **C4** sign-in not confirmed, **C5** no usable list or no single
active channel, **C6** couldn't keep the list in memory.

## A site forgets your settings, saved games, or logins

Tilefinch keeps what sites store (`localStorage`, `sessionStorage`, and site
files) in RAM, and by default writes none of it to the Memory Stick. Unless
you choose otherwise, a site starts fresh each time you start Tilefinch.
Cookies are kept in RAM, so logins end at exit. The one exception is a
YouTube login you choose to save under **Menu → Settings → Video → Save
YouTube login**. To keep a site's data:

- **Memory Stick for that site.** Open the site, then **Menu → Page tools →
  Site information → Permissions & controls → Site storage → Memory Stick**.
  Its data is then kept across restarts, up to 4 MB. You can do the same
  without visiting it from **Menu → Settings → Device & storage → Site data &
  storage**, if the site is listed there.
- **When Tilefinch asks.** A site that runs out of room in RAM brings up an
  offer: Triangle keeps its data on the Memory Stick for good, Cross only
  for this session. If you said no, the offer returns the next time you start
  Tilefinch. **Offer Memory Stick** in Site data & storage must be **Ask**.
- **Every site's RAM storage at exit.** **Menu → Settings → Device & storage →
  Site data & storage → Save RAM storage at exit** writes all sites'
  `localStorage` to `data/local-storage.bin` when you exit normally (not after
  a crash or a power cut), up to 5 MB. It is off by default.

If a site still loses data, check that **Menu → Settings → Privacy & security
→ Cookies & storage** is **Allow**: with it on Block, sites cannot store
anything.

## Voice search doesn't work well

That's expected: it is experimental, slow, and often inaccurate. It is off by
default under **Menu → Settings → Advanced & experimental → Experimental**.
Once it is on, press Square on a focused text field to speak, Cross to stop,
and Circle to cancel. Recognition runs entirely on the PSP, and nothing you
say leaves it. Password and payment fields never accept voice input.

## The browser won't start after an update

It should recover by itself. A new version that fails its first start is
rolled back automatically, and the launcher's **Tilefinch Safe Start** screen
offers to try the update again, discard it, or start the current version.
The screen asks once: if you start the current version, or let its ten
seconds run out, later starts are ordinary, and **Menu → Settings → Updates
→ Version and update** says **UPDATE DID NOT FINISH STARTING** with X
**TRY AGAIN** and Square **Discard**. The downloaded update stays on the
Memory Stick until you choose.

You can also start the previous version yourself: **hold L as you launch
Tilefinch from the XMB**. This works once an update has finished its first
start; a fresh install has no previous version yet. While a downloaded
update has not finished its first start, L starts the version you were
running.

## Where your data lives

Everything you own is in `PSP/GAME/TILEFINCH/data/`:

| File | Contents |
|---|---|
| `profile.cfg` | All settings, bookmarks, history, and YouTube resume points |
| `boot-overrides.cfg` | Your boot settings (`url`, `network_profile`, ...) |
| `recovery.cfg` | The last page and scroll position |
| `tabs-session.bin` | Your open tabs, with **Restore page** on |
| `tab-hibernation.bin` | A hibernated tab, with **Hibernate tab** on |
| `youtube-login.bin` | A YouTube login you chose to save |
| `tls-sessions.bin` | Short-lived TLS tickets for faster reconnection (**TLS ticket saving**) |
| `http-cache.bin` | Optional disk cache (off by default) |
| `local-storage.bin` | Optional snapshot of in-memory local storage (off by default) |
| `site-storage/` | Storage for sites you allowed on the Memory Stick |
| `script-cache/` | Compiled scripts, with **Keep compiled scripts** on (off by default; at most 8 MB) |
| `update-state.0` / `.1` | The update journal; leave these alone |
| `update/` | Staged update downloads |
| `offline/` | Saved articles, offline apps, and downloaded files and videos |
| `screenshots/` | PNG captures; delete them over USB when space runs low |

Other cookies are kept in RAM only and are gone when the PSP powers off. The
`slot-a/` and `slot-b/` directories are the program itself.
[Privacy](docs/PRIVACY.md) explains what each kind of data is for and which
settings keep it off the Memory Stick.
[docs/STORAGE.md](docs/STORAGE.md) is the full engineering map: every file,
its size limit, and how much free space each feature needs.

## Resetting to defaults

Delete `data/profile.cfg` to reset every setting, bookmark, and history
entry. For a completely fresh start, also delete `recovery.cfg`,
`tabs-session.bin`, `tab-hibernation.bin`, `http-cache.bin`,
`local-storage.bin`, `youtube-login.bin`, `tls-sessions.bin`, the
`site-storage/` and `script-cache/` folders, and `boot-overrides.cfg`. All of
them are recreated with defaults. Some of these files keep one previous
generation beside them as a crash-safety copy (`profile.cfg.bak`,
`tabs-session.bin.bak`, `http-cache.bin.bak`, `local-storage.bin.bak`,
`tls-sessions.bin.bak`, `boot-overrides.cfg.bak`); delete the `.bak` file
too, or the browser restores from it.

Two things **not** to delete:

- `data/update-state.0` and `update-state.1`: deleting them can silently
  revert you to an older installed version and destroy the rollback copy.
- Anything under `slot-a/` or `slot-b/`: that is the browser and its trust
  data, and deleting `roots.pem` breaks all HTTPS.

Site data can also be cleared inside the browser, under **Menu → Settings →
Device & storage → Site data & storage**: one site at a time from its list, or
cache, cookies, and storage for every site at once.
