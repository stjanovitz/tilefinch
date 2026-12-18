# PSP media session state

This page is for engineers changing the native player's lifecycle: the
media-session state machine, its resource invariants, and its validation
contract. Sources, demuxing and decoders are in
[Media pipeline](MEDIA_PIPELINE.md).

The PSP media session uses a shallow hierarchical state machine instead of
independently-added control flags. The state machine is the shipping lifecycle
authority. Decoder, demux, transport, DMA, presentation, and buffer ownership
remain separate backend responsibilities.

HLS recovery covers both on-demand and live playlists. Network quiescence can
retire an outstanding worker request; it never permits restarting a response
inside already-consumed segment bytes. Playlist opens use the existing bounded
retry allowance, while failed segment pipelines reopen from the saved VOD
position or the new live edge. Explicit Retry retires any retained pipeline
before opening a new generation and preserves the saved play/pause intent.
Online opens publish one network demand, then wait incrementally under the
existing open deadline and cancellation scope. Offline playback bypasses this
check. Terminal playback failures quiesce their owners instead of leaving a
failed panel over a controller that still says Playing.

Audio supply does not introduce another playback state machine. The backend's
read-only admission policy uses the lifecycle machine's existing play/buffering
intent and the bounded PCM/compressed queues. Reset, refusal recovery, and a
full compressed queue forbid both supply exceptions. A low PCM reserve permits
lookahead only during audible playback; the separate future-picture clock
escape also works during priming/buffering, before audible playback can start.
Neither decision releases a picture or starts a firmware job itself.

The audio output worker retains its in-flight ownership fence through the
firmware call, optional hardware observations, and queue-position commit.
Seek/reset cannot acquire that queue between output completion and bookkeeping.
Output failure releases the fence without consuming the queued block. Host
tests execute this worker with deterministic firmware-boundary probes in both
shipping and diagnostic configurations, alongside the pure lifecycle reducer.

The host-compilable model lives in `psp_media_state.c`. Its transition
function is pure: it receives one pre-sampled event and returns the next state
plus non-blocking commands. Blocking or fallible work is an invoked service
which later supplies a completion, timeout, or failure event.

The state machine is source-independent. Provider video, offline files, and
compatible page `<video>`/`<audio>` elements enter the same opening and
playback states. A high-confidence structured `AudioObject` preview uses the
same page-audio route with no synthetic DOM element or node handle. For page
media, activation resolves the selected
MP4/M4A or HLS source, applies
`media-src`, mixed-content, private-network, CORS, cookie, redirect, and content-
blocking policy, and launches the native player. MP4 uses a one-byte Range
probe before the progressive demux; page audio selects its AAC track and the
existing audio-only backend without allocating a video surface. Page audio
that answers MPEG audio opens instead through the MP3 source on the HLS
worker path ([MP3 page audio](MEDIA_PIPELINE.md#mp3-page-audio)); a secure
page's plain-HTTP station that the HTTPS upgrade cannot reach fails the open
into the one-time unencrypted-audio question, whose Retry is "Play anyway"
(SECURITY_MODEL.md, "Unencrypted audio"). HLS parses
large rolling playlists incrementally, retains only a bounded live-edge
window, and uses at most one video and one audio MPEG-TS sample source.
Baseline/Main plus AAC-LC normally routes through the PSP firmware backend.
High profile, Baseline/Main streams the firmware would refuse, and every
stream after the optional software decoder has taken the Media Engine route
through that decoder ([route selection](MEDIA_PIPELINE.md#route-selection)).
Rolling live HLS periodically replaces its
playlist window and keeps a continuous local timestamp origin; it exposes
Play/Pause and Close but not seek. All routes then use the same clock and state
transitions. No page-media bytes are written to the Memory Stick.

## Resource invariants

Control state and resource ownership must agree at every transition:

| State | Pipeline invariant |
|---|---|
| `Idle` | no pipeline and no retained plan |
| `Opening` | zero or one partial pipeline |
| `Priming`, `Playing`, `Paused`, `Buffering`, `Seeking`, `Recovering` | one complete pipeline |
| `Dormant` | one complete hidden pipeline retained for same-video replay |
| `Quiescing` | zero, partial, or complete pipeline; no new work admitted |
| `Suspended` | no reachable pipeline; optional resume plan retained |
| `Failed` | no reachable pipeline; failure record retained |

Backend health is independent. A quarantined decoder can retain memory which
is unsafe to free, but no session pipeline may reach it. Retry is disabled
until process restart. This keeps `Failed`'s pipeline invariant truthful
without pretending quarantine reclaimed firmware-owned state.

Transport priority follows admitted media work, not the URL in the omnibar.
`Opening` and a visible online player reserve two of the five background-worker
descriptors page requests share (the sixth is kept for blocking requests). `Dormant`, hidden internal views, `Failed`, and closed players do
not: a retained decoder receives no feed while hidden, and reopening it
reacquires the reservation before the next media request. This prevents Back,
a cancelled candidate navigation, or a failed video open from permanently
reducing later page and search capacity from five descriptors to three.

No resource-bearing state transitions directly to `Failed` or `Suspended`.
It first enters `Quiescing`, even when an early open failed before allocation;
the service then completes its irrelevant phases immediately.

## Language and track changes

The profile's preferred video language is sampled into each YouTube resolver
service token, including speculative pre-resolution, so a cached resolution
cannot be adopted after the preference changes. Resolution retains bounded
six-entry audio and subtitle catalogs. A native-player audio selection records
the exact track id and performs a close/reopen transaction at the current
position while preserving the machine's play/pause intent; it is not a second
decoder-control authority and is not classified as failure recovery.

The audio, subtitle, and alternate-language preferences are independent
profile settings, defaulting to the PSP's system language. The parser scans
the bounded player inventory but keeps only the six highest-ranked distinct
audio and caption descriptors. Exact selected IDs, exact BCP-47 tags,
primary-language fallbacks, the alternate language, and the authored default
are ordered without per-track allocation, and a late track can displace a
weaker retained one, so the six-entry bound cannot hide a preferred language.
Triangle opens the native player's track menu.

Subtitles are optional presentation data rather than a media-machine state.
They default off. An explicit selection runs a separate bounded resolver job
which copies only the selected caption URL and six-row catalog into the
session; it never replaces the live A/V stream. Once A/V is ready, the session
fetches one bounded credential-free WebVTT document outside the two
media-reserved transport slots. Parsing creates one capped cue table charged
to the session budget. Seek uses the same clock lookup, and close/reopen
cancels the resolver/request and releases every cue. Resolve, fetch, parse, or
unsupported-track failure never changes playback state. The subtitle
preference affects only ranking. Caption size, and either an opaque box or a
text shadow, are profile settings; the opaque player furniture avoids
importing moving 8888 video into the RGB565 chrome compositor.

### Tracks on ordinary web videos

`page_captions_collect` snapshots up to six direct caption/subtitle
`<track>` children of the activated video. The element, not the movie URL,
identifies the catalog: different elements may play the same file. Discovery
does not fetch the tracks. The first declared default selects a track;
otherwise the player starts with subtitles off.

The page path uses the fetch scheduler with the video's origin policy.
Both sources publish a `MediaCaptionSelection` (six menu rows, a selected
index and one URL) without replacing the live A/V stream. Other URLs stay
with the page catalog or provider. Neither HTML track discovery nor cue
lookup depends on a provider resolver.

`webvtt_builder_create` requires a signature and preserves authored blank
intervals. Only the provider adapter opts into generated timed text with
an optional signature and short-gap bridging. That choice belongs to each
document; seeking and retrying use the same bounded window machinery. A track
switch or teardown cancels the outstanding transfer and drops the partial
builder. The session owns the resulting timed text, not the page DOM.
Styles, regions and HLS subtitle rendition discovery are not implemented.

## Control graph

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Opening: OPEN

    state Opening {
        [*] --> Resolving
        Resolving --> StreamPrime: HLS source
        StreamPrime --> DecoderPrepare: source ready
        Resolving --> DecoderPrepare: provider / offline source
        Resolving --> VideoRange: page MP4 source
        DecoderPrepare --> VideoRange: normal playback
        DecoderPrepare --> AudioRange: audio-only route
        VideoRange --> VideoDemux
        VideoDemux --> VideoPrime
        VideoPrime --> AudioRange: separate audio track
        VideoPrime --> PlaybackCreate: no separate audio track
        AudioRange --> AudioDemux
        AudioDemux --> PlaybackCreate: audio-only or after video prime
    }

    Opening --> Priming: OPENED
    Opening --> Quiescing: OPEN_FAILED / failed
    Opening --> Quiescing: CLOSE / idle
    Opening --> Quiescing: SUSPEND / suspended

    state Priming {
        [*] --> Feeding
        Feeding --> WaitingForSource: SOURCE_STARVED
        WaitingForSource --> Feeding: SOURCE_AVAILABLE / BUFFER_STABLE
    }

    state Seeking {
        [*] --> SeekPreparing
        SeekPreparing --> SeekWaitingForSource: SOURCE_STARVED
        SeekWaitingForSource --> SeekPreparing: SOURCE_AVAILABLE
    }

    Priming --> Playing: PRIME_READY and resume=play
    Priming --> Paused: PRIME_READY and resume=pause
    Priming --> Buffering: PRIME_READY while source still starved
    Playing --> Paused: PAUSE
    Paused --> Playing: PLAY and ready
    Paused --> Priming: PLAY and prime needed
    Paused --> Buffering: PLAY and source needed
    Playing --> Buffering: SOURCE_STARVED
    Buffering --> Playing: BUFFER_STABLE and ready
    Buffering --> Priming: BUFFER_STABLE and prime needed
    Buffering --> Paused: PAUSE

    Playing --> Seeking: SEEK
    Paused --> Seeking: SEEK
    Priming --> Seeking: SEEK
    Buffering --> Seeking: SEEK
    Seeking --> Seeking: SEEK supersedes generation
    Seeking --> Priming: SEEK_COMPLETE

    Playing --> Recovering: DECODER_REFUSED
    Paused --> Recovering: DECODER_REFUSED
    Priming --> Recovering: DECODER_REFUSED
    Buffering --> Recovering: DECODER_REFUSED
    Seeking --> Recovering: DECODER_REFUSED
    Recovering --> Priming: RECOVERY_COMPLETE
    Recovering --> Seeking: RECOVERY_COMPLETE and pending seek
    Recovering --> Quiescing: RECOVERY_FAILED / failed
    Playing --> Quiescing: PLAYBACK_FAILED / failed
    Paused --> Quiescing: PLAYBACK_FAILED / failed

    Playing --> Dormant: CLOSE and retainable
    Paused --> Dormant: CLOSE and retainable
    Priming --> Dormant: CLOSE and retainable
    Dormant --> Paused: OPEN same pipeline
    Dormant --> Quiescing: OPEN different pipeline / opening
    Dormant --> Quiescing: RECLAIM / idle

    state Quiescing {
        [*] --> StopAdmission
        StopAdmission --> CancelTransport
        CancelTransport --> QuiesceBackend
    }

    Quiescing --> Idle: BACKEND_QUIESCED and target=idle
    Quiescing --> Opening: BACKEND_QUIESCED and target=opening
    Quiescing --> Suspended: BACKEND_QUIESCED and target=suspended
    Quiescing --> Failed: BACKEND_QUIESCED and target=failed
    Quiescing --> Suspended: BACKEND_QUARANTINED and target=suspended
    Quiescing --> Failed: BACKEND_QUARANTINED
    Suspended --> Opening: RESUME with plan
    Suspended --> Idle: CLOSE
    Failed --> Opening: RETRY and backend healthy
    Failed --> Idle: CLOSE
```

`Priming` is not `Buffering`. Priming deliberately holds presentation until
the first eligible video frame and required audio prefix are ready. Buffering
is a steady-state transport refill. When bytes stop during priming, the state
is `Priming.WaitingForSource`; two independent mode flags are not required.

Leaving `Buffering` is readiness-dispatched. A brief stall whose audio ring
did not drain returns directly to `Playing`; a drained presentation returns to
`Priming`. This preserves existing behavior and avoids adding a visible hold
after every transient refill.

`Dormant` represents a healthy paused pipeline retained for instant same-video
replay. Calling that state `Idle` would make the resource invariant false, so
retention is explicit and reclaimable.

## Total event grid

Every valid event/state pair is defined. Inapplicable events are deliberate
no-ops, not absent cases. Important non-obvious cells include:

- `PAUSE` during priming, seeking, buffering, or recovery updates the resume
  target without violating an in-flight operation;
- every `SEEK` carries the intended post-seek play/pause state; seeking while
  playing therefore feeds the first new frame without requiring a second Play
  input, while a seek from Pause remains paused;
- `Seeking` projects a distinct UI fact from generic opening/priming: the
  centre may report loading, but the committed scrubber and opaque footer stay
  present across cooperative work slices and the first replacement frame;
- `SEEK` during seeking re-enters it with a new generation;
- `SEEK` during recovery records the newest target and starts it at the first
  safe recovery boundary;
- `DECODER_REFUSED` during paused, priming, buffering, and seeking enters the
  same recovery discipline;
- `PAUSE_AFTER_FRAME` records a one-shot boundary and `FRAME_DISPLAYED`
  consumes it; ordinary frame presentation does not dispatch continuously;
- preview start/end and playback end are explicit events, so seek chrome and
  replay state are projections rather than parallel UI authority;
- `CLOSE` and `SUSPEND` are accepted during opening and every active state;
- repeated close/suspend events during quiescing cannot bypass its ownership
  ordering;
- a steady-state playback failure, including one published just after its
  pipeline was released, still crosses the explicit quiesce boundary before
  `Failed`.

Host tests enumerate the full event/state product, require a handled result,
and check the resource invariant after every result.

Track indices belong to the currently resolved catalog. When an open discards
that catalog, it also removes the old audio/subtitle choices until resolution
publishes their replacements; chapter and queue navigation remain available.
An audio choice made after catalog publication may supersede an opening
pipeline even before a playback owner exists. Its replacement carries the
newest committed seek, otherwise the existing continuation, and its paused or
playing intent. Stale job flags must not turn a paused continuation back on.
The known duration survives a same-video resolver refresh so the continuation
can accept seek and chapter input while disconnected. A different route clears
that duration; resolved URLs and formats are never retained by this rule.

## Effects and invoked services

Transition commands only request work. They never wait for it. The controller
sees three truthful quiescing rungs: stop admission, cancel transport, and
quiesce the backend. Codec drain, DMA join, timeout classification, and the
quarantine decision remain inside backend ownership code because they are not
independently pumpable controller services. That invoked backend service later
returns `BACKEND_QUIESCED` or `BACKEND_QUARANTINED`. Resource release is
immediate only after it established that no worker, DMA transfer, GE path, or
borrowed surface can still reference the pipeline.

Quiescing uses target-sensitive pump policy without changing its ordering:

- suspend uses aggressive budgets because the PSP power callback has an
  external deadline;
- close uses ordinary cooperative budgets so chrome remains responsive;
- failure starts cooperatively but escalates promptly when the decoder is
  already suspected wedged.

## UI projection

Chrome is a pure projection of `(state, context)`, not a list of UI deltas.
This prevents stale overlays and makes authoritative and shadow projections
directly comparable. The projection describes visibility, progress overlay,
control availability, playing state, and whether Retry is legal.

The projection also declares the exact bounded rectangles it may write. The
8888 video bridge imports a decoded-picture backdrop only for translucent
regions; the opaque title and bottom bars start from clean scratch and cannot
sample a changing frame. Host tests composite onto a poisoned surface and
require every changed pixel to lie inside the declaration, while pixels
outside it must retain the decoder's exact bytes. Geometry and ownership
therefore remain part of one projection rather than parallel compositor state.

Input handling and publication preserve that single authority. Revealing the
controls, moving a seek preview, dismissing a preview, closing, and retrying
already change useful UI state before their potentially slow service runs, so
the frontend may publish those pixels before dispatch. Play/Pause is different:
the input layer produces only a `PLAY` or `PAUSE` intent. The reducer consumes
that event, commits the new state, and only then may the ordinary end-of-frame
present publish the resulting glyph and legend. A pre-dispatch present for
Play/Pause would expose the old projection for one vblank and the new one on
the next, which appears as a flash across the bottom chrome.

This is a presentation-order rule, not another lifecycle flag. The UI helper
classifies whether an intent has meaningful pre-dispatch pixels; it never
predicts the reducer's next state.

## Supervised media opens

A media open runs under the loading-UI supervisor
([UI during page work](UI_DURING_PAGE_WORK.md#the-loading-ui-supervisor)),
which draws a copy of the player state from the callback thread. That copy
points at the session's presentation: the track and chapter labels, the
caption row, the queue and the rotation. Three rules keep the two threads
from disagreeing about it.

- **Writers take the fence for the store alone.** The session installs the
  supervisor's presentation fence as that presentation's `fence`
  (`PspMediaSessionPlatform.fence_acquire`). The `psp_ui_media_set_*` setters
  shape text before taking it and skip it when nothing changed, and the
  session prepares track, chapter and queue rows aside before storing them in
  one step.
- **The supervisor never writes the presentation.** A press that would change
  it (the track menu, Auto next, the caption toggle's memory) first moves the
  supervisor's copy onto a private copy of the presentation
  (`psp_ui_media_update_detached`), so the press shows at once and the menu it
  opened takes Circle.
- **Every press reaches the player once.** Every press the copy takes is
  queued, whether it moved the copy or not (`psp_ui_media_supervisor_press`).
  The browser thread applies the queued presses to its own player state at the
  next refresh of the copy or at the scope's end, derives their actions there,
  and the refreshed copy borrows the presentation again. The actions wait in a
  two-slot mailbox (`psp_ui_media_press_queue_settle`): the newest timeline
  action (preview, seek, play/pause) goes to the session at each refresh, and
  the newest other action (a queue entry, a track, rotation, close) at the
  scope's end, so a timeline press after a command cannot replace it. Because
  the scope spans browser-loop frames, that loop takes no button edges from
  the pad or the latch while it is up (`psp_input_loop_edges`), only the stick
  and held buttons.

The declarations and their contracts are in `internal/include/tilefinch/psp_ui.h`
beside `psp_ui_media_update_detached`.

## Network impairment contract

Transport recovery is policy beneath the lifecycle machine; it does not add
parallel session states. `Playing` enters `Buffering` only after 350 ms of
continuous source starvation. Presentation then stops while source and decode
work continue. A normal refill requires two seconds of network runway and a
continuous 250 ms stable interval before presentation resumes. Startup and a
page with repeated stalls require three seconds; after repeated trouble the
stable interval rises to 600 ms. This prevents brief radio gaps from flashing
the chrome and prevents a marginal refill from oscillating between Playing and
Buffering.

A demanded range window treats useful bytes as progress regardless of their
rate. With no progress, fresh connections are attempted after 2, 4, and 8
seconds. After the third attempt, the last request remains eligible to recover
until the logical incident reaches an absolute 30-second deadline. The
deadline survives replacement connections, so a one-byte trickle cannot keep
the player pending forever. A seek or a newly selected logical window starts a
fresh incident and immediately supersedes the old request.

Malformed, short, or range-rejecting responses are never admitted. Provider
routes can spend a bounded candidate-refresh allowance, and a user who selected
360p may then try the 240p route; a pinned 240p preference is not silently
changed. Terminal delivery failure enters the ordinary failure/quiesce path and
produces the bounded diagnostic snapshot rather than leaving Buffering active
forever.

The host resilience gate uses the real range source, MP4 demux, scheduler, and
buffer policy against deterministic delivery faults. Its coupled scenario
continues feeding while the presentation clock is held, distinguishes fetched
samples from displayed samples, bounds A/V skew, and requires every buffering
episode to close after stable recovery. The PSP background transport worker
and firmware presentation path remain hardware-qualified boundaries.

## Validation contract

The reducer is authoritative and host-compilable. Tests enumerate the complete
state/event product, require every cell to be handled, and assert the resource
invariant after every result. Scripted traces cover cold open, both startup
orderings, playback, pause, forward and backward seek, source starvation,
decoder refusal, superseded seek, close, suspend, resume, retry, and teardown.

Validation PSP builds retain a bounded transition ring and aggregate counts
for state mismatches, invariant failures, stale service completions, slot
generation mismatches, DMA/surface quarantine, claimed/staged/displayed
identity, buffering, skew, and watchdog recovery. These records stay in RAM
during a run and are normally published once through PSPLink; the playback
path does not write them to the Memory Stick.

The following rules keep telemetry from certifying the wrong pixels:

- events enter through one browser-thread tap and use one pre-sampled context;
- a present is counted only at the shared on-screen completion funnel;
- decoded and staged pictures carry slot, generation, identity, PTS, and a
  bounded pixel signature;
- expected supersession discards are distinguished from unexplained stale
  completions;
- recovery wall time and media-time reposition are measured separately;
- release builds compile the transition trace and validation formatter out.

A committed rewind of at least 30 seconds in a video stream (not audio-only
playback) replaces the codec backend through the normal
quiesce/open services, on either decoder route (`psp_media_seek_reopens_backend`
does not depend on the route). On the software route the reopened stream
returns to the software decoder, which still owns the Media Engine. Scrub movement is UI-only: it changes the highlighted
target without resetting firmware or superseding HTTP ranges. Committing a
smaller seek performs one bounded reset, then cooperatively proves that both
the video and audio source heads are resident before entering `Priming`.
Startup or a committed seek may leave `Priming` only after a claimed picture
crosses the displayed baseline; the physical DAC hold is an actuator fact, not
proof that this control boundary occurred.

`reopen_seek_completion_pending` is validation accounting only. It
distinguishes a user-requested rewind which uses the reopen service from an
ordinary resume-open when counting seek completions. It never chooses a state,
command, guard, target, or resource transition.

The model does not own codec, DMA, transport, or demux policy. It constrains
when those services may be invoked and when their resources may be released.
Hardware qualification cases are listed in
[Device qualification](DEVICE_QUALIFICATION.md).
