# Downloads and media

This page is for developers writing a host for
[libtilefinch](../LIBTILEFINCH.md) that saves files or plays audio and
video. Both are opt-in. The library does not decode or play media: the
host does. Read [native requests](HOST_SERVICES.md#native-requests)
first, since downloads and media start as requests.

## Managed downloads

For a built-in download queue, enable `handle_downloads` and open a
dedicated writable directory with `tilefinch_view_open_downloads`. Each
view can own one independent queue. Ask the user before passing an
offered download ID to `tilefinch_view_queue_download` instead of answering
it separately. Start or resume by file ID. The bounded library holds up to
12 items, with one active transfer. Keep stepping the view and refresh the
list on `TILEFINCH_CHANGE_DOWNLOAD`. Pause keeps partial data; cancel
removes an unfinished item. Only completed files expose a local path.
After confirming with the user, call `tilefinch_view_delete_download` to
remove a completed file and free its slot. Cancel cannot delete a file
that finished while the prompt was open.
Reopen the same directory to recover the queue. Don't share it between
processes.

With a [host storage driver](HOST_SERVICES.md#supplying-http-and-storage),
the driver must provide `free_space` to enable downloads.

## Media playback

For host playback, enable `handle_media` and validate the offered source.
To save a direct HTTPS play request instead, ask the user first, then
call `tilefinch_view_queue_media_download` with the pending ID. Success
consumes the play request and queues a normal managed download. Start it
with `tilefinch_view_start_download`. This does not dispatch a player.
Decline with the ordinary false answer or call `tilefinch_view_dispatch_media`
instead of answering separately. Its backend receives the original command
and a previous ID for commands that continue the same player. A refused
command consumes the request. Send playback updates on the view thread
with the latest accepted request ID; never relabel an older completion.
Keep the backend alive through its stop callback, which runs on terminal
state, player or page replacement, a successful change of reading mode,
or view teardown. Neither callback may
reenter the SDK. See
[test-services.c](../../examples/embed-sdk/test-services.c) for an example.

Media URLs are untrusted. Never forward browser credentials to a player.

## Captions

For an accepted HTML video, list authored text tracks with
`tilefinch_view_tracks` using the latest accepted player ID. A preferred
track is a hint; selecting it starts an asynchronous WebVTT load. Step the
view, watch `TILEFINCH_CHANGE_CAPTIONS` for load status and query
`tilefinch_view_caption` at the playback position **in microseconds**,
including after seeks. Select -1 to turn captions off. The host still
decodes media, handles in-band tracks, reports player state in seconds
and draws the subtitle text.
