# Input

This page is for developers writing a host for
[libtilefinch](../LIBTILEFINCH.md). It covers pointer, touch, keyboard
and text-field input. The host owns the window, so it maps its own events
to these calls. All coordinates are content pixels: relative to the
content area, excluding native chrome.

## Pointer, focus and scroll

`tilefinch_view_input` accepts content-relative pointer, focus and scroll
operations. SPATIAL moves focus; ARROW offers the key to the page first.
`tilefinch_view_pointer`, `tilefinch_view_scroll`, `tilefinch_view_focus`
and `tilefinch_view_activate` are shorter forms of the same operations.

Send a primary touch through `tilefinch_view_touch` **instead of** a
synthesized mouse event. Cancel an outstanding contact when the host loses
focus. A vertical drag cancels tap activation.

For a direct touchscreen, check `tilefinch_features() & TILEFINCH_FEATURE_MULTITOUCH`
and set `config.multitouch = true` before creating the view. Send each changed
contact to `tilefinch_view_contact(view, id, phase, x, y)` instead of sending
mouse or primary-touch copies. Keep the host ID stable through its last
move and release; an ID may be reused after release. For a touchscreen-only
cancel event, call `tilefinch_view_cancel_contacts`.

On focus loss call `tilefinch_view_cancel_input` once to cancel mouse,
primary touch and multiple contacts together. Drop the host's pressed state.
A request to change to a valid viewport size also cancels gestures before
replacing the old layout, even if allocation later fails. Start a fresh
gesture after a resize or document replacement.

The opt-in view exposes up to five contacts as DOM Touch and Pointer Events.
The page interprets gestures such as pinch zoom. A single unclaimed vertical
drag scrolls the page; multiple fingers never activate a link. Set
`touch-action: none` on a map that handles its own panning. Existing hosts
that do not opt in retain their non-touch browser surface.

Call `tilefinch_view_note_user_input` when the user interacts with native
controls.

## Keys

Use `tilefinch_view_key` for editing/navigation keys. Step again after
input to see its result.

## Text fields

The standalone SDK edits fields up to `TILEFINCH_FIELD_BYTE_LIMIT`
(4,096 UTF-8 bytes, excluding the terminator). An edit that exceeds the
limit is refused, not truncated. Selection uses UTF-8 byte offsets. Copy with
`tilefinch_view_copy_selection` and paste with `tilefinch_view_insert_text`;
the host owns the system clipboard. Copy refuses sensitive fields. The
host draws IME preedit between
`tilefinch_view_begin_composition` and `tilefinch_view_end_composition`.
Pass NULL and zero to cancel. A commit after focus or document replacement
is refused. This is field editing, not selectable arbitrary page text; for
that see [selecting page text](NAVIGATION.md#selecting-page-text).

Use `tilefinch_view_state` to route input: it says whether the focused
element is editable.

## Game controllers and native keyboards

Gamepad helpers are in `<tilefinch/gamepad.h>` and have C linkage in C++.
A host with a synchronous native keyboard uses the field tickets in
`<tilefinch/advanced.h>`. The PSP uses the common page input dispatcher
without linking the desktop adapter.
