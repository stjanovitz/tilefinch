# PSP network lifecycle supervisor

This page is for engineers changing how the PSP app brings networking up and
down: the supervisor's states, leases, and teardown order. The transport the
leases protect is in [PSP transport](PSP_TRANSPORT.md).

The PSP network supervisor is the outer lifecycle owner for Tilefinch's
network stack. It does not replace `PspNetworkStatus`: the existing bounded
profile/module/init/association ladder remains intact and is invoked as the
`Starting` service. The supervisor makes ownership, suspend, retry and
teardown policy explicit around that proven ladder.

`Ready` deliberately means “associated with an IP address.” Internet
availability and captive-portal sign-in are not extra supervisor states: the
browser's on-demand, isolated portal operation holds an ordinary transport
lease while it probes and renders, then reports success or failure without
changing stack ownership. See the captive-portal section of the public
security model for that authority boundary.

## Control model

```mermaid
stateDiagram-v2
    [*] --> Off
    Off --> Starting: target ready
    Starting --> Ready: ladder ready
    Starting --> Stopping: ladder failed / target off / suspend
    Ready --> Rejoining: regression hint then probe
    Rejoining --> Ready: probe healthy / rejoined
    Rejoining --> Stopping: APCTL rejoin failed
    Ready --> Stopping: target off / suspend
    Rejoining --> Stopping: target off / suspend
    Stopping --> SuspendedRetained: suspend and full stack
    Stopping --> SuspendedOff: suspend and partial stack unwound
    Stopping --> Off: target off and unwound
    Stopping --> Offline: failure and unwound
    Stopping --> Starting: full-restart escalation and unwound
    SuspendedRetained --> Rejoining: resume
    SuspendedOff --> Starting: resume with ready target
    Offline --> Starting: retry with ready target
```

`Stopping` is a pumped compound state:

```text
StopAdmission -> DrainLeases -> LeaveAPCTL -> UnwindRungs -> destination
                         |
                         +-- timeout, suspend target -> SuspendedRetained
                         |   (stack alive, no new leases, old lease recorded)
                         |
                         +-- timeout, other target -> LeaseWedged
                             (stack alive; unload forbidden until release)
```

Every effect is non-blocking and infallible. Firmware calls, bounded waits and
fallible cleanup are invoked services whose completion comes back as an event.
No timeout grants permission to terminate a stack while another thread might
still be executing inside it.

## Resource invariants

| State | Network resources | Admission |
|---|---|---|
| `Off`, `SuspendedOff` | no rungs | closed |
| `Offline` | no services; utility modules may remain resident | closed |
| `Starting` | none through partial/full, owned by inner ladder | closed |
| `Ready` | full stack | open |
| `Rejoining` | full stack | closed |
| `Stopping` | current stack until reverse unwind completes | closed |
| `SuspendedRetained` | full or retained-wedged stack | closed |

`Offline` means service teardown has completed; retry can never construct a
second stack over initialized services. Resident utility modules retain their
ownership flags and are reused by Retry, or unloaded on Off/suspend.
`SuspendedRetained` preserves the already-proven fast resume path. A suspend deadline that expires during lease
drain retains the stack and its outstanding lease rather than calling
`sceNetInetTerm` underneath curl or the resolver.

The ownership/adoption flags inside `PspNetworkContext` remain context. An
adopted initialized service still has to be terminated during a full reset;
module ownership only decides whether module unload is legal.

## Demand arbitration

The supervisor consumes one resolved target. Request precedence is fixed and
tested:

```text
shutdown > suspend > voice memory inhibit > navigation > multiplayer > boot warmup
```

Each requester has a generation. A stale clear cannot cancel a newer demand.
Voice can therefore unload the network to recover its contiguous allocation
without boot warmup immediately bringing the stack back.

## Event grid

The reducer is total: every state/event cell either transitions or is an
explicit deliberate no-op. The exhaustive host test iterates the complete
matrix. The compact table below uses `-` for that deliberate no-op; `T` means
the common target reconciler handles the cell.

| Event | Off | Starting | Ready | Rejoining | Stopping | Susp. retained | Susp. off | Offline |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| target changed | T | T | T | T | T | T | T | T |
| resume | - | - | - | - | - | probe | start | - |
| ladder ready | - | ready | - | - | - | - | - | - |
| ladder failed | - | stop/offline | - | - | - | - | - | - |
| regression hint | - | - | probe | - | - | - | - | - |
| probe healthy | - | - | - | ready | - | - | - | - |
| probe failed | - | - | - | APCTL rejoin | - | - | - | - |
| rejoined | - | - | - | ready | - | - | - | - |
| rejoin failed | - | - | - | stop/restart or offline | - | - | - | - |
| admission stopped | - | - | - | - | drain/leave | - | - | - |
| leases released | - | - | - | - | leave | clear wedge | - | - |
| drain timeout | - | - | - | - | retain/quarantine | - | - | - |
| APCTL disconnected | - | - | - | - | unwind | - | - | - |
| leave timeout | - | - | - | - | unwind | - | - | - |
| rung unwound | - | - | - | - | next rung | - | - | - |
| unwound | - | - | - | - | destination | - | - | - |
| retry | - | - | - | - | - | - | - | start |

## Consumer boundary

Admission is lease-based. A lease is acquired once per logical operation, not
per HTTP chunk. The shared transport's existing bounded, generation-bearing
slot table is the authoritative lease table: queued, running, completed but
unretired, and preconnect slots all count. The browser thread takes one
bounded snapshot of those atomics per transition; workers never mutate
supervisor state.

The shared transport worker carries page, media, update, and preconnect work.
Curl resolves names through the `gethostbyname` seam, on that worker or, for a
blocking fetch, on the browser thread; one lock serializes its lookups. The
multiplayer worker resolves its STUN server with its own
`sceNetResolverStartNtoA` call, and teardown waits for that worker as well as
for the transport slots. The `gethostbyname` seam first asks the access
point's DNS servers (APCTL primary/secondary) itself over one UDP socket
opened and closed within the call (`src/psp_dns_stub.h`: 400/400/800/800 ms
alternating servers, 2.4 s total), because the firmware resolver can hang
without returning, several lookups in a row. The firmware resolver, stopped by
`psp_network_dns_guard` after 3 s and retried once, runs only when the stub
has no server or socket, gets a truncated reply, or gets no usable answer; an
NXDOMAIN from the stub is final. Single-label and `*.localhost` names skip the
stub. A stub that hears nothing for three lookups the firmware then resolves
stands down for the process, which is what a PPSSPP run relying on
`TILEFINCH_PPSSPP_HOST_ALIASES` (no emulated UDP DNS) sees. Teardown first
closes a global admission gate, asks the worker to cancel, and waits for those
slots. The media machine couples to networking only by retiring its transport
slot during media quiescence.

A consumer error is a hint, not proof of stack regression. DNS/connect and
socket send/receive failures set a one-shot hint; HTTP status, TLS policy, and
timeouts do not. The supervisor samples APCTL immediately and escalates only
a corroborated link failure, so an HTTP 403 or CDN rate limit cannot restart
the PSP network stack. Ready-state monitoring is a cheap APCTL/WLAN probe
every five seconds, not a full interface report.

## Pump policy and performance parity

Background boot warmup advances one bounded ladder unit per frame. Foreground
navigation demand may advance up to 12 quiescent units in the same frame so
the eight pre-association rungs do not add roughly 250 ms at a 30 Hz tick.
When a keyboard owns the frame loop, it may advance an existing boot warmup
from network-service initialization through the IP wait. It never looks up a
profile, loads a firmware module, starts a new network request, or pumps
browser work from that loop. The keyboard does not own the boot request, so
Cancel returns without submitting anything and leaves the existing network
policy unchanged. Validation can disable this overlap with
`validation_keyboard_warmup=0` to compare the same build. Suspend runs no pump
loop, to fit the external power-callback deadline: it closes admission, asks
the workers to stop, and checks them once. A worker still running leaves the
stack retained with a lease wedge, cleared after resume.

Validation records three parity numbers on the same PSP and access point:
cold warmup-to-Ready, navigation-demand-to-Ready, and retained
resume-revalidate time. Shipping builds do not carry shadow bookkeeping.

## Implementation

The reducer is authoritative; callers keep no parallel started/warmup flags.
`Starting` runs the inner ladder; foreground demand advances cheap rungs
within an 8 ms/12-unit slice while background warmup advances one unit after
input and presentation.

Transport admission, five-second health probes, corroborated consumer hints,
one APCTL-only rejoin, and full restart escalation are live. APCTL leave and
reverse rung teardown are explicit pump services: each pump performs at most
one state poll or one firmware termination/unload call. Runtime recovery uses
one pump per browser frame. Compatibility call sites that require teardown to
finish before their next local action synchronously *drive that same pump*
with heartbeat/cancellation opportunities; there is no hidden firmware poll
loop inside the service.

Recovery-target restarts and offline failures terminate APCTL, resolver, Inet
and core services but retain the already-loaded utility modules. The new ladder resets connection
state while preserving their loaded/owned flags, and does not load a second
copy. This avoids a firmware module-reload refusal with a live page/media
heap. Ordinary shutdown, cancellation to Off, and suspension from Offline
still unload owned modules. `tilefinch-psp-network-restart-tests` executes the
production shutdown service with fake firmware calls, checking retained and
adopted ownership, later full cleanup, and a changed shutdown target. The
supervisor suite checks Offline-to-Retry, Off and suspend with resident modules.

A navigation arriving during `Rejoining` or restart-target `Stopping` drives
that same recovery service with the demand quota and keeps presenting its
cancelable reconnect UI. It never treats the inner ladder's stale `READY`
value as proof that the outer lifecycle recovered, and it refuses to open a
new ladder over `LeaseWedged` resources.

Suspend while Ready retains the initialized stack. It closes admission and
requests transport cancellation without waiting past the power deadline. If
a slot remains, `SuspendedRetained` records a lease wedge and unload is
forbidden until the worker publishes retirement after resume. Cancel during
`Starting` only marks the ladder terminal; APCTL disconnect belongs solely to
the outer `Stopping` service.

## Qualification

The pure reducer, request arbitration, complete event grid, and resource
invariants run as host tests. Validation builds observe the authoritative
controller at one event tap and retain mismatches in a bounded RAM ring rather
than aborting a device run. Aggregate output is published through PSPLink, not
written per transition to the Memory Stick.

Device qualification covers cold warmup, foreground demand during warmup,
cancel during association, retained logical suspend/resume, voice memory
reclaim followed by navigation, forced access-point loss, controlled exit, and
the three timing quantities above. A test must report zero state mismatches,
invariant failures, and unsafe stack-unload attempts. Physical power behavior
and AP-controlled loss remain environment-specific observations, not claims a
host injection can establish.

The inner `PspNetworkStatus` ladder remains deliberately independent and owns
only its bounded profile/module/init/association sequence.
