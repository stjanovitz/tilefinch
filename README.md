# Tilefinch

*A web browser for the Sony PSP. Web pages, JavaScript and video run on
the handheld itself, without a proxy.*

**[Download for PSP](https://github.com/stjanovitz/tilefinch/releases/latest)**
· [Install](#install) · [Controls](#controls) · [User guide](docs/USER_GUIDE.md)
· [What's new](CHANGELOG.md) · [For developers: libtilefinch](#libtilefinch)

| Wikipedia | 360p video playback |
|---|---|
| ![The Wikipedia PlayStation Portable article reflowed in Tilefinch Reader mode](docs/wikipedia-reader-mode.png) | ![Host-rendered preview of Tilefinch's native player overlay over Sprite Fright, with chapter markers and playback controls](docs/sprite-fright-player.png) |

| YouTube support | ChatGPT |
|---|---|
| ![Sprite Fright on Tilefinch's YouTube details page, with the channel under the title and signed-in actions below the thumbnail](docs/youtube-details.png) | ![An anonymous ChatGPT conversation rendered in Tilefinch, replying to hi](docs/chatgpt-reply.png) |

| WebGL games | Danzeff text entry |
|---|---|
| [![Treadline Arena on the PSP: the jade player tank in a close fight with blue, yellow, orange and purple bots, with the score, armor and loadout HUD drawn in the canvas](docs/treadline-on-psp.png)](examples/treadline-arena/README.md) | ![Tilefinch's Danzeff radial keyboard with bookmark and history suggestions](docs/danzeff-text-entry.png) |

## Why

I picked up my PSP for the first time in about a decade and wanted an excuse
to find out three things: how far the machine could be pushed, how much of
the modern web could run in a setting this constrained, and what today's
coding agents are capable of. A web browser tests all three.

## What it does

- **Browse the web.** Open HTTPS sites with JavaScript, WebAssembly and
  WebSockets. Adjust zoom, text size, website fonts and dark mode. Ad and
  cookie-banner blocking are on by default and can be changed per site.
- **Read on a small screen.** Try [Reader mode or Basic view](docs/USER_GUIDE.md#reader-mode-vs-basic-view),
  browse [RSS and Atom headlines](docs/USER_GUIDE.md#rss--atom), or save
  articles for offline reading.
- **Keep your place.** Use up to five tabs, organize bookmarks into groups,
  pin favorites to Home and optionally resume reading where you left off.
- **Watch and listen.** Browse YouTube in a lightweight native interface.
  Play compatible web videos at 240p or 360p, choose audio and subtitle
  tracks, or listen to MP3, AAC and internet radio.
  [Which videos play?](docs/USER_GUIDE.md#which-videos-play)
- **Play games.** Canvas 2D, a subset of WebGL 1, sound and gamepad input
  support small web games such as [Treadline Arena](examples/treadline-arena/).

Tilefinch is experimental. Some pages are too heavy for the PSP, and some
web APIs are missing. Read the [known limits](#known-limits) before using it.

## What you need

- A PSP that runs homebrew (custom firmware) and has the 64 MB memory mode:
  - **PSP-3000**: the model used for hardware testing.
  - **PSP-2000**: reported working by users, but not independently tested here.
  - **PSP Go**: expected to work, not yet tested here.
  - **PSP-1000**: not supported. It has 32 MB of RAM, and most sites need
    more.
  - **PSP-E1000 (Street)**: no Wi-Fi, but works with
    [USBNet](https://github.com/chriopter/pspkit-usbnet) over a USB cable.
- About 20 MB free on the Memory Stick for everyday browsing and updates.
  - Optional glyph packs take up to about 1 MB each; the color-emoji pack
    takes about 5 MB. Besides the selected language pack, Tilefinch can attach
    up to two other installed packs when a page uses their scripts. A page
    that needs a pack you have not installed offers it in a notice you can
    ignore; installing from that notice first shows the signed download
    size and asks again.
  - Installing the optional voice model needs about 19 MB more while the
    verified download and the new copy coexist. Allow 40 MB free if you want
    voice recognition.
- An internet connection for online browsing. Use a Wi-Fi network the PSP
  can join, or connect over USB with USBNet and a computer running its
  gateway. For Wi-Fi, the latest ARK-4 custom firmware supports WPA2;
  otherwise the PSP joins only WPA (TKIP) or open networks.

## Install

1. Download the PSP install `.zip` from the
   [latest Tilefinch release](https://github.com/stjanovitz/tilefinch/releases/latest).
2. Extract it and copy the whole `TILEFINCH` folder to `PSP/GAME/` on the
   Memory Stick. The launcher should end up at
   `PSP/GAME/TILEFINCH/EBOOT.PBP`, with `slot-a`, `slot-b`, `data`, and
   `NOTICES` beside it.
3. Safely disconnect the PSP, then start **Tilefinch** from
   **Game → Memory Stick**.
4. For Wi-Fi, save a connection in the PSP's Network Settings. For USB,
   follow the [USBNet setup instructions](https://github.com/chriopter/pspkit-usbnet).
   Tilefinch uses connection profile 1 unless you choose another in
   **Menu → Settings → Device & storage**.

The `.tfum` and `.tfup` files on the release page are for Tilefinch's signed
in-app updater, not for manual installation. Optional language, emoji, and
voice components are installed from their Settings screens.

Optional: [Launch from the XMB browser icon](#optional-ark-4-xmb-redirect)
or [build the H.264 High decoder](#optional-h264-high-decoder). Neither is
required to start browsing.

## Controls

![Front view of a PSP-3000 with labelled controls: L pages up and R pages down; the D-pad moves focus between links and controls; the analog stick moves the cursor and scrolls when held at the top or bottom; Triangle shows or hides the browser chrome; Circle goes back or cancels a load; press Cross to activate or click, or hold it for the context menu; Square reloads; Select opens the menu; Start opens the address and search bar](docs/psp-controls.svg)

| Button | Action |
|---|---|
| D-pad | Move focus between links and controls (hold to repeat); enable **Arrow keys** in Browsing & input for keyboard-driven pages |
| Analog stick | Move the page cursor; hold it against the top or bottom edge to scroll (Settings can switch to direct scrolling) |
| Cross | Press to activate the focused item or click under the cursor. Hold on a link or image to open its context menu. |
| Circle | Back, or cancel the current load |
| Square | Reload (starts voice input on a text field when Experimental Voice is on) |
| Triangle | Show or hide the browser chrome |
| Up + Triangle | [Read in portrait](docs/USER_GUIDE.md#portrait-reading) with the D-pad at the bottom; tap Triangle to return |
| Start | Address and search bar |
| Select | Menu: Home, Tabs, Page tools, Library, Settings, Help & diagnostics, Exit to XMB |
| Start + Select (hold together) | Give the controls to the page's JavaScript; hold again to take them back |
| L / R | Page up / page down; on Home or in the main Menu, [quick search](docs/USER_GUIDE.md#search-shortcuts-and-home) |
| L held at boot | Safe start: boot the previous version (once an update has finished its first start) |

Type a URL in the address bar to go there, or anything else to search.

## Using Tilefinch

See the [user guide](docs/USER_GUIDE.md) for everyday browsing, shortcuts,
downloads, video playback and settings.

## Language support

- **Browser menus** can be shown in Spanish, French, German, Japanese,
  Russian, Ukrainian, Simplified Chinese, Korean, Hindi, Arabic, Portuguese,
  Bengali, Assamese or Hebrew as well as English. Translations download on request
  from **Menu → Settings → Appearance → Language & emoji → Interface
  language**. They change Tilefinch's menus, not the text of websites, games
  or subtitles.
- **Page text** in Latin script works out of the box, with compact
  fallbacks for some Chinese, Japanese, Korean and emoji characters. Signed
  glyph packs add Japanese, Simplified Chinese, Traditional Chinese, Korean,
  Cyrillic, Extended Latin, Arabic, Hebrew, Devanagari (Hindi) and
  Bengali–Assamese text, plus color emoji. Arabic and Hebrew get
  right-to-left layout. A page that needs a missing pack offers to install
  it while you browse.

## Updating

Check for updates in **Menu → Settings → Updates**. Tilefinch never
downloads or installs an update unless you ask. See the
[update guide](docs/SECURE_UPDATES.md) for channels, automatic checks
and restoring a previous version.

## Privacy

Tilefinch has no telemetry and requires no Tilefinch account. Websites and
search engines still receive the requests you send them. URL history is off
by default. See [Privacy](docs/PRIVACY.md) for cookies, saved logins,
update checks and how to clear your data.

## Security

[The security model](docs/SECURITY_MODEL.md) documents Tilefinch's security
defaults, compatibility controls, threat model, and known isolation limits.

## Known limits

- Many sites render imperfectly and some heavy sites do not load at all;
  Tilefinch does not yet implement every web standard or API. A page that
  exceeds the memory budget may lose features or stop loading. Try Basic
  view if you only need the text and links.
- Heavy JavaScript applications are slow on a 333 MHz CPU. A large chat
  application can take most of a minute before you can type, and a reply
  takes a similar time to arrive.
- YouTube support depends on YouTube not changing; it breaks occasionally
  and updates fix it. Tilefinch does not generate YouTube Proof-of-Origin
  (PO) tokens, so videos that require one may stay unavailable even when
  browsing and search work.
- Voice search is experimental: slow, often wrong, and English only.
- Tabs remember each page's history, address, focus, and scroll position
  rather than keeping five complete pages in memory, so switching tabs
  reloads the page (from the cache where possible). Optional **Hibernate
  tab**, off by default, moves one inactive tab's record to the Memory Stick
  and marks it `[Z]`.
- Sites behind Cloudflare managed challenges do not work.
- WebGL covers conventional vertex-color and textured shaders on the PSP's
  graphics chip, not a complete programmable GPU. Complex shaders,
  transparent drawing buffers, offscreen framebuffers, and large scenes fail
  softly instead of exhausting memory or frame time.
- There is no desktop-grade process sandbox and no complete CSP. Tilefinch
  enforces a subset of response-header CSP, resource, and framing policy,
  Subresource Integrity for scripts and stylesheets, and restrictive iframe
  sandbox and origin boundaries (see
  [the security model](docs/SECURITY_MODEL.md)), but it does not isolate
  origins in separate processes. Do not use it for sensitive accounts or
  transactions.

### Reporting problems

If something misbehaves, start with [TROUBLESHOOTING.md](TROUBLESHOOTING.md).
A useful bug report includes:

- the PSP model and custom firmware (for example "PSP-3000, ARK-4");
- the Tilefinch version from **Menu → Help & diagnostics → Version & system**;
- the site or URL, and what you pressed;
- after a failure, `PSP/GAME/TILEFINCH/data/tilefinch-last-error.txt` from
  the Memory Stick. Tilefinch writes it only when **Menu → Settings → Device &
  storage → Save error reports** is On (it is Off by default), and once after
  a failed start.

Without easy Memory Stick access, **Menu → Help & diagnostics → Diagnostic
QR** shows that error report, and the Wi-Fi report when **Wi-Fi diagnostics**
is on, as QR pages you can photograph. For suspected security problems,
[SECURITY.md](SECURITY.md) explains what the project protects and how to
report.

## Optional PSP components

### Optional ARK-4 XMB redirect

ARK-4 users can make **Network → Internet Browser** open Tilefinch. This is
an optional VSH plugin: it does not modify the PSP firmware or `flash0`, polls
nothing in the background, and writes nothing to the Memory Stick.

1. Install Tilefinch normally at `PSP/GAME/TILEFINCH/`.
2. Copy `TILEFINCH/OPTIONAL/tilefinch_xmb.prx` from the install archive to
   `ms0:/SEPLUGINS/tilefinch_xmb.prx`.
3. In ARK's Custom Launcher or Plugin Manager, install or enable the plugin
   for the **VSH (XMB)** runlevel.
4. Restart VSH or reboot the PSP.

The equivalent manual line in ARK's `PLUGINS.TXT` is:

```text
vsh, ms0:/SEPLUGINS/tilefinch_xmb.prx, on
```

On a PSP Go using internal storage, use `ef0:` in both paths.

- Hold **L** while opening the Internet Browser icon to get Sony's browser.
  Because the redirect uses L for this, Tilefinch's previous-version safe
  start is available only when you launch Tilefinch from
  **Game → Memory Stick**.
- If Tilefinch is missing or the handoff fails, Sony's browser stays open.
- To restore the original behavior, disable the plugin in ARK's Plugin
  Manager and restart VSH.

Tilefinch still runs as an ordinary homebrew application, not as code inside
VSH, so leaving it reloads the XMB and may show the usual Sony or ARK startup
screen. After replacing the plugin file itself, power the PSP off completely
and cold-boot it: Restart VSH can keep the previous `NO_STOP` handler in
memory. The redirect starts Tilefinch's stable root launcher, so signed
updates, trial boots, and automatic rollback work as usual. ARK-4's
[plugin documentation](https://github.com/PSP-Archive/ARK-4/wiki/Plugins)
describes its Plugin Manager and `PLUGINS.TXT` formats.

### Optional H.264 High decoder

Official releases do not redistribute the custom H.264 and AAC decoder.
Compatible Baseline/Main MP4 and HLS, live streams included, keep using the
PSP's firmware. To add the 240p High-profile path, build the add-on from its
pinned upstream source by following
[Optional PSP software decoder](docs/DEVELOPMENT.md#optional-psp-software-decoder),
then copy its three files to `PSP/GAME/TILEFINCH/components/swdec/`. The
official EBOOT loads it as is: when the add-on is installed, the browser keeps
2 MiB more of the PSP's memory free for it at startup. A software-decoded
video needs about 10 MB while it plays; on a page that holds that much, the
page's scripts are stopped to make room, and the page says so when the player
closes.

That directory sits outside both app slots, so signed updates keep the
add-on. Update metadata records the decoder ABI: if a future update changes
it, the update screen says **Decoder rebuild needed**. When a page needs the
add-on and it is missing or incompatible, the player points to these build
instructions rather than reporting a generic video failure.

## libtilefinch

Tilefinch is powered by [libtilefinch](docs/LIBTILEFINCH.md), a custom
browser engine for resource-constrained devices. Follow the
[SDK guide](docs/libtilefinch/GETTING_STARTED.md) to render your first page
in C, or try the [SDL3 frontend](frontends/README.md) on macOS or Linux.

## Building from source

Start with the [development guide](docs/DEVELOPMENT.md#quick-start) for
the host lab and tests, or the [PSP cross-build](docs/DEVELOPMENT.md#psp-cross-build)
for the handheld. The [documentation map](docs/README.md) also covers
[device qualification](docs/engineering/DEVICE_QUALIFICATION.md),
[release checks](docs/RELEASE_PROCESS.md) and [third-party dependencies](THIRD_PARTY_NOTICES.md).

## Contributing

Issues and pull requests are welcome. Tilefinch is a spare-time project, so
responses and reviews may take a while. [CONTRIBUTING.md](CONTRIBUTING.md)
describes the build and test expectations.

## License and independence

Tilefinch is free to use as a browser, including at work. The engine and
libtilefinch are source-available under the [Tilefinch Community License](LICENSE).
The PSP and SDL frontend source and examples remain MIT-licensed. Anyone
may [share unmodified official releases](docs/LICENSING.md#sharing-official-releases)
free of charge.

For commercial use, refer to the [license guide](docs/LICENSING.md).
It also covers third-party notices, screenshot credits and trademarks.
