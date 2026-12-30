# Using Tilefinch

This guide is for PSP owners. It covers everyday use beyond the basics in the
[README](../README.md). The button map is in the README's
[Controls](../README.md#controls) table, and [Privacy](PRIVACY.md) covers
what Tilefinch sends and keeps.

Menu paths start from the menu that Select opens: **Menu → Page tools → Find
in page** means press Select, choose **Page tools**, then **Find in page**.

## Contents

- [Getting around](#getting-around): [search shortcuts and Home pins](#search-shortcuts-and-home),
  [tabs, bookmarks and history](#tabs-bookmarks-and-history),
  [viewing pictures](#viewing-pictures), [typing](#typing),
  [finding text](#finding-text), [scrolling](#scrolling), and
  [reading while a page loads](#while-a-page-loads).
- [Reading](#reading): [portrait reading](#portrait-reading),
  [text size and page zoom](#text-size-and-page-zoom),
  [website fonts](#website-fonts), [Reader mode](#reader-mode), and
  [Reader mode vs Basic view](#reader-mode-vs-basic-view), [RSS / Atom](#rss--atom).
- [Saving and downloads](#saving-and-downloads): articles, offline apps,
  files, videos and homebrew.
- [Video, audio and YouTube](#video-audio-and-youtube): the
  [native video player](#native-video-player),
  [which videos play](#which-videos-play),
  [page audio and internet radio](#page-audio-and-internet-radio), and
  [YouTube](#youtube).
- [Other languages and language packs](#other-languages-and-language-packs):
  the interface language, page text, and the missing-pack notice.
- [Games and page controls](#games-and-page-controls): arrow keys, Page
  controls, fullscreen, game audio and multiplayer.
- [Device and settings](#device-and-settings):
  [screen timeout](#psp-screen-timeout), [screenshots](#screenshots),
  [microphone](#microphone), [per-site controls](#per-site-controls), and
  [Keep compiled scripts](#faster-revisits-keep-compiled-scripts).
- [When things go wrong](#when-things-go-wrong):
  [when a page will not load](#when-a-page-will-not-load),
  [heavy pages](#heavy-pages),
  [pages that move on by themselves](#pages-that-move-on-by-themselves), and
  [messages from a page](#messages-from-a-page).

## Getting around

**Hold Cross** on a link to bookmark it, show a QR code or open it in a
background tab. The page loads when you switch to that tab. Hold Cross on
a picture to view it full screen, or on ordinary text to select and copy it.
To share the page you're reading, choose **Menu → Page tools → Share &
links → Page QR** and scan the code with another device.

| [Organize bookmarks](#tabs-bookmarks-and-history) | [View and share pictures](#viewing-pictures) |
|---|---|
| ![Bookmarks in the Library with edit and search shortcuts](bookmarks.png) | ![Image options over a Prism Break 3D screenshot, including Save image and Image QR](image-options.png) |

### Search shortcuts and Home

Press **Start** on Home to enter an address or search the web. Pick your
usual provider under **Menu → Settings → Browsing & input → Search**:
DuckDuckGo Lite, Google or Bing.

To use another engine, select **Search URL → Set** and press **Cross**.
Enter its HTTPS search address, replacing the search terms with `%s`.
For example, if searching for `cats` gives you
`https://search.example/find?q=cats&lang=en`, enter
`https://search.example/find?q=%s&lang=en`. If the terms come last,
you can also stop at `?q=`. Use a public search URL without any personal
tokens. Providers that require a form submission instead of a search URL
aren't supported.

Saving selects **Custom** immediately. Change **Search** to switch back
to a built-in engine without forgetting the URL. Use **Search URL → Edit**
to change it, or clear the field and confirm to forget it and return to the
last built-in engine. Cancelling leaves your settings alone.

On the built-in Home screen or with the main Menu open, press **L** to
search YouTube or **R** to search English Wikipedia. Change **L Search**
and **R Search** just below **Search**. Each can use a specific provider,
follow **Default** when you change your usual web search, or be **Off**.
Shortcuts search even if you enter something that looks like an address.
They don't change your usual provider. On a web page L and R still scroll.

To choose your Home tiles, go to **Menu → Library → Bookmarks**, highlight
a bookmark, press **Square** and choose **Home page**. Pick a number from
1 to 6 to set its order. Choosing an occupied number swaps two pinned
bookmarks or replaces that pin with the new one. No bookmark is deleted.
Choose **Remove** inside the **Home page** list to unpin.

The built-in Home screen shows just your pins, in number order. With no
pins it shows up to six recent bookmarks, or the built-in shortcuts if you
have none. Prefer all your bookmarks? Choose **Settings → Browsing & input
→ Home page → My links**. Your pins appear first there too.

### Tabs, bookmarks and history

- **Tabs.** **Menu → Tabs** lists your open tabs, up to five. Choose
  **+ New tab** to open another, press Cross to switch to the selected tab,
  and Square to close it. Switching tabs reloads that tab's page, from the
  cache where possible. **Menu → Settings → Browsing & input → Restore page**
  reopens your tabs after you exit normally, and **Hibernate tab** moves one
  inactive tab's record to the Memory Stick to free RAM; that tab is marked
  `[Z]`.
- **Open in background.** Hold Cross for about half a second on a focused
  web link or point at it with the stick and hold Cross. Choose **Open in
  background** to keep reading here. The link takes one of the five tab
  slots but loads only when you select that tab. A **New** marker replaces
  the thumbnail until the first successful load in this session.
  **Open link in new tab**
  switches immediately. The same menu lets you bookmark, copy, show a QR
  code or download a supported file. Circle dismisses it. To hide the
  **Hold X for options** reminder without disabling the gesture, switch off
  **Settings → Browsing & input → Link hint**.
- **Bookmarks.** **Menu → Page tools → Add/remove bookmark** bookmarks the
  current page, or removes its bookmark, and the status line confirms it.
  **Menu → Library** lists your bookmarks under **Bookmarks**.
  Press **Cross** to open one or **Square** to rename it, move it to a
  group, browse groups, search or remove it. Choose **New group** when
  moving a bookmark to create a group, or **Ungrouped** to take it out.
  Empty groups disappear. **Right** searches titles, addresses and groups
  directly. **Circle** backs out of a menu or clears a filter and restores
  your previous place. The Library holds 32 bookmarks; if full, remove one
  before saving another. A failed save leaves the edit in memory for retry.
- **Share & links.** Choose **Menu → Page tools → Share & links → Page QR**
  to scan the current address with another device. To work with a link
  without following it, focus it first, then open **Share & links**. You
  can show its QR code, open it in a new tab, bookmark it, or copy it.
  **Paste in address bar** lets you edit the copy before opening it.
  The copy lasts only for this session. Internal pages and addresses too
  long for the chosen action cannot be shared. A QR code includes the
  [whole address](PRIVACY.md#sharing-an-address).
- **Select text.** Point at ordinary page text and hold Cross, or choose
  **Page tools → Share & links → Select text** to highlight a word near
  the pointer. Use Left/Right for words, Up/Down
  for lines, or L/R for individual characters. Press Cross to mark the
  start, move in either direction, then press Cross to copy. Circle cancels.
  Both return you to your original position. Choose **Paste in address bar**
  to edit or search the copy. Only laid-out text is available; if the range
  is too long, shorten it before copying (up to 512 UTF-8 bytes).
- **Search a selection.** Press Square with a word or passage highlighted.
  A one-line preview shows the start of the selection. Search uses the
  whole selection, even if the preview is shortened. Choose your default
  web search, Wikipedia or YouTube. Even an address is
  searched unless you explicitly choose **Open address**. Short selections
  also offer **Find in page**. Circle goes back to the selection.
- **History.** URL history is off by default. Turn it on with **Menu →
  Settings → Browsing & input → URL history**; Tilefinch then keeps your 100
  most recent addresses, lists them under **Menu → Library → History**, and
  offers them as address-bar suggestions.

Tilefinch keeps small edits to recognizable text fields in memory when you
switch tabs or return with Back. These drafts don't survive a restart, and
password and file fields aren't saved. A tab with a draft stays in memory
instead of hibernating. If the edits can't fit and you follow a link, use
Back, or switch tabs, Tilefinch asks first: press **Circle** to stay and keep
typing, or **Cross** to leave without saving the edits that didn't fit.
Submitting the form doesn't need this confirmation.

The Library (its screen is headed **COLLECTIONS**) has five sections:
**Saved**, **Bookmarks**, **History**, **Downloads** and **Shots**
(screenshots). L/R switches between them. In languages whose section names
do not all fit on the row, the row shows the current section with its
neighbours, and an arrow at either end marks more sections that way.

### Viewing pictures

Hold Cross for about half a second over a loaded picture or its focused
link. Choose **View image** to see it full screen. A short press still
activates the link. If a picture is also a link, the first menu acts on the
link; choose **View image** then Triangle for the picture's own actions.
For a picture with a web address, you can also copy
the address, show a QR code, open a new tab or save it through the usual
HTTPS download prompt. The QR code contains the image address, not a copy
of the picture.

- **Cross** switches between fitting the picture and its natural size.
  **Up/Down** zoom, the analog stick pans, and **Square** fits the width
  starting at the top. **Select** rotates clockwise.
- **L/R** step through nearby loaded pictures on the page. The count is for
  this selection (up to 64), skipping small decorations and recognizable logos.
- **Triangle** opens options and image information. **Circle** closes the
  open menu or returns to the same place on the page.

The viewer starts with the displayed image. When the original data is still
available and a sharper copy fits in memory, it improves the picture without
another download. Otherwise zooming enlarges the preview. **Library → Shots**
and supported image files in **Downloads** open in the same viewer. Local
files do not have web sharing actions.

### Typing

Hold Cross on an ordinary editable field to edit it or append the current
clipboard text. Appending does not submit the form. Passwords and other
sensitive fields keep the ordinary keyboard behavior.

Pressing Start or activating a text field opens the selected keyboard. The
PSP system keyboard is the default; **Menu → Settings → Browsing & input →
Keyboard** switches to the faster Danzeff layout. In Danzeff:

- move the analog stick to one of nine character groups, then press
  Triangle, Square, Cross, or Circle for the character in that direction;
- hold R for uppercase and symbols, and press L to switch between letters
  and numbers;
- Start accepts, Select cancels, and the D-pad moves the text cursor or picks
  a matching bookmark or history entry.

On a web page, accepting the text of a form's only text field (a search
box) also sends the form, as Enter does on a computer; the page can still
check or stop it. In a form with more text fields, such as a user name and
a password, accepting only fills in the field: press Start on the focused
field to send the form (in Danzeff, R+Start accepts and sends at once). A
multi-line text box is never sent this way.

### Finding text

**Menu → Page tools → Find in page** takes a search term from the keyboard.
D-pad Up/Down then move between highlighted matches (hold to repeat), L/R
scroll the page, Cross or Start edits the term, and Circle closes Find.
Find highlights at most 256 matches.

### Back / Forward

**Menu → Page tools → Back / Forward** shows this tab’s recent pages,
oldest first. The arrow marks the current page. Press Up/Down to choose,
Left/Right or L/R to skip seven rows, Cross to jump, or Circle to cancel.
Jumping skips the intervening loads and leaves the Forward list intact.
A **+** means the site has more in-page steps outside this list; use
ordinary Back or Forward to reach them. The picker needs at least two
entries and does not require saving URL history.

### Reading progress

The percentage at the top of **Page tools** shows how far you’ve scrolled
through the current layout. It can change while the page grows.

**Settings → Browsing & input → Reading progress** is off by default.
Turn it on to remember up to 16 positions in your Memory Stick profile.
Scroll updates stay in RAM until you leave the document or the profile
is saved (including suspend and normal exit). Tilefinch stores a page
fingerprint and scroll distances, not a list of readable addresses.
This is independent of URL history. Turn the option off to clear the
saved positions from the active profile.

Reopen the same web page in the same view (normal, Basic or Reader)
and choose **Page tools → Resume reading**. The jump uses the saved
percentage, so it’s approximate if the page changed. Back undoes it.
Returning to the top or reaching the bottom by scrolling clears that
position on the next save.

### Page outline

Choose **Menu → Page tools → Page outline** to jump to a heading in the
current view. Basic and Reader show their own sections. Up/Down selects
a heading, Left/Right or L/R skips seven entries, Cross jumps and Circle
returns to Page tools. After jumping on a loaded page, **Back** returns
to your previous position before leaving the page.

The list opens at the current section. A **+** after the count means
the list is partial. While a page is loading, only headings available
in the scrolling preview can appear. Reopen Page outline to see more.
There are at most 128 entries. Pages without usable headings omit the
option. A jump doesn't expand sections collapsed by the site.

### Page images

**Menu → Settings → Browsing & input → Page images** defaults to
**Automatic**. With **On demand**, Tilefinch holds back external page
images. Choose **Menu → Page tools → Load images** to fetch pictures
around your position as you read, without reloading the page or changing
your preference. Already loaded and embedded images can still appear.
This isn't a network blocker: scripts can still request data.

For one site, choose **Menu → Page tools → Site information →
Permissions & controls → Page images**. **Default** follows your global
choice. You can override up to eight sites independently of RSS settings.

### Scrolling

L and R move a page up and down by a screen, less a few lines of overlap
and less any header or footer the page keeps fixed on screen. When the bars
a page keeps fixed at the top and bottom would together cover more than
half the screen, the top ones stay at the top of the page and scroll away
with it instead, and L and R move a full screen less the overlap. A fixed
footer stays on screen unless it alone covers more than half.

Some pages keep their content in a scrolling box under their header instead
of scrolling as a whole. When the page itself cannot move any further, L and
R and the analog stick scroll the box that fills most of the screen. To
scroll a smaller box, point the cursor at it first.

### Menus that open under the pointer

Some pages open a menu when a mouse is over it. Rest the cursor on the menu's
name for a moment to open it, then move to an entry and press X. If the name
is not a link to another page, pressing X on it opens the menu too. A press
elsewhere on the page closes it.

### While a page loads

A page appears while it is still loading, as soon as its first screen has
something to show, and the rest fills in as it arrives. When that first
screen holds only a header whose pictures are still being drawn, with the
first text further down, the bottom of the screen says **PREVIEW READY  R TO
READ**: R pages down to the text while the page keeps loading. The note goes
away once the screen shows text or a picture, when you press R or Circle,
and when the page finishes loading or you go to another page.

## Reading

### Portrait reading

On a loaded page, press **Up + Triangle** together, then turn the PSP so
the **D-pad is at the bottom**. The page reflows to 272 × 480 pixels and
tries to keep the same text in view. This also works in Reader mode and
Basic view. A fixed-width site may still look small.

- **Up/Down** scroll. **L/R** move a page at a time.
- **Left/Right** select the previous or next link or control. **Cross**
  activates it. The analog stick follows the rotated screen.
- Tap **Triangle** to return to landscape. Tap it again to show the bars.

Directions here are as you hold the turned PSP. Menus, keyboards and system
dialogs stay in landscape. The player has its own rotation control. If a
page is still loading or the new layout won't fit in memory, the current
view stays in place.

### Text size and page zoom

Two rows in **Menu → Settings → Appearance** fit more of a page on the
screen. Press Left or Right on a row to change it.

- **Web pages** sets the size of page text: 60%, 70%, 80%, 100% (the
  default), 125% or 150%. Smaller text fits more words on each line. A page
  that sets its text in exact pixel sizes keeps those sizes, and very small
  text stops shrinking at a minimum size. Latin text stays readable at 60%;
  Japanese, Chinese and Korean text and the language-pack scripts are
  clearer at 80% or more.
- **Page zoom** draws the whole page smaller or larger: 50%, 67%, 75%, 80%,
  90%, 100% (the default), 110%, 125% or 150%. At 75% a phone-sized page is
  laid out as if the screen were wider, so more of it fits, with smaller text
  and pictures; above 100% it is drawn larger. A page made for a desktop
  screen is already shrunk to fit, so zooming out leaves it as it is until
  50%, and zooming in keeps it fitting the screen width.

The open page follows a Page zoom change a moment after you stop pressing,
and every page you open afterwards uses it. If there is not enough memory,
the page keeps its zoom and the status line shows **PAGE ZOOM UNAVAILABLE**.
Reader mode and Basic view are not zoomed; there the text-size row, named
**Extracted text**, sizes their text.

### Website fonts

**Menu → Settings → Appearance → Website fonts** has three choices:

- **On:** load fonts used by the page, within the normal download and memory
  limits.
- **Smart** (default): use page fonts while memory allows, then keep using
  built-in fonts for the rest of that page visit if memory gets low.
- **Off:** use built-in fonts without downloading website fonts.

The setting is saved with your other preferences. Changing it affects the
current page without downloading the page again. If memory runs short while
the fonts change, the current page stays readable. Language and emoji packs
are independent.

### Reader mode

**Menu → Page tools → Reader mode** hides an article's surrounding navigation
and sidebars, uses the full screen width, and increases line spacing.
Turning it off restores the original page without fetching it again. Reader
mode stops the page's scripts once the view is shown, so reload to run its
JavaScript again.

- **Menu → Settings → Appearance → Reader font** chooses Sans or Serif, and
  the ordinary page text-size control resizes Reader text.
- **Remember size** keeps that size for up to 16 sites. It is off by default,
  so reading and resizing cause no extra Memory Stick writes.
- **Auto Reader**, also off by default, recognizes articles, media listings,
  and watch pages by the shape of their content, not by site. When a page
  finishes loading and is clearly one of them, it switches to Reader without
  asking and shows a short note: **Menu → Page tools → Reader mode** returns
  to the full page (Circle is still Back). An article qualifies only with a
  page title and mostly prose; front pages full of headline links, product
  and store pages, and articles too long for Reader to show whole stay as
  they are. Auto Reader decides page by page: a link from an article it
  switched opens normally unless that page qualifies too, while Reader you
  turned on yourself stays on as you follow links. Back and Forward check
  the page again.

[The Reader mode reference](READER_MODE.md) describes exactly what Reader mode
does and does not do.

### Reader mode vs Basic view

Both show a simplified copy of the page, without its scripts or site styling.
They solve different problems:

| | Reader mode | Basic view |
|---|---|---|
| Purpose | Nicer reading of a page that works | Rescuing a page that is broken |
| What it keeps | Just the main article, listing or media | Nearly all real content: links, navigation, tables and simple search forms |
| Turns on by itself | Only with **Auto Reader** (off by default), page by page, on clear article, listing or media pages, even when nothing failed; a short note says so | When scripts failed and the page is blank, hidden or unusable, and for a site whose scripts ran out of memory last time, as set by **Basic view fallback** (Automatic, Ask or Off; Automatic by default) |
| Manual toggle | **Menu → Page tools → Reader mode** | **Menu → Page tools → Basic view** |
| Settings | **Menu → Settings → Appearance → Auto Reader**; **Menu → Page tools → Site information → Permissions & controls → Always Reader** for one site | **Menu → Settings → Browsing & input → Basic view fallback** |

Either view stops the page's scripts; reload the page to run them again. A
page has only one simplified view at a time: when a page fails, Basic view is
tried first, and switching to the other view needs a reload.
[Basic view](BASIC_VIEW.md) describes how it works and when it turns on.

### RSS / Atom

On a page that advertises a feed, choose **Menu → Page tools → RSS / Atom**
to read a compact list of headlines and summaries. If the page offers more
than one feed, choose by title. Open a headline to read the article; Back
returns to your place in the list. **Try full page** opens the original
listing. You can also open a feed URL directly.

Set **Menu → Settings → Browsing & input → RSS / Atom**:

- **Show** (default) offers the feed in Page tools and, when available, in
  the heavy-page prompt. It does not download the feed until you choose it.
- **Automatic** prefers a single same-origin feed on a home page or a
  recognized listing. It leaves articles and searches alone. If a feed
  fails, has no usable links, or its newest recognizable date is more than
  30 days old, Tilefinch tries to keep or reopen the original listing.
- **Off** hides the offer and disables automatic switching. A direct feed
  URL still works.

For one site, use **Page tools → Site information → Permissions & controls
→ RSS / Atom**. **Default** follows the global setting. Up to eight site
overrides are saved. Tilefinch remembers the last four feed choices in RAM
so Automatic can skip rediscovery on a repeat visit to the same listing.
There are no subscriptions or background refreshes. The view accepts up to
512 KiB of feed data. When more headlines are available, choose **Load more**
at the bottom to see the next batch (up to 40 entries). Back returns to
the previous batch at the same spot. Paging reuses the downloaded feed;
after leaving the feed to read a story, Back may fetch it again.

## Saving and downloads

Everything you save is listed in the Library, which holds at most 12 saved
articles, apps, videos and files in all.

- **Articles.** **Menu → Page tools → Save article** saves a self-contained
  text copy of the page that opens without a network. **Menu → Library →
  Saved** opens and deletes saved articles.
- **Offline apps.** On a page that is a small installable web app, **Menu →
  Page tools → Install offline app** saves it, with its icon and the files it
  has already loaded, so it opens from **Menu → Library → Saved** without a
  network. After a browser update, an installed app may show **RECOMPILE** in
  **Saved**: Cross offers to recompile it now (Circle stops) or to open it
  anyway, which starts more slowly.
- **Files.** **Menu → Page tools → Download focused link** saves an HTTPS
  file to the Memory Stick after you confirm. Common archive links,
  attachment responses and homebrew binary links offer this directly.
  Downloads never install or run automatically. **Save file?**, Downloads
  and the saved file's page show the file's own name in any language. On the
  Memory Stick the name follows the item's number, and each character other
  than plain English letters, digits and punctuation is spelled as `%` and
  hexadecimal digits (`صورة.jpg` is stored as
  `%D8%B5%D9%88%D8%B1%D8%A9.jpg`). The saved file's page shows that path,
  which is where you find the file over USB.
- **YouTube videos.** **Save video offline** on a video's page downloads it
  at your **Menu → Settings → Video → YouTube** quality.

**Menu → Library → Downloads** manages files and videos. An active download
shows its progress, speed, the remaining Memory Stick space, and a lasting
failure reason; an interrupted download resumes from where it stopped instead
of starting over. Square, then Square again, deletes an item.

A completed homebrew ZIP offers **Details → Install homebrew?**, with a
separate confirmation that shows where it will go. It installs one checked
app folder under `PSP/GAME`, refuses folders that already exist and keeps the
ZIP. A ZIP with the app's files at its top level installs to a folder named
after the download. When that name has letters other than plain English ones,
or is too long, the folder is `APP-` and a number instead; the confirmation
and **Installed homebrew** still show the download's name. Circle cancels
and removes the current attempt's temporary files.
**Downloads → Installed homebrew** removes a Tilefinch-installed app even
after its ZIP is gone, with a separate confirmation warning that saved data
inside the app folder is removed too. Other apps are not touched.

Some earlier Tilefinch versions cannot read a Library that holds a
downloaded file, or a file whose name uses other letters. If you return to
such a version with safe start or the update picker, it does not show your
saved items.

[The offline library reference](OFFLINE_LIBRARY.md) has the formats and
limits.

## Video, audio and YouTube

### Native video player

YouTube results and compatible page videos open in the same native player.
A video card without a picture of its own may show the linked article's
preview image; that does not mean the video can play.

- Cross pauses or resumes. D-pad Left/Right previews a seek 10 seconds back
  or forward, L/R a minute, and the analog stick scrubs; Cross confirms the
  new position. Circle cancels a preview or closes playback. In a YouTube
  playlist, L/R change video instead; see
  [Playlists and the queue](#playlists-and-the-queue).
- Square turns captions on or off while a video with captions plays. It
  brings back the track you last used, or the first available track. On
  YouTube the list follows your preferred subtitle language. Other web
  videos can offer WebVTT captions or subtitles in the same picker. A track
  marked as the default by the page starts automatically. Text uses the
  player's caption style, not the website's fonts or cue positioning.
- Triangle opens the picker, whose categories are **Chapters**, **Audio**,
  **Subtitles**, **Video** and **Queue**; it shows those the video has. Use
  L/R to change category, Up/Down to choose an entry, and Cross to select it;
  Circle dismisses the picker.
- **Video**, for YouTube videos that are not live, chooses **360p**, **240p**
  or **Audio-only** and marks the one in use. The video reopens at the same
  position. The choice lasts for that video; the next one follows
  **Menu → Settings → Video**. **360p** is missing when this PSP cannot play it,
  or once it turns out that the video has only 240p.
- Videos with chapters show chapter ticks on the timeline and the current
  chapter's name above it. Scrubbing previews the chapter name; choosing a
  chapter seeks directly to its start.
- Streamed (HLS) videos that are not live show their length and seek bar and
  seek like any other video. Live streams show **LIVE** instead and cannot be
  seeked.
- A video still opening after about ten seconds says **Still loading**;
  Circle cancels it. If the player falls back to 240p, it says **Retrying at
  240p**. A queue entry, track, rotation or close you choose while a video
  opens waits until it has opened, and the loading panel says so (**Next
  video after this opens**, **Track changes after this opens**). A video
  that cannot play says why and what to try, with a short
  code underneath to quote in a bug report; see
  [A video won't play](../TROUBLESHOOTING.md#a-video-wont-play).

**Select rotates the picture and player controls** for holding the PSP
vertically. For landscape 240p video it cycles through portrait fit, a central
9:16 crop, and landscape. The crop is useful when vertical footage has black
sidebars baked into a horizontal video; it is never applied automatically.
For 360p landscape video, Select toggles directly between that crop and
landscape, and portrait video toggles between portrait fit and landscape.
Captions, track menus, D-pad directions and stick seeking follow the rotated
view, and rotation always uses Smooth scaling.

A Rotate hint appears for portrait video, for vertical footage with black
sides (checked during the first five seconds of playback), and in an already
rotated view. **Menu → Settings → Video → Rotate hint** offers **Auto** (the
default) or **Always** for videos you prefer to rotate yourself. The setting
only shows the hint; it never rotates automatically.

When a page declares a video that its own player cannot play on the PSP,
Tilefinch adds a Play card at the top of the page, and the first D-pad press
goes to it. Cross on the card plays the page's declared video, or opens the
page's player page and plays the stream it requests; Back then returns to
the page. If nothing playable turns up, Tilefinch says so and goes back.

YouTube Shorts links open in the same player when a compatible stream is
available.

### Which videos play

Official builds use the PSP's firmware decoder. It plays 240p and 360p MP4
video in H.264 Baseline or Main profile, and 240p HLS streams with AAC-LC
audio, including YouTube live streams and premieres. The
[optional H.264 High decoder](../README.md#optional-h264-high-decoder), which
you build and install yourself, adds 240p H.264 High, and 240p Baseline or
Main streams that the firmware refuses because they use more than 3
reference frames or B-frame pyramids.

### Page audio and internet radio

Audio a page plays (`<audio>` elements and scripts) opens in the same player:
AAC (M4A) and MP3 files, MP3 internet radio streams, and an MP3 link opened
directly. Audio gets a listening screen instead of an empty picture: the
station or track name across the top (the station's own name when it sends
one, otherwise the audio's or the page's title), whether it is playing,
paused, buffering or reconnecting, the station's genre, and the server the
audio comes from. A file shows its length and seeks if its server allows it; a
radio stream shows **LIVE** with how long you have been listening and plays
until you press Circle or leave the page. Cross pauses and resumes. A station
that drops reconnects on its own and says **Reconnecting...** meanwhile. The
player keeps only a few seconds of a stream in memory and never saves it to
the Memory Stick. AAC radio streams (`audio/aacp`) and Ogg are not supported.

Many radio directories are secure (HTTPS) pages whose stations often stream
only over plain HTTP. When a station has no encrypted stream, the player asks
**PLAY UNENCRYPTED AUDIO?** once for that site. **X Play anyway** plays it and
lets that site's radio streams use plain HTTP until you exit Tilefinch;
nothing else on the page loses its protection. **O Back** declines, and the
site is not asked again until you exit or change it under **Permissions &
controls → Unencrypted audio**. While such a station plays, the listening
screen marks it **Not encrypted** beside the server's name.

### YouTube

YouTube opens in Tilefinch's own lightweight YouTube pages, not the full
YouTube site, including when another service redirects there. Videos play
in the [native video player](#native-video-player).

#### Home, search and sign-in

The YouTube homepage shows its search box first, without waiting for a feed.
Signed out, the homepage is just the header and the search box.
**Menu → Settings → Video → YouTube home topics** (On by default) then loads
up to eight Explore categories from YouTube; turn it Off to skip that
request. If topics fail to load, the search box still works.

**Menu → Settings → Video → Language** controls the language requested
for YouTube results, topics and video details. The default is **Interface
language**. Choose **Follow system** to use the PSP language instead, even
if Tilefinch has no matching interface translation. Reload the page to
apply the change. This does not change the controls, audio or subtitles.
Tilefinch keeps the text YouTube supplies. For raw numbers and dates, it
formats views in the requested language and dates in the PSP's preferred order.

Search results are listed as compact rows by default. **Menu → Settings →
Video → YouTube results** switches between **Compact** and **Detailed**
(larger cards with a description line); the change applies when the page
is reloaded and is kept from then on.

On the results page, select the sliders beside the search box to open
**Filters**. Choose an upload date, duration or sort order, then select
**Apply filters**. The sliders turn blue when a filter is active. Focus
them to see your choices. **Filters: Off** clears them without changing the
search text, and **Load more results** keeps them.

Search results, channel pages and feeds mark a live stream with a red
**LIVE** label in place of its length, with the number watching, and a
scheduled stream or premiere with YouTube's **Upcoming** label and its start
time. Selecting an upcoming stream opens its page rather than playing it.

**Sign in** in the homepage header opens Google's sign-in page, which takes
noticeably longer than other pages to settle. Once signed in,
recommendations replace the generic topics, and **Subscriptions** opens your
subscription feed. A status line shows when suggestions are reloading. If
you have moved down into the page, new results wait behind **Refresh
suggestions** rather than changing beneath your selection; otherwise they
appear automatically. When your most recent YouTube history entry is not
already suggested, a **Recently watched** card shows it, with a resume link
when YouTube supplies the position.

If signing in ends on another Google page instead of returning to YouTube,
choose **Menu → Page tools → Continue to YouTube**. It finishes the sign-in
without sending your password again, and YouTube's homepage then checks the
login. If Google refuses to sign this browser in, or sign-in still seems to
do nothing, see
[YouTube sign-in does nothing](../TROUBLESHOOTING.md#youtube-sign-in-does-nothing).
YouTube keeps working without an account.

In the signed-in header, **Account** opens a small panel for feed navigation,
switching accounts, **Watch Later**, **History**, **Playlists** and **Sign
out**; select **Account** again to close it. History lists recently watched
videos with their resume positions, a page at a time with **Load more**.

By default, **Account → Switch account** opens Google's account chooser.
To test switching channels on the same Google login, turn on **YouTube
channel switching** in **Settings → Advanced & experimental**, then reopen
YouTube. **Account → Switch account** now lists your channels and marks the
active one. **Switch account (Google)** still changes Google logins. Turning
the experiment off clears the channel choice without signing out; reopen
YouTube to see the ordinary account menu again. Channel choices are not
saved across restarts and do not change your YouTube default.

**Sign out** first asks whether to sign out of YouTube and your Google
account on this PSP, with **Cancel** selected; **Cancel** returns to the
YouTube homepage and Circle to the page you came from. Choosing **Sign out**
removes this browser's YouTube cookies and personalized pages, and any saved
YouTube login on the Memory Stick, then returns to the search homepage and
says **SIGNED OUT**. It also ends the Google account sign-in that YouTube's
sign-in left in this browser, so the next **Sign in** asks for the account
again. It does not delete other site data or sign the account out on other
devices.

#### Videos and channels

A video's page plays it from its thumbnail. The channel name appears under
the video title. When a channel link is available, choose **… → View channel**
to visit it, even when signed out. The row below the thumbnail always includes
**Save video offline**. Signed in, it also offers the subscription bell, Like,
Watch Later and **Save to playlist**. The **…** menu also holds **Unsubscribe**,
Unlike and **Remove from Watch Later** when applicable. The header offers
**Sign in** when signed out. The bottom hint bar names the focused icon's action;
when the bars have hidden themselves, moving to another icon brings the hint
bar back until the controls go idle again. The player's buttons are those
of the [native video player](#native-video-player), and its hints list them.

When YouTube declares chapters, a collapsible **Chapters** list starts the
video at the selected timestamp. **Up next** lists up to 12 suggestions,
without ads, Shorts shelves or mixes; a suggested playlist appears as a
playlist card.

A channel page shows the channel's banner, picture, name, subscriber count and
a line of its description. **Menu → Settings → Video → Channel banners**
(**Show** by default) set to **Hide** leaves the banner out: it is not
downloaded, which saves memory and brings the tabs onto the first screen. The
change applies from the next channel page you open. Selecting the description
line opens the full description with the channel's links, view count and join
date; **Back to channel** returns. **Home**, **Videos**, **Shorts** and
**Playlists** tabs sit under the header. Home shows the shelves the channel
arranges, each under its own heading with **See all** where the shelf has one,
named after the shelf; Videos lists the latest uploads, with **More videos**
for the next page.

Signed in, the bell subscribes. On a channel page a
lit bell means you are subscribed, and selecting it unsubscribes; when
YouTube does not say whether you are subscribed, the bell subscribes and
**Unsubscribe** is in the **Account** menu beside it. Signed out, a channel
page has no subscribe control.

Subscribing, Watch Later and playlist edits show success only after YouTube
confirms them; a failed confirmation offers a manual retry. Navigating away
cancels pending edits.

#### Playlists and the queue

Playlist pages load their entries a page at a time with **Load more**;
playlists you can edit also offer **Remove**. Choose **Play all** to start
at the beginning, or select a video to play from that entry, keeping the
playlist order (including repeated videos).

**While a playlist plays, L/R select the previous and next video** instead
of seeking; the stick and Left/Right (10 seconds a press) still seek within
a video, and Circle closes playback. Triangle opens **Queue**, which shows
the playing video and its playlist position above the next five entries,
with the next video selected. Square turns **Automatic next** on or off (it
starts Off). L/R switch to the other player menus, and Circle returns to
playback. When a video ends and **Automatic next** is off, Queue opens by
itself and waits for you to choose. After the final video, it offers
replaying it, returning to the previous video, or going back to the playlist.

**A video you play from its own page has a queue too**: the **Up next**
videos of that page, without its playlists and scheduled broadcasts. Queue
opens when the video ends, and Triangle then L/R reaches it earlier. Nothing
plays until you choose it or turn on **Automatic next**, and L/R keep seeking
a minute. The list is there when the video starts within two minutes of its
page loading; a video played straight from search results has none.

A video that fails offers **Retry**, R to **Skip**, or Circle to **Cancel**
when those actions are available; Tilefinch never skips a failed video by
itself. Circle returns to the playlist page as you left it, with its scroll,
focus and entered text. No queue or playlist position is saved to the Memory
Stick.

#### Saving your login

After a new login is confirmed, a prompt asks whether to save it and whether
to ask next time. **Not now; ask next time** is selected by default.
**Save; ask next time** saves this login only; **Always save; don't ask**
also remembers that preference. **Never save; don't ask** keeps logins in
RAM and removes an existing saved login. Change the choice under **Menu →
Settings → Video → Save YouTube login**. Saving requires **Cookies &
storage** to be enabled.

Anyone holding the Memory Stick may be able to use a saved login, so save
it only on a Memory Stick you trust;
[A saved YouTube login](PRIVACY.md#a-saved-youtube-login) explains why. If
saving fails, the current session keeps working. When YouTube no longer
accepts a saved login, the browser removes it and says **SIGNED OUT BY
YOUTUBE**.

## Other languages and language packs

### Interface language

For the browser interface, open **Menu → Settings → Appearance → Language &
emoji → Interface language**. Choose with Left/Right and press Cross to
install; press Cross again while it installs to cancel. English, Spanish,
French, German, Japanese, Russian, Ukrainian, Simplified Chinese, Korean,
Hindi, Arabic, Portuguese, Bengali, Assamese and Hebrew are available. The
Hebrew translation, and some labels in the other languages, have not yet
been reviewed by native speakers. Languages that need extra glyphs also
download their font pack. Restart to apply. This is separate from page fonts
and preferred audio/subtitle languages; it does not translate websites or
games. Advanced messages not yet translated stay in English. Translations
and signed glyph packs are downloaded from
[tilefinch-models](https://github.com/stjanovitz/tilefinch-models)
and verified before installation.

In Arabic and Hebrew, the menu, tabs, Settings lists and the player's menu
rows are mirrored: each row's name starts at the right, with its setting or
arrow at the left. The bars, HOME and Collections keep their layout, and the
player's tabs keep their order for **L** and **R**. Page titles and file
names, in any interface language, start at the side their own language
starts from, so an Arabic or Hebrew title sits at the right of its row and
`video.mp4` at the left. A file name too long for its row keeps its
extension.

If the selected language's file or font pack is missing or damaged, the menus
fall back to English. Once per start, an English notice names the language
and what it needs; Cross opens Interface language on that language, where one
more Cross downloads it, and Circle dismisses the notice until the next
start.

### Page text and language packs

The built-in fonts cover Latin text, and a small built-in fallback draws
Chinese, Japanese and Korean characters and emoji. Other scripts need an
optional language pack (up to about 1 MB each, on the Memory Stick):
Cyrillic, Extended Latin (for example Vietnamese), Arabic, Hebrew, Devanagari
(Hindi) and Bengali–Assamese, plus nicer Japanese, Simplified Chinese,
Traditional Chinese and Korean glyphs. A color-emoji pack (about 5 MB) is
also available. Without a pack, those words show as blank cells, or as boxes
in bold text. Hindi, Bengali and Assamese use pre-shaped common syllables;
unusual conjuncts outside the pack's inventory may use separate fallback
cells. Arabic and Hebrew pages are laid out right to left. Besides the
selected language, Tilefinch attaches up to two other installed packs when a
page needs them.

### When a page needs a pack

When a page you are reading uses one of these scripts and its pack is not
installed, a notice appears above the bottom bar, for example
**Cyrillic: This page needs this language pack. Install it?** It
does not stop you reading or scrolling, and it disappears after about 12
seconds. While it shows:

- **X Install...** opens a short confirmation. Tilefinch first fetches and
  verifies the pack's signed details (**Checking size...**), then shows the
  pack and its real download size, for example **Cyrillic (1.0 MB)**, and
  asks **Install this font pack?**
  Press Cross again to download, verify and install it exactly as the menu
  does, with progress on the notice line; Circle cancels. One press never
  starts a download. When the install finishes, the page redraws with the
  new letters without reloading. If the PSP is offline or the check fails,
  the confirmation shows the reason; if the Memory Stick lacks space, the
  notice says so and nothing is installed.
- **Triangle Don't ask again** stops offers for that pack. The choice is
  saved with your settings.
- Circle is still Back. It also closes the notice.

The notice appears at most once per site each time Tilefinch runs, only on
pages with a meaningful amount of the script (not a stray word or a list of
language names), and only when the fonts really lack those letters. It also
appears in Reader mode and Basic view, which use the same fonts. A button
pressed in its first half second still goes to the page.

### Managing packs yourself

**Menu → Settings → Appearance → Language & emoji** also manages packs:

- choose the language on **Page glyphs**, then select **Language pack** and
  press Cross (**X Download pack**). The menu downloads at once, without the
  size question. After any install the selected language and color-emoji
  packs are back straight away, with no restart. If a download or install
  fails, a notice names the cause, such as the server's HTTP status
  (`HTTP 404`), **NOT ENOUGH MEMORY FOR FONT PACK** or **FONT PACK FOLDER
  COULD NOT BE CREATED**, and the row offers **Try again**;
- Square removes an installed pack;
- **Offer language packs** turns the notice off (**Off**) or back on
  (**Ask**, the default);
- **Reset declined offers** forgets every **Don't ask again** answer.

## Games and page controls

The D-pad moves focus between a page's links and controls. For games and
pages that expect a keyboard, turn on **Menu → Settings → Browsing & input →
Arrow keys**. The D-pad then sends arrow keys to the page first, and if the
page doesn't handle a key, the browser moves focus as usual. The setting is
off by default, applies to every site, and doesn't change native menus or
video controls. A page cannot turn it on itself.

For a Canvas game, hold **Start + Select** together until **Page controls
on** appears. The D-pad, analog stick, face buttons, shoulder buttons, Start,
and Select then reach the page through the standard browser Gamepad mapping
instead of moving Tilefinch's focus or chrome. Hold the same chord to leave.
The PSP HOME button always remains a way out, and page control ends by itself
when the document navigates, native media opens, or the PSP suspends.
**Menu → Settings → Browsing & input → Game buttons** chooses Cross or Circle
as the primary face button.

- A page can enter fullscreen only after a button press. Triangle or the
  Start + Select chord brings Tilefinch's chrome back.
- Game audio supports WAV sound effects and simple generated tones, with
  volume, stereo panning, looping, and short scheduling: up to eight loaded
  sounds and four playing at a time. It does not decode compressed audio.
- Installed games can use Tilefinch's direct-multiplayer API, shaped like
  `RTCDataChannel`. [Direct multiplayer](MULTIPLAYER.md) covers LAN
  discovery, numeric invites, NAT traversal, page limits, and the networks
  that cannot connect without a relay.

Game authors should start with
[Tilefinch Game Profile v1.2](GAME_PROFILE.md), the complete API,
resource, lifecycle, packaging, and qualification contract, and then read the
[WebGL guide](WEBGL.md) for renderer details.

## Device and settings

### PSP screen timeout

**Menu → Settings → Device & storage → Screen timeout** controls when
Tilefinch keeps the backlight on:

- **Smart** (default): keep it on during video playback. Paused video,
  audio-only playback, and browsing follow the system timer.
- **Follow system:** always use the PSP's normal backlight timeout.
- **Always on:** keep the backlight on while Tilefinch is running.

This does not change the PSP's saved power settings or disable standby.

### Screenshots

**Menu → Page tools → Save screenshot** saves what is on screen as a PNG in
`data/screenshots/`. It is written a little at a time, so saving does not
freeze navigation, and the completion message names the new file. **Menu →
Library → Shots** lists the newest 32 with their sizes. Open a name with
Cross to view it, then press Circle to return. Delete old ones over USB
when space runs low.

### Microphone

A secure (HTTPS) page can ask to use the PSP's microphone (the one built
into a PSP-3000 or PSP Go, or a headset microphone), for example to show
how loud you are or to tune an instrument. Tilefinch asks first, in a box
titled **Use your microphone?** under the address bar, with the site's
address so you can tell which site is asking. Up and Down choose:

- **Allow this time** lets the page listen until you leave it or reload it.
- **Always allow on this site** lets the site listen on later visits
  without asking.
- **Block** refuses, and the site is not asked again.

Cross chooses, and Circle cancels without remembering anything. Cross
allows only once the box has been on screen for half a second, so a button
pressed as it opens cannot allow by accident. A page that is not on screen
never asks, a page whose question you cancelled asks again only after you
click or type on it, and no more than three times per visit. A frame inside
a page may ask only when the page lets it, and the box then names the page's
site, which is the one that gets the answer.

While a page listens, a red microphone shows at the top right of the screen,
over the page, the menus and full screen alike; a page cannot cover or hide
it. **Menu → Page tools → Stop microphone** stops listening (the row appears
only while the microphone is on). Listening also stops when you leave or
reload the page, close it, open the system keyboard or voice typing, open a
video or audio in the player, change the site's answer, or put the PSP to
sleep. [Microphone and voice](PRIVACY.md#microphone-and-voice) says what
happens to what it hears.

A page may also play what the microphone hears, for example as a karaoke or
voice effect. You hear it only through headphones: with the PSP's own
speaker the microphone would hear itself and howl, so Tilefinch keeps it
silent there. Plug headphones in and the page's sound comes back at once;
a level meter or tuner on the page works either way.

**Permissions & controls → Microphone** shows what the site may do:
**Ask**, **Allow** (always allowed) or **Block**. Cross changes it, and
**Ask** forgets the site's answer. **Reset permissions** forgets it too.
Tilefinch remembers the answers of up to 16 sites, and only the site's
address and the answer; when that is full, **Always allow** is greyed out
and **Block** refuses only this time.

### Per-site controls

**Menu → Page tools → Site information** shows the current connection, its
certificate issuer and the site's cookie and storage use. From there you can
open the site's **Site storage**, which shows whether that storage is in RAM
or on the Memory Stick, clear the site's data, or reset all of its
exceptions, and **Permissions & controls** holds the switches below. A switch
that cannot change on the current page says why when you press Cross.

- **JavaScript.** Wikipedia opens with page JavaScript off by default because
  browsing is more responsive that way; search, article links, and scrolling
  work without it. Turning it on under **Permissions & controls →
  JavaScript** applies to Wikipedia's language subdomains too, and **Reset
  permissions** restores the default. Other sites are unaffected.
- **Ad blocking.** Basic blocking and conservative cosmetic hiding are on by
  default. Basic refuses third-party ad hosts and the tag-manager and A/B
  testing scripts that are large and slow pages down while they load.
  **Menu → Settings → Privacy & security → Content blocker** chooses Off,
  Basic, or Custom; **Hide page ads** controls only the cosmetic hiding; and
  **Paywall scripts → Block** makes Basic refuse paywall and subscription
  scripts too (they are allowed by default). **Permissions & controls →
  Content blocking** turns blocking off for the current site, and **Blocked
  here** shows how many requests were blocked while the page loaded. Custom
  reads `data/adblock.txt`, and **Load allowlist** imports extra site
  exceptions from `data/adblock-allow.txt`, up to 32 sites in all.
  [The content-blocking reference](CONTENT_BLOCKING.md) lists the built-in
  hosts and selectors, the accepted custom syntax, and the limits.
- **Cookie notices.** Common consent overlays are hidden by default without
  clicking Accept or writing consent cookies. **Permissions & controls →
  Cookie notices** shows them again for the current site, independently of
  ad blocking.
- **Unencrypted audio.** **Ask** (the default) asks before a radio station
  on this secure site plays over plain HTTP; **Allow** and **Block** answer
  for it. The choice covers only this site's audio and lasts until you exit
  Tilefinch ([Page audio and internet radio](#page-audio-and-internet-radio)).
- **Microphone.** **Ask** (the default), **Allow** or **Block** for the
  site's microphone requests; see [Microphone](#microphone).
- **Custom root CAs.** Tilefinch verifies HTTPS sites against the bundled
  `roots.pem` next to the EBOOT. To trust a private CA, or a root newer
  than your copy of Tilefinch, put a PEM file of CA certificates at
  `data/custom-roots.pem` on the Memory Stick, turn on **Menu → Settings →
  Privacy & security → Custom root CAs**, and restart Tilefinch.

  While the setting is on, that file is the complete list of trusted roots:
  it replaces `roots.pem` rather than adding to it. A file that holds only
  your private CA makes every public HTTPS site fail with a certificate
  error. To keep public sites working, start the file with a copy of the
  contents of `roots.pem` and add your own certificates after it; the
  bundled roots leave room for yours within the limits below.

  The file holds at most 64 KiB and 64 certificates. Each certificate is a
  CA certificate in its own `-----BEGIN CERTIFICATE-----` …
  `-----END CERTIFICATE-----` block; comment lines between blocks are fine.
  Tilefinch checks the file when you turn the setting on and again at every
  start, and refuses one that holds a private key, a certificate that is
  not a CA, or any other `-----BEGIN` block. When the file is missing,
  invalid, or changes after a start checked it, Tilefinch uses the bundled
  roots, shows **CUSTOM ROOTS MISSING OR INVALID**, and the setting reads
  **Error**.

  A change to the setting applies when Tilefinch restarts; until then the
  setting reads **Restart**. While your roots are in use, the address-bar
  lock and **Site information** show a warning color, and Tilefinch does
  not save the disk cache, so pages fetched under your roots are never
  shown from the cache after you return to the bundled roots. Turn the
  setting **Off** and restart to return to the bundled roots.

### Faster revisits: Keep compiled scripts

Most of the time a script-heavy page takes to load on the PSP goes into
compiling its JavaScript. Tilefinch keeps compiled scripts in RAM for the
session, so going back to a page is faster until you exit. **Menu → Settings
→ Device & storage → Site data & storage → Keep compiled scripts** also keeps
them on the Memory Stick, so pages you visited before restarting Tilefinch
start faster too. It is **Off** by default because it uses Memory Stick
space (at most 8 MB, shown on the row while it is on) and writes to the
stick while you read a page. **Clear compiled scripts** below it empties
it, and turning the option off removes its files. **Clear HTTP caches**
empties it too, and **Clear data for this site** removes that site's
compiled scripts. [Memory Stick storage](STORAGE.md#keep-compiled-scripts-persistent-tier-off-by-default)
explains what it keeps, how each entry is checked before use, and why it is
off by default. If a site misbehaves after it updates, clear the compiled
scripts or turn the option off
([Troubleshooting](../TROUBLESHOOTING.md#a-site-misbehaves-after-it-updates)).

## When things go wrong

### When a page will not load

Tilefinch keeps the last usable page on screen and offers the recovery
choices that fit the failure: retry, Basic view, Reader mode, Wi-Fi sign-in,
turning off JavaScript for that site, or lower-bandwidth media settings.
**Show Basic view** appears when the failed page is still loaded;
**Reload in Basic view** appears when the page arrived but could not be built,
and loads it once more without its JavaScript. Neither appears when
**Basic view fallback** is Off. A page whose app is too heavy for the PSP
gets the same sheet titled "Too heavy for the PSP", without Retry (see
[Heavy pages](#heavy-pages)).

### Heavy pages

Some sites are large apps that load megabytes of script before they show
anything, and the PSP takes a long time to start them. Tilefinch weighs each
page's scripts as they arrive. When they would take a long time to start,
what you see depends on what the site sent (laying out and drawing what the
scripts build takes time on top):

- **The page already shows its text**, as news front pages and most
  articles do. Its scripts keep running in the background and you can read
  and scroll at once. A status says how much script the page runs and
  roughly how long it takes; while it shows, Cross stops the page's scripts
  and Circle keeps reading. If the scripts are later refused memory and
  little is left, the status comes back once as **PAGE SCRIPTS ARE RUNNING
  LOW ON MEMORY**. Stopping scripts keeps the page as it is; if that leaves
  it blank or without links, **Basic view fallback** takes over as usual. If
  the scripts run out of memory and wipe the page as they fail, Tilefinch
  puts back the page the site sent, stops its scripts and says **PAGE
  SCRIPTS STOPPED: NOT ENOUGH MEMORY**. If the text and links still work,
  you can keep reading in normal view or choose Basic view yourself.
- **The page is an empty shell for an app**, as some social sites send when
  you are logged out. Basic view cannot help there, so Tilefinch asks first,
  with the script's size and an estimate of how long it takes to start.
  Cross starts it for this session, Triangle always for this site, and
  Circle (or Select) leaves the page as it is without starting it. Only the
  app's big scripts wait while you decide. When a shell's scripts all came
  with the page itself, so there is nothing to hold back, you see the status
  above instead, titled **LARGE APP STARTING**.
- **The app cannot fit, even in the best case.** Tilefinch does not start
  it. On an empty app shell it says how much memory the app would need
  against what is free (or that its script is over the 4 MB limit) and
  offers **Show Basic view** (unless **Basic view fallback** is Off),
  **Try Reader mode**, turning off JavaScript for the site, or going back.
  On a page that already shows its content, a status says a large page
  script was skipped and you keep reading.

An embedded frame, such as a bot check or video player, can pause for a
large script even on a small page. After any prompt about the page itself,
Tilefinch shows the frame's site and the script's size.

- **Cross** lets the frame continue with the large script.
- **Circle** or **Select** skips the large script. The frame can still
  show other content, but a bot check may not work.

Neither choice repeats scripts that already finished in the frame.
Tilefinch asks once at most for all frames on the page. Your answer
doesn't apply to the page's own scripts or change the site's **Heavy pages**
setting.

When a page's scripts stop because they ran out of memory, Tilefinch
remembers the site (only its name, for the last 8 such sites) while **URL
history** is on. What the next page you open on that site does depends on
**Basic view fallback**:

- **Automatic** (the default) opens it in Basic view, loaded without its
  scripts, with the note **BASIC VIEW: SCRIPTS RAN OUT OF MEMORY LAST
  TIME**. Cross (**X Try full page**) loads the full page with its scripts
  this once; Circle keeps Basic view. **Menu → Page tools → Try full page**
  does the same while the page is open, including on the site's later pages
  in the same session, whose note does not take Cross or Circle. Once the
  full page loads, the note is forgotten. A page that Basic view would not
  serve well, such as one with form fields it would leave out, loads in full
  instead and its site gets the question below.
  [Opening in Basic view by default](BASIC_VIEW.md#opening-in-basic-view-by-default)
  has the exact rules.
- **Ask** and **Off** say **THIS PAGE RAN OUT OF SCRIPT MEMORY LAST TIME**
  and ask **Load without scripts?**: Cross turns off JavaScript for the site
  and reloads the page, which then opens as the server sent it, much faster
  and in far less memory; Circle keeps scripts on and forgets the note until
  it happens again. If you let the question pass without answering, it is
  not shown for that site again until you restart Tilefinch.

Neither turns the site's JavaScript setting off by itself. **Menu → Page
tools → Site information → Permissions & controls → JavaScript** turns it
back on after you chose **Load without scripts?**. Turning **URL history**
off, removing a page from history, or **Reset permissions** in **Site
information** forgets the site's note.

**Menu → Settings → Browsing & input → Heavy pages** chooses **Ask** (the
default, as above), **Run** (never ask; scripts still show their status) or
**Basic view** (never start the big scripts of an app shell or of a page that
cannot fit; the page stays as the server sent it). The sites you chose to
always run are remembered on the Memory Stick with your settings; **Reset
permissions** in a site's **Site information** forgets the choice.

A single script may be up to 4 MB. Whether it runs depends on the memory it
needs to start, usually about twice its size and sometimes much more. A
script that needs more than the page has free is refused on its own, and the
rest of the page's scripts keep running. If large sites stay empty with a
script error, see
[A site misbehaves because of its scripts](../TROUBLESHOOTING.md#a-site-misbehaves-because-of-its-scripts).

### Pages that move on by themselves

Some pages forward you elsewhere after a moment, or reload themselves every
few minutes, without needing JavaScript (a link redirector's "Continue" page
is a common one). Tilefinch follows these with JavaScript on or off, and Back
skips the page that forwarded you, as it does for a page whose script
replaced itself with another. Typing into a box on the page, or opening
another page, stops a pending refresh.

A page that only reloads itself does so while you leave it alone. Once you
have pressed any button on it, Tilefinch does not pull the page out from under
you: the status line shows **PAGE WANTS TO RELOAD  SQUARE RELOADS**, and
Square reloads it when you are ready. A page that sends you somewhere else is
still followed.

A page that keeps refreshing while you do nothing is stopped after five
refreshes and stays on screen, and the status line shows
**AUTO-REFRESH STOPPED**; press any button and the next page may refresh
again.

### Messages from a page

A page can stop and ask you something: an alert, an OK/Cancel question, or a
line of text to type. It appears in a plain box under **Page message** with
the site's address, so you can tell it is the page talking and not
Tilefinch. Cross answers OK (for a text question, Cross opens the keyboard
and Start answers OK), Circle cancels, and Triangle leaves the page. From a
page's second message on, Square stops that page showing any more until it
is loaded again. A page that keeps asking without you clicking or typing on
it gets no more than three messages, and none while it is in the background.
