# Navigation, history and page tools

This page is for developers writing a host for
[libtilefinch](../LIBTILEFINCH.md). It covers loading pages, reload and
retry, history, reading modes, find, outlines, context menus, text
selection and tabs. Loading and history come first; most hosts need little
of the rest.

## Load a page

- `tilefinch_view_navigate` starts HTTP(S) navigation. Network loads are asynchronous:
  keep [stepping](EVENT_LOOP.md#step-the-view) and watch
  `step.navigation`.
- `tilefinch_view_load_html` uses your HTML instead of fetching the main
  document. The URL establishes the document's origin and base for relative
  URLs. External resources and page scripts can still issue requests. See
  [view configuration](EVENT_LOOP.md#create-a-view). The buffer is borrowed
  only for the call. The commit is synchronous unless the host has enabled
  [draft-loss confirmation](HOST_SERVICES.md#native-requests), in which
  case success can mean the view has copied the HTML for a pending decision.
- For trusted local fixtures, `tilefinch_view_load_html_file` and
  `tilefinch_view_history_html_file` read and release the temporary bytes
  within the view's budget. Pass a trusted host file path, never a
  page-supplied path.
- Use `tilefinch_resolve_address` to normalize web input, enabling search
  only where intended. With search, plain text becomes a DuckDuckGo
  search. Without search, a single-label host is treated as an address.
- Read the title or focused link into your own buffer with
  `tilefinch_view_title` and `tilefinch_view_focused_link`.

A second navigation while one is loading is refused. Call
`tilefinch_view_cancel`, then step to settle it.

## Reload and retry

Use `tilefinch_view_reload` for the current network page and
`tilefinch_view_can_retry` before offering `tilefinch_view_retry`.
Retry repeats only an explicit failed address load or reload. Local HTML
must be supplied again by its owner. Automatic refresh offers and stopped
reload loops are notifications, not instructions to navigate automatically.

## Back and Forward

Ordinary Back/Forward (`tilefinch_view_history`) can fetch. To serve a local
Home or fixture consistently, set `config.tab_source` and opt in with
`config.resolve_pages = true`. The same resolver then handles explicit
navigation, ordinary link activation, reload, and cross-document history
(including jumps) as well as tab changes. It runs after any required
departure approval. Local HTML commits synchronously. Return
`TILEFINCH_TAB_REFUSE` for an unavailable local page, not
`TILEFINCH_TAB_NETWORK`. Only map exact trusted URLs; this is not a request
filter for redirects, forms, page scripts or subresources.

Alternatively, peek with `tilefinch_view_history_target` and supply
fresh HTML for the exact peeked history URL with
`tilefinch_view_history_html`. The view does not keep a separate copy of
that HTML. A failed restoration leaves the previous page and history
cursor intact.

## Jump within history

Use `tilefinch_view_history_list` for a tab's resident Back/Forward list
(at least two entries). The total may exceed your supplied row capacity;
`partial` means there are other entries outside the resident window.
Resolve the chosen row with `tilefinch_view_history_destination`, then pass
the same ticket and row to `tilefinch_view_history_go` or supply the checked
URL and local bytes to `tilefinch_view_history_go_html`. Refresh the list
after navigation, opening an outline or a stale selection. Do not loop
through intermediate entries to make a jump.

## Reader and Basic view

`tilefinch_view_set_mode` selects Normal, Basic or Reader. Return to Normal
before changing extraction type; a page has just one extraction slot and
may need reloading to switch. Extraction stops that document's scripts;
leaving restores the normal presentation and zoom, not the script realm.
Unavailable extraction returns false. Query the actual mode after Back.

## Outline, find and images

- `tilefinch_view_outline` copies the requested prefix of at most 128 headings.
  Pass NULL and zero for just the count and current index. Use
  `tilefinch_view_jump` with that snapshot and `tilefinch_view_jump_back`
  before traversing history. Refresh the outline if a jump becomes stale.
- Call `tilefinch_view_find` with a query and direction zero, then NULL and
  +1 or -1 to move between matches. An empty string clears highlights.
- Use `tilefinch_view_images_deferred` to offer `tilefinch_view_load_images`
  without changing the image policy for subsequent pages.

## Reading positions

Reading positions are opt-in host data. Save only a nonzero key and an
interior position (0 < y < maximum); a provisional layout may have no
maximum yet. Resume checks the URL and reading mode and scales to the
new layout. Use `tilefinch_view_jump_back` to undo the jump.

## Context menus

Use `tilefinch_view_inspect` at a content pixel, at keyboard focus, or on
the page. Build your menu from the action bits. Resolve its ticket again
when the reader chooses an item; never act on a stale menu. Edit and
selection helpers check the target before changing focus. Menus, the
clipboard and long-press timing belong to the frontend.

## Selecting page text

For article text, begin selection at a content pixel and use selection
moves to position the cursor, set an anchor and extend. Borrow text and
highlight rectangles with `tilefinch_view_selection` or copy them with
`tilefinch_view_selection_preview`. Pass a frame output only to have the
temporary viewport rendered. Present it before the next mutation. End
selection on dismissal or invalidation and step to repaint the actual
viewport. Form selection and clipboard integration remain separate; see
[input](INPUT.md#text-fields).

## Snapshot tabs

An isolated view can hold up to five tabs with just one live document.
After loading the first page, queue a URL or menu target without fetching
it. List tabs into a caller-owned array and switch or close by index.
Step normally: while loading, the previous tab stays marked active and
the destination is pending. A failed switch rolls back; retry by selecting
the tab again. Refresh indices on `TILEFINCH_CHANGE_TABS` and titles on
title changes. Inactive tabs keep bounded history and controls, not a JS
heap. Switching reloads their URLs, so only use this for reloadable pages.
Views configured to share a profile already have dedicated storage scopes;
they cannot also use snapshot tabs.

Use `tilefinch_view_new_tab` to open and select a tab in one operation.
Set `config.tab_source` if your host owns a local Home or fixture. On
creation, switch or close, the resolver can return HTML bytes, a trusted
local file, ordinary network navigation or a refusal. Never turn arbitrary
page addresses into file paths. Keep the returned data valid until the
enclosing view call returns. Refusing a load preserves the current tab.

To save and restore tabs across runs, see
[session files](HOST_SERVICES.md#profile-and-session-files).
