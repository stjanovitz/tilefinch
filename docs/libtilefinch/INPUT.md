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

## Hover and active

Pages use the `:hover` rules of their style sheets for menus that open under
the mouse. `(hover: hover)` is false, so a page that has a layout for touch
screens gives that one, and for the others the view decides when an element
hovers:

- The pointer rests on it for 300 ms. Send every move with
  `TILEFINCH_POINTER_MOVE` and keep stepping the view, which counts the time.
  Moves alone change nothing and lay nothing out.
- A press ends on it, by pointer, touch or key, and the page stays. The
  element hovers after the page's click handlers and the default action have
  run. So a press opens the menu of an element that goes nowhere: a button, a
  list item, a link to `#` or one whose click the page cancels.

An element that hovers does so until the pointer rests on another one or a
press ends on another one, which closes its menu. Everything that holds it
hovers too, so an open menu stays open while the pointer or a press is inside
it, and its links can be pressed.

A press on a link to another page always follows the link, even when a rule
would open a menu there. A phone browser may use up that first tap to open the
menu; here no press is ever lost to one. To open such a menu, rest the pointer
on the link. A host that has only touch input cannot, and the page the link
leads to is then the way on.

`:active` matches what is pressed, and all that holds it, once the press has
been held for 100 ms, until it ends. A tap does not wait for it.

To save memory and layouts, a rule that needs `:hover` or `:active` is kept
only when its block sets `display`, `visibility`, `opacity`, `transform`,
`position`, `top`, `right`, `bottom`, `left`, `inset`, `width`, `height`,
`max-width`, `max-height` or a clip. Such a rule applies whole, colors
included. One that only changes colors or underlines never applies. On a page
without any kept rule no element hovers, and `matches(':hover')` is false.

## Keys

Use `tilefinch_view_key` for editing/navigation keys. Step again after
input to see its result.

## Panel controls

For local packaged applications, include `<tilefinch/application.h>`.
Send the signed encoder delta to `tilefinch_view_dial(view, delta, false)`.
Positive steps move forward; the return value is the number consumed
(up to 16 per call). Use `tilefinch_view_activate(view)` for a push, not
for switch release or repeat. Use the ordinary arrow input for directional
navigation.

Wrap related buttons in an element with `data-tf-group`. Turning stays
inside the nearest such container and wraps; ungrouped controls form
one group. Pass `true` instead of `false` to jump to the next or previous
group. This doesn't change Tab order or require a separate focus map.

For short labels, put `@keyboard` on its own line in the app manifest.
Load `<script src="/tilefinch-keyboard.js"></script>` before your app script.
Wrap the whole panel in one element directly under the body; it's hidden
while the editor owns input.

```js
const page = document.querySelector('main');
const label = document.querySelector('#name');
label.onclick = () => TilefinchKeyboard.open(page, label.textContent, value => {
    if (value !== null) label.textContent = value;
}, 16);
```

`open` returns false for an invalid or already open editor, or when the
initial text is longer than the limit. The last argument limits Unicode
code points (default 32, maximum 128). Cancel,
Escape or `TilefinchKeyboard.cancel()` returns null to the callback.
This is a visible single-line keypad, not a password editor or an IME.
The [Linux example](../../frontends/panel/README.md) combines touch,
directional keys, a dial and physical buttons.

## Text fields

A field's text lives in the page's memory budget, up to
`TILEFINCH_FIELD_BYTE_LIMIT` (1 MiB of UTF-8, excluding the terminator).
Text that does not fit is refused with `TILEFINCH_FAILURE_LIMIT`, not
truncated; only the page's own `maxlength` shortens what is typed. Typing,
Backspace and Delete work at the caret, which page scripts read and move
too. Selection uses UTF-8 byte offsets. Copy with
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
