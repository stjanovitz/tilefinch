# Page-initiated navigations

This page covers navigation from the frontend, declarative refresh and
history handling for requests from page scripts. The rules are summarized in
[Architecture](../ARCHITECTURE.md#declarative-refresh); this page holds the
mechanism. The request policy every such navigation passes is in the
[security model](../SECURITY_MODEL.md).

## Frontend navigation

The shared [view controller](../../internal/include/tilefinch/browser_turn.h) records the
originating document and request kind on the engine, not in a second browser
session. URL, form and history starts have matching cancellation and terminal
outcomes whether the host runs a whole turn or the PSP runs its phases around
input and presentation. A history menu is a checked snapshot, not instructions
to visit the intervening pages. Determine whether a history step needs a
load from document identity, not URL similarity: a redirect can give two
entries for the same document very different addresses. Reading progress persistence, selection
highlights and clipboard I/O are frontend choices.

Native prompts belong to the initiating document, navigation generation and
turn. Consume a matching request before dispatch; an unanswered prompt does
not follow a new navigation. An accepted player has a different lifetime:
feedback must still refer to its document and node, even when an attempted
navigation failed. UI and actual file and media operations remain with the host.

The PSP app uses [browser services](../../internal/include/tilefinch/browser_services.h)
to change site permissions, manage persistence, and enter or leave the captive
portal. It reads a small policy snapshot for chrome; the more expensive storage
usage query runs only for panels that display it. The app does not keep a
mutable session pointer. The media and offline services borrow the engine's
session internally and must finish their work before engine teardown.

The [omnibox](../../internal/include/tilefinch/omnibox.h) resolves addresses and searches.
The PSP supplies the profile's provider and any explicit quick-search target.
The desktop bar uses the web-only policy; command-line addresses never search.
The embedding API accepts absolute web URLs, not user-entered search text.

Submit URL, action and history jobs through the engine. A pending job keeps
its cursor and outcome. A declined draft prompt is cancellation, not a load
failure. When a GET cannot reserve staging, the loader releases the failed
candidate, drops staged fonts and optional caches, and collects and trims
the incumbent JavaScript heap. If space grew, it tries admission once more
within the same generation. Relayout only reclaims caches. Form submissions,
enqueued requests and provider operations are not replayed. Frontends must not
infer retry policy from display strings.

`browser_turn_supervise` ends a stalled job as a timeout, not a user
cancellation. A timer or cancel arriving after commit cannot undo that
commit. PSP Circle and suspend run the normal completion path, including
restoration of the incumbent Reader and script policy. Suspend may offer
another GET for a plain address or link, never a form, traversal or tab
switch.

### Tab transactions

The [shared tab flow](../../internal/include/tilefinch/browser_tab_flow.h) selects
the target provisionally. Until settlement the document still belongs to
the departing tab. The SDK reports that tab as active, the device keeps
its thumbnail, and neither writes a session checkpoint. A failed switch
reselects the old tab; a failed new tab also removes its provisional slot.
Retry a failed switch by selecting the target again, not by opening its
address in the incumbent tab.

On commit, restore the selected history and view before publishing its
frame. A refused history copy leaves the new page in place with a limited
history. Only a committed close removes the old slot and its thumbnail.
Native Home uses this same selection transaction without acquiring a web
document. A checkpoint over a native surface saves the retained snapshots,
not the hidden page. An active temporary sign-in tab is never checkpointed.

### Local history

For a local Back or Forward target, classify a copied URL from
`browser_engine_history_peek`. Pass it to `browser_engine_open_history_html`
for a supplied document or `browser_engine_open_local_by` for a synchronous
native opener. The engine checks that the destination still matches, captures
the departing view, protects drafts and reverses the cursor step if opening
fails. The opener must not push another entry or publish on failure. Native
overlays leave the underlying document alone; generated documents restore
their own controls, focus and scroll.

## Navigation API

The lazy `src/bootstrap/navigation.js` module exposes `window.navigation`
over the current document's existing 64-position history window. It does
not load another tab's history or maintain an independent URL stack.
`currentEntry`, `entries()`, `canGoBack`, `canGoForward` and `traverseTo()`
refer to that window. Replacing an entry preserves its key; the replacement
has its own ID. Navigation entry state is independent of `history.state`.

`history.back()`, `forward()` and `go()` reach entries of other documents too.
The page learns that such an entry exists, never its address: it asks for a
step, and the owner that loads script navigations resolves it against the
native cursor. The load then runs like the Back button's, so the page left
behind is not the referrer. `history.state` outlives its realm: before a
document goes, the encoded state of its entries (within the frame message
limits, and while memory allows) moves to the native entries, and a reload or
return to the same address hands it to the new realm before its first script.

Script requests (`navigate`, `reload`, `back`, `forward`) return separate
`committed` and `finished` promises. A same-document commit changes the
current entry before waiting for any intercepted handlers. A failed handler
does not rewind the committed URL. The module dispatches `navigate`,
`currententrychange`, `navigatesuccess`, `navigateerror`, and entry
`dispose` events. A form submission into the page's own window and a link with
`download` fire `navigate` too, with `formData` (POST) or `downloadRequest`; the
page may refuse or intercept them. A device traversal already committed by the engine is an
observation, not another cancelable navigation. An ordinary cross-document
request goes to the browser loader; the outgoing realm does not fabricate
an entry or a success for the incoming page. This is not a persisted
cross-document Navigation API history.

## Declarative refresh

`<meta http-equiv="refresh">` and the `Refresh` response header follow the
HTML Standard's shared declarative refresh steps, with or without JavaScript
(`src/declarative_refresh.c` parses; `src/navigation/declarative_refresh.inc`
owns the rest).

### Which refresh counts

Only a document's first refresh counts: the header, adopted when the document
is created, wins; otherwise the first connected HTML `<meta>` in tree order
whose content parses, in the head or the body, never inside `<template>`, and
inside `<noscript>` only when the page was parsed with scripting off. A meta
that page script inserts or changes later is noticed through the mutation
bridge and counts from that moment. The URL resolves against the document
base; no URL means the document itself.

### Timer and handoff

The timer is page state on the page clock: it starts on the first runtime
advance after commit (after the load event) and pauses whenever page work does
(menus, the keyboard, media). A due refresh is followed exactly like a
page-script navigation. Non-deferring owners such as the lab load it inside
the runtime advance. The PSP and embedding adapter enable
`browser_engine_set_defer_script_navigation` and call
`browser_engine_take_deferred_navigation` once per eligible turn. The engine
takes a submitted form first, then a script-requested URL, then a due
refresh or its one-shot notice. It takes nothing while a replacement is
pending. The caller starts the selected action immediately, before another
engine turn can invalidate borrowed form data or URL attribution.

A refresh navigation is an ordinary cancellable job. The document is the
referrer, there is no user activation, the request passes the ordinary
top-level request policy, and the load replaces the current history entry.

### Cancellation

Any other navigation of the page (even a failed one), unloading it, or the
user editing a form field (`browser_engine_insert_text`,
`browser_engine_replace_text`, `browser_engine_backspace`) cancels a pending
refresh. Non-HTTP(S) targets are never followed but still are the document's
refresh, and a refresh in a child frame does nothing, so no frame can move the
top-level page.

### Keeping the page with the user

- `NAVIGATION_REFRESH_CHAIN_LIMIT` (5) bounds unattended refreshes: the sixth
  consecutive refresh navigation with no user input is stopped, the page
  stays, and the PSP status line says `AUTO-REFRESH STOPPED`. A button press,
  a typed or bookmarked address, or a user-activated link resets the count.
- A refresh to another URL is a redirect and is followed at any delay, but a
  same-URL refresh (an auto-reload or a fragment-only target) is followed only
  while the page is untouched. After any button press since load
  (`browser_engine_note_user_input`), it becomes `NAVIGATION_REFRESH_OFFERED`:
  the engine reports it once as `BROWSER_DEFERRED_REFRESH_OFFERED`, and the PSP shows
  the non-modal note `PAGE WANTS TO RELOAD  SQUARE RELOADS`
  (`PSP_UI_STATUS_RELOAD_OFFER`), Square being the page's reload action. A
  reload would otherwise discard the page someone is reading at the cost of a
  full PSP load, while an unattended page still refreshes.

## Script navigations and history

A top-level navigation requested by page script keeps or replaces the current
history entry as the HTML Standard's history handling says.

- `location.replace()` replaces it: the loaded document takes the entry, so
  back skips the page that redirected (the same mechanism as a followed
  refresh, `navigation_note_intent`). The arming belongs to the next
  navigation that starts, whichever it is. Only that navigation's load or
  direct commit (a site adapter's page) uses it, and only for the address
  that was asked for.
- `location.assign()`, assigning `location.href` or a URL part, and following
  a link push a new entry. Assigning the address already shown replaces the
  entry, as `replace()` does, and the new document starts at the top.
- `location.reload()` and a fragment-only `replace()` keep the entry they are
  on, and `history.replaceState()` renames the current entry in place without
  loading anything. A reloaded document takes the entry's scroll position; its
  first focus does not move the reader.

History entries record which ones share a document in RAM. Back and Forward
reuse the live page only for entries in that group; similar URLs alone do
not prove that two visits shared a document. A redirected history load
keeps the original request URL for future fetches and reports the effective
URL, including any fragment supplied by the server.

## Restoring a page view

For an already loaded page, PSP and libtilefinch use
`browser_engine_change_reading_mode` to prepare Basic or Reader layout and
its controller together. A refusal keeps the previous view usable. Only a
successful switch retires the old interaction targets. The frontend owns
its menus and media backend. Both consumers use `browser_turn_take_request`
to collect native work and `browser_turn_supervise` to handle stalled
navigation; the host supplies timing and decides how to present requests.

History, compact same-document positions and tab snapshots share
`PageViewState`: scroll, semantic focus and Basic presentation hints.
Before moving the cursor, the engine checks ownership once for focus and
the private control records. Those records are separate: they are never
in compact positions or session files. A live traversal keeps the live
form. A reload restores ordinary controls on the matching candidate, or
Basic controls only after the Basic tree exists. A different redirect
destination can keep its own scroll without inheriting the saved draft.

On a live traversal, the browser and script history paths both let
`popstate` and `hashchange` run before restoring a position. A listener
that replaces the entry, even with the same URL, takes over the view;
manual scroll restoration also leaves the page in control. Otherwise
the engine resolves focus before applying scroll against the new layout.
Switching presentations in place additionally keeps two local checkpoints
for the current entry, so a link folded away in Basic can return in normal
view. Those checkpoints are keyed by logical position, not by a slot in
the sliding history window.
