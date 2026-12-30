# Privacy

This page is for PSP owners. It covers what Tilefinch sends over the
network, what it keeps on your PSP, and the settings that control both. Menu
paths start from the menu that Select opens. The rules behind these choices,
for security reviewers, are in the [security model](SECURITY_MODEL.md).

## What Tilefinch sends

Tilefinch has no telemetry, analytics, or accounts. It sends nothing about
you or your browsing anywhere. Besides the pages you open and what they load,
the network sees only these requests:

- **Search.** Text you type in the address bar that is not an address goes
  to the search engine chosen in **Menu → Settings → Browsing & input →
  Search**: DuckDuckGo Lite by default, Google, Bing or your custom provider.
  The L and R shortcuts send the entire query to the selected provider,
  even if it looks like an address. A custom search URL is saved in your
  profile on the Memory Stick until you clear it. Address suggestions
  come from your bookmarks and history on the PSP; nothing you type is
  sent while you type it.
- **YouTube.** Requests to YouTube carry your video language (the PSP's
  language by default, set in **Menu → Settings → Video → Audio &
  subtitles**) so results and audio tracks can be localized. With
  **Menu → Settings → Video → YouTube home topics** On (the default), the
  YouTube homepage also loads its topic list; Off skips that request.
- **The YouTube tile.** On the start page, resting on the built-in YouTube
  tile for about a third of a second opens a connection to YouTube in the
  background, so the site is ready when you press Cross. This happens only
  for that built-in tile, never for a bookmark or an address a page
  supplied. It sends one bodyless request with no cookies, credentials, or
  referrer and fetches no content until you open the site. At most one such
  connection exists, and it closes as soon as you move away or the PSP
  suspends.
- **The update check.** **Menu → Settings → Updates → Update check** (On by
  default) looks for new release information at most once a week, only
  while Wi-Fi is already connected. It fetches the signed release record
  from the project's GitHub releases, compares version numbers, and sends
  nothing identifying beyond an ordinary HTTPS request. Turn it Off to stop
  it. Tilefinch never downloads or installs an update unless you ask. On
  the Developer update channel, which you must select yourself, the check
  goes to the endpoint you configured.
- **The Wi-Fi sign-in check.** **Menu → Help & diagnostics → Check Wi-Fi
  sign-in** makes one cookie-free HTTP request to
  `connectivitycheck.gstatic.com`, only when you ask for it or accept a
  sign-in suggestion. A detected sign-in page opens with temporary cookies
  and storage that are deleted when it closes.
- **Multiplayer in installed games.** Nothing is sent until you start
  multiplayer in a game and allow it in the prompt that follows. The PSP then
  asks a public connection server (`stun.cloudflare.com`) for its Internet
  address, even when you only look for players nearby. That server sees your
  IP address. While your game waits for another player, it announces your
  player name to the local network once a second. An invite code contains your
  IP address, so share it only with someone you want to play with; the other
  player also sees your address and player name. Game traffic goes directly
  between the players and is not encrypted.
- **Downloads you ask for.** Updates, earlier signed versions, language
  packs, interface translations, and the voice model contact their
  published download hosts. The list of earlier versions comes from the
  GitHub releases API.

## Cookies and sign-ins

Cookies live only in memory and are gone at power-off or exit. The one
exception is a YouTube login you choose to save (see below).

- **Menu → Settings → Privacy & security → Cookies & storage** allows or
  blocks cookies and site storage for every site.
- Third-party cookies from embedded content are blocked by default.
  **Permissions & controls → Third-party cookies** allows them for one site
  that needs them.
- The built-in content blocker, on by default, refuses third-party ad hosts
  and tag-manager scripts, and cookie notices are hidden without clicking
  Accept or writing consent cookies. [Per-site
  controls](USER_GUIDE.md#per-site-controls) has the settings.

### A saved YouTube login

After you sign in to YouTube, Tilefinch asks whether to save the login
(**Menu → Settings → Video → Save YouTube login** changes the answer). A
saved login is YouTube's session cookies, not your password. It is stored
unencrypted in `data/youtube-login.bin`, so anyone with the Memory Stick may
be able to use it. Save it only on a Memory Stick you trust. **Sign out** on
the YouTube page removes it, along with this browser's YouTube cookies and
its Google sign-in; [Saving your login](USER_GUIDE.md#saving-your-login)
describes the choices.

## History and other things Tilefinch remembers

- **URL history** is off by default. With **Menu → Settings → Browsing &
  input → URL history** on, Tilefinch keeps your 100 most recent addresses
  and offers them as suggestions. While it is on, Tilefinch also remembers
  the names of up to 8 sites whose scripts ran out of memory
  ([Heavy pages](USER_GUIDE.md#heavy-pages)); turning history off forgets
  them.
- **Bookmarks** and **settings** are kept with your profile on the Memory
  Stick.
- **Video positions** are saved only with **Menu → Settings → Video → Save
  playback position** on (Off by default). **Clear playback positions**
  forgets them, and so does turning saving off.
- **Open tabs** and the last page you viewed are written to the Memory
  Stick only with **Restore page** or **Hibernate tab** on, both in
  **Menu → Settings → Browsing & input**.
- Saved articles, offline apps, downloads, and screenshots stay on the
  Memory Stick until you delete them.

## Site storage

Site storage (`localStorage`, `sessionStorage`, and the origin-private file
system) lives in RAM and is not written to the Memory Stick unless you
choose. When a site outgrows RAM, Tilefinch asks before keeping that site's
data on the Memory Stick, for this session or always, and shows how much it
needs. **Menu → Page tools → Site information → Permissions & controls →
Site storage** sets the choice per site, and **Menu → Settings → Device &
storage → Site data & storage** sets it for any listed site. **Save RAM
storage at exit** on that screen, off by default, writes every site's
`localStorage` to the Memory Stick when you exit.

## Caches and connection tickets

- The memory cache is in RAM. The **Disk cache** in **Site data & storage**
  keeps cached pages on the Memory Stick and is off by default.
- **Keep compiled scripts**, also off by default, keeps compiled page
  scripts on the Memory Stick ([Faster
  revisits](USER_GUIDE.md#faster-revisits-keep-compiled-scripts)).
- To reconnect faster, Tilefinch normally keeps the short-lived TLS
  resumption tickets that servers issue, in `data/tls-sessions.bin`. They act
  as credentials, so they stay on your Memory Stick, are sent only back to
  the site that issued them, and are erased by **Site data & storage → Clear
  HTTP caches**. **Menu → Settings → Privacy & security → TLS ticket saving**
  stops keeping them between starts without disabling connection reuse
  within a session.

## Microphone and voice

- A page can use the microphone only after you allow it
  ([Microphone](USER_GUIDE.md#microphone)); when an embedded frame asks, the
  prompt notes that it came from a frame. What the microphone hears goes
  only to the page that asked. Capture stops automatically if the page is
  hidden or you switch tabs. Tilefinch keeps no more than the last second
  of it in memory while it listens and never saves any of it to the Memory
  Stick.
- Voice search runs entirely on the PSP; audio never leaves it.

## Sharing an address

Tilefinch creates the QR code on the PSP without contacting a sharing
service. Anyone who scans or photographs the code can read the **whole
address**, including search terms, private sharing links and anything after
`#`. Check what you're sharing before showing the screen. **Copy link**
and **Select text** share one clipboard in the browser's memory. It is
not saved to the Memory Stick or exposed to websites. Pasting into the
address bar lets you edit the copy before submitting it. Text appended
directly to a page's field is available to that page immediately. Choosing
a search provider from a selection sends the highlighted text to that
provider. **Find in page** searches locally.

## Error reports and diagnostics

- **Menu → Settings → Device & storage → Save error reports** is Off by
  default. While it is On, a failure writes
  `data/tilefinch-last-error.txt`; a failed start writes it once whatever
  the setting. Recorded URLs automatically strip embedded credentials
  (`user:pass@`), query strings (`?…`), fragments (`#…`), and control
  characters, and Diagnostic QR applies the same URL scrubbing when building
  QR payloads. A report still includes the page origin, path, and error text,
  so read it before you post it.
- **Menu → Help & diagnostics → Diagnostic QR** shows reports on screen as
  QR codes for you to photograph; nothing is sent.
- **Wi-Fi diagnostics** and **YouTube sign-in diagnostics** in **Device &
  storage** keep their details in RAM only.
  [Troubleshooting](../TROUBLESHOOTING.md#youtube-sign-in-does-nothing)
  lists what the sign-in report leaves out.

## Seeing and clearing what is stored

Everything the browser keeps stays on the PSP, in
`PSP/GAME/TILEFINCH/data/`.

- **Menu → Settings → Device & storage → Site data & storage** lists the
  sites holding data and clears one of them, or HTTP caches, cookies, local
  storage, and session storage for every site.
- **Menu → Page tools → Site information** shows the current site's cookie
  and storage use; **Clear data for this site** and **Reset permissions**
  are there too.
- [Where your data lives](../TROUBLESHOOTING.md#where-your-data-lives) lists
  every file, and [Resetting to
  defaults](../TROUBLESHOOTING.md#resetting-to-defaults) says what to delete
  for a fresh start.

Files on the Memory Stick are not encrypted, and the PSP has no protected
storage. Anyone who holds the Memory Stick can read them. When that matters,
keep site data in RAM, turn **TLS ticket saving** off, and do not save a
YouTube login. [Memory Stick site
data](SECURITY_MODEL.md#memory-stick-site-data) in the security model
describes the risk in full.
