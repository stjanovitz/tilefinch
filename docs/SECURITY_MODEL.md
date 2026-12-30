# URL, request, and cookie security model

This is the bounded URL, request, and cookie policy of the Tilefinch browser,
for contributors and security reviewers. It fails closed where Tilefinch lacks
the data or algorithms needed for a full browser decision. It is not a claim
of WHATWG URL, Fetch, cookie, CSP, or browser-security conformance.

## Security defaults and compatibility controls

Tilefinch uses HTTPS-first top-level navigation and never silently falls back
to HTTP after a failed upgrade. HTTPS pages block active mixed content;
eligible HTTP images and media are upgraded once and then blocked if HTTPS
fails. Public pages cannot reach loopback, link-local, or private-network
peers, while a user may still enter a local address as a top-level page. A
bounded session HSTS table remembers verified HTTPS policy without writing to
the Memory Stick, and ordinary unpartitioned third-party cookies are blocked
by default.

Some old sites need exceptions. Mixed-content and third-party-cookie grants
are explicit, bounded per-site compatibility controls; mixed-content grants
expire when Tilefinch exits. A narrower, one-time question lets a secure
page's plain-HTTP audio stream play
([Unencrypted audio](#unencrypted-audio)). JavaScript can be disabled
globally or for the current site. These controls improve compatibility and
recovery but do not turn the shared process into a security sandbox. The
sections below define the precise request, redirect, cookie, CSP, SRI,
iframe, cache-provenance, and exception rules, along with the boundaries
Tilefinch does not claim to cross. [Privacy](PRIVACY.md) summarizes, for PSP
owners, what Tilefinch sends and stores and the settings that control it.

## Canonical HTTP(S) URLs

`TilefinchUrl` is the shared parser for absolute HTTP and HTTPS page URLs. It
provides one basis for origin comparison, URL resolution, downgrade checks,
history/network normalization, and cache keys.

The canonical form lowercases scheme and host, removes a default port, resolves
dot segments, and supplies `/` for an empty path. A request/cache key also
removes the fragment because fragments are not sent in an HTTP request.
User-information is rejected instead of being silently converted into page
identity or transport credentials. Script may read and write it on its own
`URL` object or on a link, as the URL Standard has it, but no request,
location, history entry, or referrer takes an address that holds it.

The engine retains the normalized logical request URL, including its fragment,
separately from that fragmentless wire key. HTTP trace v9 and later record
both identities: transport matching uses the wire URL, while replay also
requires the exact normalized logical URL, so two navigations that would send
the same HTTP request but name different fragments cannot alias the same
replay record ([HTTP trace handling](#http-trace-handling)).

Addresses are bounded to 2,047 serialized bytes. The exceptions, up to 8,191
bytes, are an intermediate hop of a navigation's redirect chain, because
sign-in hand-overs carry one-time tokens of several kilobytes in a
`Location`, and the address of a script's own `fetch()` or XHR:

- Only the fetch layer's hop machine and the record of a script's request
  hold such an address, in a budget-owned string.
- Every rule a hop must pass reads it whole: HSTS, mixed content, CSP, the
  blocked-origin list, the content blocker, the local-network rule, the
  request context, cookies, and site identity. The origin, same-origin, site,
  downgrade, and potentially-trustworthy checks accept it too.
- A chain that would end on such an address after a redirect fails. No
  document, history entry, session record, or referrer holds an address over
  2,047 bytes, and the plain URL parser and writers refuse one
  (`internal/include/tilefinch/url.h`).

A `URL` object, a link's address, and `URLSearchParams` are script data that
reach nothing by themselves; only the page's memory bounds them.

One parser (`src/web_url.c`) turns what a page wrote into a serialized
address: it follows the URL Standard, IDNA included. A result is used for a
request or a document only when it also passes the stricter reader in
`src/url.c`, which takes ASCII `http:` and `https:` addresses alone and
refuses user information, port 0, whitespace, and control bytes.

A host whose last label is a number is an IPv4 address however it is written
(`134744072`, `0x08080808`, `8.8.2056`, octal parts), because the resolver
and libcurl read it that way. It is serialized as its dotted quad, as the URL
Standard does, so origins, site keys, and cookie scopes are per address
(`127.1` is `127.0.0.1`), and it is classified only by the address it denotes
([Local network protection](#local-network-protection)).

### Reserved internal origin and frontend route gating

`tilefinch.local` and `*.tilefinch.local` are reserved internal origins and
are unconditionally blocked by the shared fetch and navigation policy
(`src/fetch/fetch_policy.c`, `src/navigation/navigation_load.c`); they can
never be fetched over the network or reached through an HTTP redirect.

The engine tracks an authoritative `network_document` flag on each committed
document (`NavigationPage` / `DomBridge`), independent of page DOM attributes
or URL text. Untrusted network documents and captive-portal sessions cannot
invoke internal `tilefinch://` routes, `/offline*` management routes (and
`/offline/youtube?id=<id>` additionally binds the requested ID to the active
watch page's `v=` parameter), screenshot capture, or native media provider
handoff (`data-tilefinch-provider-media`).

## Request context

`TilefinchRequestContext` is the immutable input to request-policy decisions. It
records the target, initiator, top-level URL, method, mode, credentials mode,
destination, top-level-navigation state, and user activation. From that value
the engine derives same-origin/same-site state, whether credentials may be
sent, Lax-cookie eligibility, and `Sec-Fetch-Site`, `Sec-Fetch-Mode`, and
`Sec-Fetch-Dest` values. Every page-originated request carries one
([Page resource and embedding policy](#page-resource-and-embedding-policy))
rather than each loader comparing host strings.

The three credential modes are `omit`, `same-origin`, and `include`. `omit`
disables cookie transport rather than merely supplying an empty Cookie header;
`same-origin` is evaluated against the credential origin. Explicit Cookie
fields are browser-owned and cannot enter through page-controlled extra
headers. If a `same-origin` redirect chain crosses that origin boundary, its
credential state becomes sticky-tainted: the target hop and all later hops are
credentialless, even if the chain returns to the original origin. Response
cookies are retained only from hops that were credential-eligible before their
`Location` was evaluated, and are associated with the URL of the hop that
supplied them, not with the final URL.

Redirects are bounded to HTTP(S) and a maximum of eight hops. Redirect
response bodies are not representations of the requested resource: once a
bounded redirect response has complete headers, both synchronous and pumpable
transports stop that body and advance the hop under the same absolute
deadline. A transport setup or header-allocation failure aborts the request;
it never continues with a partially changed URL, method, referrer, identity
profile, or policy-header set.

Redirect detection distinguishes an absent `Location` field from a present
field with an empty value. The latter is a valid relative reference, resolved
against the current logical URL; as with any `Location` lacking a fragment
delimiter, it inherits the current fragment. It is therefore followed under
the ordinary eight-hop bound rather than treated as a response without a
redirect target.

Response `Referrer-Policy` is security metadata, not merely a page-visible
header. Every response block resets and fills a dedicated bounded policy
field plus an explicit header-present bit. This storage is independent of the
bounded `response_headers` snapshot, so an earlier collection of large
ordinary headers cannot silently discard a later policy. Capture and replay
bind the normalized policy value, presence, and metadata-validity state.

Page-controlled extra headers are parsed once at the native boundary. All
`Sec-*` and `Proxy-*` names, connection/framing fields, cookies, client hints,
user-agent/referrer/origin metadata, method-override headers, and other
Fetch-forbidden transport fields are rejected. Browser metadata must use the
typed request fields. `Authorization` and ordinary application `X-*` headers
remain intentionally available and are stripped when redirect policy requires
it. Proxy CONNECT response headers are suppressed by the host transport.

Informational 1xx fields are a separate response block. Their cookies,
metadata, and headers are discarded; only the final response can reach the
stream consumer or influence an explicit redirect hop.

### Per-site User-Agent

Every request carries `TILEFINCH_BROWSER_USER_AGENT`
(`internal/include/tilefinch/user_agent.h`) except where
`src/site_identity.c` names a site. In the PSP browser it is:

```text
Mozilla/5.0 (iPhone; PlayStation Portable; Tilefinch/0.1) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.4 Mobile/15E148 Safari/604.1
```

libtilefinch names the host operating system instead
([TLS and the user agent](LIBTILEFINCH.md#tls-and-the-user-agent)). The identity belongs to the top-level
document: a top-level navigation takes it from its target, and each redirect
hop of that navigation takes it from the hop's own target, so every document
gets the identity of the host that served it. Subresources (including
third-party ones), frames and their requests, fetch/XHR, `sendBeacon` and
workers carry the identity of their top-level document, and that document's
realms report it as `navigator.userAgent` and `navigator.appVersion`. Client
Hints are the same everywhere. A caller that sets an explicit User-Agent (a
native service such as the YouTube provider) keeps it on every hop.

Two Google sites get a plain user agent instead:
`Mozilla/5.0 (PlayStation Portable) Tilefinch/0.1` in the PSP browser, and
`Mozilla/5.0 (<OS>) Tilefinch/0.1` in libtilefinch, with the same `<OS>` as
its usual user agent:

| Top-level host | When | Why | Refusal |
|---|---|---|---|
| `accounts.google.com` (exact host, default port) | Always | The usual UA gets a sign-in page too heavy for the page budget; the plain UA gets a light page of inline scripts. | Nothing changes the identity or loads again. Google's `/signin/rejected` or `/v3/signin/rejected` page, HTTP 429 from `accounts.google.com`, or a `/sorry/` page that an `accounts.google.com` request redirects to or one of its pages opens, is shown as Google sent it; for the rejection page the browser adds its own notice that Google refused the sign-in. |
| `google.com`, `www.google.com` | After **Try Google anyway**, until the browser restarts | The usual UA gets a WAP "Update your browser" page. | HTTP 429, `/sorry/`, the XHTML-MP page, or a failed search load clears the choice and shows the local search page with a note. |

YouTube (`www.youtube.com`, `accounts.youtube.com`), `gstatic.com` as a
top-level page and every other Google host keep the usual UA. This is the only
identity change: the browser claims no other browser, device or OS version.

### Per-site ARIA properties

Every page has the ARIA reflection properties that pages commonly set:
`role`, `ariaAtomic`, `ariaChecked`, `ariaCurrent`, `ariaDisabled`,
`ariaExpanded`, `ariaHidden`, `ariaLabel`, `ariaLive`, `ariaPressed` and
`ariaSelected` (the `RV` rows in `src/js_runtime/reflected_attributes.inc`).

The rest of ARIAMixin, its other string attributes and its element-reference
attributes (`ariaLabelledByElements`, `ariaActiveDescendantElement` and the
rest), exists only in realms whose document is on `google.com` or one of its
subdomains (the list is in `src/site_identity.c`). Google's sign-in check
compares an element's properties with a Chromium browser's; on other pages
the members would cost resident bootstrap memory for little use. A realm's
own document URL decides, so a frame from `accounts.google.com` gets them
inside any page, and a frame from another site inside a Google page does not.
The `aria-*` content attributes work on every page; only the properties are
absent.

## Mixed content and HTTPS-first navigation

An HTTPS document cannot open an HTTP channel through scripts, stylesheets,
frames, fonts, fetch/XHR, or other active content. Eligible image and media
requests are upgraded once to HTTPS before transport and are blocked if that
request fails; they never fall back to HTTP. The shared transport applies the
same rule to the initial request and every explicit redirect hop, so a loader
cannot omit it and an HTTPS response cannot redirect silently to HTTP. HTTP
loopback remains potentially trustworthy for local development.

A bounded 16-site compatibility table can explicitly permit mixed content for
a top-level site. It is off by default, set per site under **Page tools →
Site information → Permissions & controls → Mixed HTTP (session)**, and
exists only for the running browser session: Tilefinch neither writes grants
to the Memory Stick nor restores legacy persisted grants after restart.

Ordinary top-level HTTP navigation is HTTPS-first. Tilefinch upgrades the
initial request, does not silently retry HTTP after a TLS/network failure, and
rejects a later HTTPS-to-HTTP redirect without the same explicit compatibility
grant. Literal private addresses, localhost, single-label LAN names, and
`.local` names remain available for explicitly entered local navigation. A
16-entry, least-recently-used HSTS table honors `max-age` and
`includeSubDomains` from verified HTTPS responses. The table is intentionally
session-only: it adds no Memory Stick reads or writes and is rebuilt from
responses after restart.

### Unencrypted audio

Internet radio directories commonly serve an HTTPS page whose stations
stream only over plain HTTP. Such a page's audio request (the
`TILEFINCH_DESTINATION_AUDIO` destination, used only by the native player's
page-audio route) is upgraded once like any passive media. When that upgrade
fails or finds nothing to play, the player asks instead of failing: **PLAY
UNENCRYPTED AUDIO?** with "This station is not encrypted", **X Play anyway**
and **O Back**. The question never appears for an HTTPS or potentially
trustworthy (loopback) address, an HTTP page, or a probe that already found
audio.

The answer is narrower than **Mixed HTTP (session)** and never sets it:

- It is held per top-level site in a 16-entry session table and never
  written to the Memory Stick; Tilefinch asks again after a restart.
- **Play anyway** lets only that site's audio requests use HTTP. Its
  images, video, scripts, fetches and every other destination keep the
  ordinary mixed-content rules, and another site's audio is still upgraded.
- The same shared check admits the first request and every redirect hop, so
  an HTTP redirect from that site's audio stream is followed only after a
  yes, and every hop of a request sees the answer the first hop saw. Without
  a yes, plain HTTP is never sent.
- **Back** records a no for the site; a later play shows **UNENCRYPTED AUDIO
  BLOCKED** without a Retry and does not ask again this session.
- **Page tools → Site information → Permissions & controls → Unencrypted
  audio** shows and changes the answer (Ask, Allow, Block), and **Reset
  permissions** returns it to Ask.

The station's response is still admitted by the page's CSP `media-src`,
private-network protection, content blocking and cookie policy, and its
bytes are only ever decoded as MPEG audio in a bounded ring.

## Local network protection

Page-originated traffic from a public origin enables Private Network Access
protection. Both the socket-open callback and libcurl's pre-transfer peer
callback reject loopback, IPv4 RFC1918/link-local, carrier-grade NAT
(100.64/10), benchmark (198.18/15), multicast (224/4) and reserved (240/4,
including the 255.255.255.255 broadcast) address space, IPv6 loopback,
unique-local/link-local, unspecified, and mapped-private peers. The check runs
against every resolved redirect hop and reused connection, so changing DNS
answers cannot bypass it. Such requests bypass ambient proxies because a
proxy-resolved peer cannot be verified locally. Explicit top-level LAN
navigation and pages already identified by a local URL may use that address
space. This is a fail-closed address-space boundary, not full Fetch PNA
preflight support.

A numeric IPv4 host in any spelling is classified only by the address it
denotes: a public one is upgraded and protected like any public site, and a
numeric host that is no valid address is never treated as local. IPv6
literals are likewise local only when the address is private.

## Canvas and image pixels

Decoded images retain the origin of their final authorized response.
Drawing a cross-origin image, a canvas that already contains one, an
`ImageBitmap` made from either, or painting with a pattern made from any of
them, permanently taints the destination canvas; as in HTML, resetting its
dimensions clears the bitmap but not the taint, and creating such a pattern
taints nothing until it paints. `getImageData()`, `toDataURL()`, `toBlob()`
and WebGL `texImage2D()` of a tainted canvas or a cross-origin image then
throw `SecurityError`, so credentialed no-CORS image pixels cannot become a
cross-origin read channel.

The taint and the unclean pixels are native state, never page state:

- When a canvas is tainted, its pixel store moves out of the JavaScript heap
  into a native store (copied once, charged to the same QuickJS heap limit,
  freed when the canvas is discarded or the page closes). An unclean
  `ImageBitmap` has a native store too.
- Every drawing operation on a tainted canvas, and every draw of an unclean
  source, runs natively, naming pixels by handle. No cross-origin pixel ever
  exists in a JavaScript value, so page script that replaces builtins before
  the bootstrap runs can see none.
- The page-callable image-source, snapshot and `readPixels` bridges return no
  pixels for a cross-origin image or a tainted canvas.
- A realm can taint at most 64 canvases. Drawing an unclean source into a
  65th, or into a canvas whose store cannot be allocated, is skipped and
  leaves that canvas clean.

The PSP GE texture cache is additionally keyed by a native process-issued
realm epoch and canvas handle, and switching the shared WebGL EDRAM surface to
a different canvas advances the global EDRAM content epoch
(`psp_display_advance_edram_content_epoch()`), invalidating all other realms'
cached EDRAM surfaces in O(1). A fresh realm cannot reuse EDRAM pixels merely
by repeating page-controlled texture identifiers, generations, or dimensions;
entering the aliased video EDRAM layout invalidates the cache as well. WebGL
GE sync points are bounded to 50 ms with a stall latch so malformed or heavy
command lists cannot wedge the main thread indefinitely.

## Client hints and user activation

Live low- and high-entropy client hints are sent only to potentially
trustworthy HTTP(S) targets: HTTPS, loopback HTTP, and localhost HTTP. A
`Critical-CH` retry is permitted only when the same final response contains a
well-formed `Accept-CH` list accepting every requested, supported token. The
retry remains same-origin, is bounded to one attempt, and cannot inherit a
request from an untrustworthy redirect hop.

Page fullscreen, native media autoplay (`play()` for network or non-local
sources), and game-audio resume are admitted only while the native input
dispatcher is executing a trusted top-level activation. JavaScript cannot
manufacture that transient fact, and navigation, suspend, page hide,
native-media entry, or node retirement returns the affected native
presentation resource to the browser. Entering gamepad capture requires an
explicit `navigator.tilefinch.requestPageControls()` call rather than plain
`requestFullscreen()`. PSP Web Audio (`AudioContext`) caps process-wide
hardware channels at two, quarantines abandoned DMA slots if firmware channel
release fails, and suspends main and child-frame audio together on hide,
suspend, or native-media handoff.

## Captive-portal sign-in

Association and an APCTL address prove that the PSP joined Wi-Fi; they do not
prove that the network permits Internet traffic. Tilefinch therefore exposes
an on-demand **Help & diagnostics → Check Wi-Fi sign-in** operation. It makes
one credential-free, cookie-free HTTP request to
`http://connectivitycheck.gstatic.com/generate_204`. An empty 204 means the
Internet path is available. A bounded redirect, status 511, or unexpected
bounded response body is treated as a portal interception. Tilefinch does not
run this probe after every association. A TLS hostname redirect or two
consecutive navigation failures with no HTTP response can offer the same
operation; the user still has to press Cross before the probe is sent.

The detected page opens in a temporary tab and a temporary session context:

- the ordinary cookie jar, local/session storage, HSTS state, HTTP cache,
  provider cache, content blocker, and compatibility grants are unavailable;
- portal cookies and storage are budget-owned and destroyed rather than
  persisted when the flow closes;
- certificate and hostname verification, CSP, request authority, response
  bounds, and explicit redirect processing remain enabled;
- mixed HTTP and private-address access are relaxed only for the detected
  origin and at most three additional origins reached by an authored
  top-level navigation or accepted redirect;
- media, updates, optional-component installs, offline saves, screenshots,
  tab switching, and access to the ordinary library/history are refused;
- each page is limited to 512 KiB and a 20-second navigation deadline, the
  ordinary eight-hop redirect bound still applies, and the interactive portal
  context expires after five minutes.

After a submitted portal navigation, Tilefinch repeats the cookie-free probe.
Success first retires the portal document and script runtime, then destroys
the temporary authority and retries the previous page; the portal can never
run against the restored ordinary cookie and storage tables. Failure leaves
the portal open for correction. Circle cancels and returns to the prior tab,
and navigating to the native Home screen tears down any active captive-portal
session before switching views.
HTTPS is never disabled to make a portal work. Networks that require
unsupported identity providers, WebAuthn, modern CAPTCHA, or an oversized
application bundle may still be unusable.

RFC 8908 and RFC 8910 define an authenticated captive-portal API and network
advertisement. The PSP networking APIs used here do not expose the DHCP/RA
advertisement, so Tilefinch uses the traditional, user-initiated HTTP probe
instead of guessing or weakening TLS after association.

## Cookie policy

The browser session stores a bounded number of budget-owned cookies. Contextual
read and write APIs apply credential policy, host/domain and path matching,
expiry, `Secure`, `HttpOnly`, `SameSite` Default/Lax/Strict/None,
`Partitioned`, and the `__Secure-` and `__Host-` prefix requirements.
`SameSite=None` and partitioned cookies require `Secure`; insecure origins
cannot set Secure cookies. Script access excludes HttpOnly values. Cookie names
and serialized fields reject control, non-ASCII, and invalid token bytes.

The jar's table grows from the page budget as cookies arrive. It holds at most
1,024 cookies overall, 180 for one exact domain, and 128 KiB of values.
Insertion over the domain limit evicts that domain's oldest cookie; over
either of the others it evicts the oldest cookie of the site (registrable
domain) that holds the most, so one site cannot push out every other site's
cookies, even by spreading them over subdomains. Eviction keeps the overwrite
rules: script cannot retire an HttpOnly cookie and an insecure origin cannot
retire a Secure one. A cookie is refused only when what those rules let it
retire would not make room. Paths of 320 through 2,047 bytes share an
allowance of 8 KiB beside the value quota.

A page request's Cookie field is bounded by `BROWSER_COOKIE_HEADER_LIMIT`
(16,384 bytes with its terminator) and takes the memory it needs; the YouTube
provider's own requests use a fixed buffer of
`BROWSER_COOKIE_HEADER_CAPACITY` (4,096 bytes). When the matching cookies would not fit, the
lowest-priority ones are left out instead of the request going without
cookies: a signed-in site's registered credential cookies are kept first
(the YouTube provider registers Google's account cookies), then cookies
marked `HttpOnly` or `__Host-`/`__Secure-`, then the rest, each rank in
Cookie-header order. A cookie whose `name=value` alone cannot fit is never
sent, and a saved YouTube login holding one is refused at load.

Unpartitioned cookies from an embedded cross-site response are neither stored
nor sent by default, including ordinary `SameSite=None` cookies. `Partitioned`
cookies remain available under their top-level-site partition. A separate
bounded 16-site compatibility table, set under **Permissions & controls →
Third-party cookies** and saved with the profile, may permit ordinary
third-party cookies for a selected top-level site. Top-level cross-site
navigation is first-party and continues to use the normal SameSite rules.
SameSite compares the requesting document as well as the top level with the
target: a request from a cross-site frame to the top-level site sends that
site's `SameSite=None` cookies but not its `Lax` or `Strict` ones.

Live fetches do not enable libcurl's cookie engine. When a request supplies a
browser session and immutable request context, the transport takes a bounded
cookie-only snapshot, derives the Cookie field independently for every
explicit redirect URL/method, and applies intermediate Set-Cookie fields to
that private overlay. This preserves host/path ordering, SameSite,
Partitioned, and credential policy while leaving the caller's session
unchanged until it accepts the completed `FetchResult`. Callers without a
session may send their bounded literal Cookie field on the initial hop only;
redirects then fail closed without cookies.

Cookie Domain admission, SameSite comparison, and partition keys share one
bundled Public Suffix List snapshot. Its immutable ASCII/punycode DAFSA is
linked into the image, uses no heap, and includes both ICANN and PRIVATE
rules. Parent-domain cookies are accepted only when the request host
domain-matches the attribute and the attribute is not a public suffix. Invalid
or unclassifiable parent scopes fail closed. An attribute exactly matching a
public-suffix request host is retained as host-only, as required by RFC 6265;
`__Host-*` still rejects the presence of any Domain attribute. The snapshot
source, hash, size, licenses, and deterministic refresh command are recorded
in `third_party/public_suffix/README.md`; updating it is security
maintenance, not an acceptance-site compatibility tweak.

Site identity is scheme plus registrable domain and deliberately excludes the
port. IP literals, single-label hosts, and public suffixes without a
registrable label retain their canonical host.

The host transport exposes at most `FETCH_RESPONSE_COOKIE_CAPACITY` (128)
`Set-Cookie` fields in one bounded redirect transaction, counted over all of
its hops rather than per response, and each serialized field must fit its
4,095-byte storage ceiling. Cookie values and their response-URL attributions
are allocated from the shared budget only when received; `FetchResult`
retains only the fixed pointer inventory, avoiding a large worst-case payload
in every result and scheduler/stack frame. The PSP worker also bounds one
response's captured cookie text to a fixed 16 KiB pool. Overflow is handled
by hop:

- A final response over the 128-field inventory or that pool is accepted
  with the bounded prefix, and the cookie set is marked truncated so capture
  and replay preserve the same outcome. A deliberately single-hop 3xx is a
  final response.
- The same overflow on a followed redirect hop fails closed: a partial
  intermediate set could otherwise hide a deletion before the next request.
- An oversized individual field or a cookie-allocation failure is fatal on
  every hop rather than exposing partially interpreted security attributes.

This is deliberately stricter than a desktop browser.

### Showing a site's host

Wherever the chrome names a page's site (the address bar, Wi-Fi sign-in bar,
Site information, Permissions & controls, the tab list, Home, Site data &
storage, the storage and large-app offers, page dialogs, the microphone
prompt, file downloads and an audio stream's source), a host that does not
fit gives way at its start with a leading "...", by whole labels down to the
registrable domain and only then by characters, so the end of the host, which
names its owner, is always on screen. Saved addresses (the address keyboard's
bookmark and history suggestions and the Collections rows) keep the same
rule: when an `http(s)` address is too long, its path gives way at its end
while the whole host and an ellipsis fit, and otherwise the host is shown
alone, shortened from its start.

## Content blocking

Content blocking is a compatibility and performance feature, not a security
boundary. It runs before initial transport and every redirect, but an allowed
page can use an unlisted origin, inline content, first-party endpoints, or any
filter syntax outside Tilefinch's documented subset. Top-level navigations are
never blocked. Custom rules and per-site exceptions are user-controlled data
on the Memory Stick; list replacement validates all bounds before changing the
active policy. The browser does not download filter updates automatically.

## Memory Stick site data

Files on the Memory Stick are unencrypted, and the PSP has no protected
device secret with which to authenticate them. Their checksums detect damage,
not deliberate tampering. Treat everything below as readable, and replaceable,
by anyone who holds the stick; disable or clear persistent site data, and turn
**TLS ticket saving** off, when that physical attacker is in scope.
[STORAGE.md](STORAGE.md) is the home for the file layout, and
[PRIVACY.md](PRIVACY.md) explains these choices to PSP owners.

The optional HTTP cache and `localStorage` persistence settings are off by
default, and a disabled category is not read during boot. Their separately
bounded files hold cached page content and local-storage values. Imports
treat the files as untrusted: lengths, record counts, normalized HTTP(S)
cache keys and origins, response metadata, aggregate bytes, and a
whole-payload checksum are checked before transactional replacement of live
state. A person who can rewrite the Memory Stick can therefore replace cached
same-origin content or local-storage values. Imported response bodies are
always stale until HTTP revalidation. Primary and backup generations are
category-specific, so a cache-only load never commits storage and a
local-storage-only load never commits cache data.

The cookie jar is never written to the Memory Stick. The one exception is the
opt-in saved video login, which holds only the provider's secure cookies
([STORAGE.md](STORAGE.md#saved-video-login-opt-in)); anyone holding the card
may be able to use that session. The **Site data & storage** panel provides
independent clear actions for cache, cookies, local storage, and session
storage.

Site storage reaches the Memory Stick only after the user accepts the offer
for that site (or chooses **Memory Stick** for it); until then it is RAM-only.
Its files in `data/site-storage/` are keyed by a 128-bit SHA-256 origin digest
(`p-<32hex>`, with one-time migration from legacy 64-bit FNV filenames) and
carry damage-detecting checksums plus the origin in the header, so a file is
never loaded for a different site. Both site storage and compiled script packs
enforce a 1 MiB Memory Stick free-space reserve before writing. A
stick site's `sessionStorage` values are in its file too, and stay readable on
the card until the site's next load compacts them away, but are never
reloaded at a later boot. A this-session file is deleted at exit, or at the
next boot after a crash. The origin comes from the document URL, as for all
page-writable state; a captive-portal sign-in gets an empty RAM-only store and
cannot trigger an offer.

The browser preference profile uses the same primary/backup generation model.
Each accepted generation must end in an exact byte-count and checksum footer;
a newline-aligned prefix is incomplete, so a torn primary falls back to its
backup instead of accepting enabled defaults for omitted late policy records.

Optional tab hibernation is also off by default. Its single bounded session
file contains URL/title history plus scroll and focus facts. It uses a
versioned envelope, exact length checks, and a checksum before replacing
resident state. Tilefinch never reads a stale hibernation file during boot.
Successful wake, disabling the option, and controlled exit remove it; abrupt
power loss may leave it until the next hibernation replaces it or the user
deletes it.

By default the owned PSP transport also saves TLS session-resumption state
across launches, bounded and cleared with the HTTP caches; **TLS ticket
saving** turns the cross-boot store off without disabling live reuse
([PSP_TRANSPORT.md](engineering/PSP_TRANSPORT.md#connection-and-session-reuse)).
That file holds resumption secrets, and a resumed TLS 1.2 handshake verifies
no certificate and makes no fresh key exchange. Anyone who can read the card
can therefore decrypt captured TLS 1.2 connections that used a saved session,
and anyone who can rewrite it can plant a session that resumes without a
certificate check.

## HTTP trace handling

New captures use HTTP trace format v13. The replay reader stays compatible
with v1–v12 for document and generic-fetch fixtures, but fails closed wherever
an older record cannot prove what a newer rule depends on. A record of each
version binds what the earlier versions bind, plus:

- **v6** fail-closed matching: the canonical fragmentless URL and method,
  request body length and fingerprint, every non-secret transport-shaping
  field, credential mode and immutable request context, and response body
  length and fingerprint. It also attributes each `Set-Cookie` field to the
  eligible response hop that supplied it and declares whether cookie values
  are redacted or raw.
- **v7**: the requested Critical-CH token set and its accepting origin, so
  replay cannot silently widen high-entropy hint disclosure.
- **v8**: redirect-origin taint, CORS enforcement, same-origin redirect
  policy, and whether a conditional request carries already-validated cached
  CORS provenance. Older traces cannot prove that a same-origin final URL did
  not pass through another origin, so pre-v8 CORS records without explicit
  taint are rejected rather than treated as safe.
- **v9**: the exact normalized logical request URL and the response's
  dedicated bounded `Referrer-Policy` metadata; same-wire requests with
  different fragments fail closed. Because v8 and older records contain only
  the fragmentless wire identity, they may replay only when the current
  normalized logical request has no fragment.
- **v10**: the response-security-header truncation bit, which replay
  reconstructs before CORS or typed-resource admission. Typed script,
  stylesheet, image, and font records older than v10 cannot prove that a
  security-relevant response header was not dropped, so they fail closed.
- **v11**: the once-parsed typed security-header classification (present,
  valid, malformed, duplicate, or truncated, per field), so replay feeds
  consumers the same typed metadata live responses produce instead of
  re-deriving it from raw header text.
- **v12**: the bit that marks a response's `Set-Cookie` set as truncated, so
  replay keeps the bounded prefix and the truncation outcome the live
  response had.
- **v13**: the request's cache mode; a record older than v13 replays only for
  a request with the default cache mode.

The transport-shaping match includes the selected diagnostic browser profile;
a capture made with Mobile Safari diagnostics cannot replay as the ordinary
PSP profile even when the caller supplied an identical `User-Agent`. Required
current-format fields, counts, and numbered entries are parsed strictly and
without duplicates, and the response body is verified on the same open file
descriptor before any consumer callback or deferred handoff.

Captured response `Set-Cookie` values are redacted by default. The trace keeps
cookie names, attributes, and value byte lengths so replay still exercises
policy and request shape without retaining live session secrets. The trace
format records whether values are `redacted` or `raw`. The fixed redacted seed
format supports inline cookie paths only. If a live jar contains an
exceptional long-path cookie, capture fails before publishing an authority
file rather than truncating it into a non-replayable or differently scoped
seed.

Raw values are captured only when the environment variable is exactly
`TILEFINCH_TRACE_RAW_COOKIES=1`. A raw trace is a session secret: use it only in an
isolated, access-controlled diagnostic and never commit or share it. Request
traces store cookie byte counts and selected state indicators rather than the
request Cookie header itself. Extra application headers are represented by
lowercased names and value byte lengths; raw values such as bearer tokens are
not retained. Consequently a trace proves matching request shape, not exact
authentication-secret equality.

## Page resource and embedding policy

Every page-originated fetch carries one immutable request context containing
the document's final response URL, origin, content-blocking policy, mixed-
content policy, and parsed Content Security Policy. The fetch scheduler copies
that context at admission and revalidates it before transport and after every
redirect. Script, stylesheet and `@import`, image, font, frame, Fetch/XHR/SSE,
form, and base-URL entry points therefore cannot bypass policy by reaching a
lower-level transport helper directly. Browser-owned update and provider
requests use separate privileged paths and never inherit page authority.
Child runtimes receive the top-level document URL at creation and reuse it for
fetch, XHR, classic-script, and module request/cookie/cache contexts rather
than substituting their frame URL.

### CORS

A cross-origin `fetch()` in `no-cors` mode is admitted only when it is a
CORS-simple request (GET, HEAD or POST, CORS-safelisted headers and content
type); one that would need a preflight under CORS, including any other
method, is a network error rather than being sent unannounced. Its completion
is filtered to an opaque response (status 0, empty URL, no headers or body)
before page script sees it, so it can send what an image or form could, and
read nothing. Redirects to another origin fail closed, and since the body is
discarded, one larger than 64 KiB is a network error rather than a full
response reservation.

A cross-origin CORS request that is not CORS-simple sends its `OPTIONS`
preflight first, through the same request preparation and the realm's fetch
scheduler, and is sent only if the preflight allows its method, header names,
origin and credentials mode. The browser thread never waits on the network for
an asynchronous `fetch()` or XHR preflight; the request waits in the page's
queue until a preflight is decided, and requests queued behind it are not
held. A synchronous XHR waits at cooperation points, where the frontend keeps
drawing and can cancel it, and runs on the realm's scheduler, never as a
transfer inside the script call. It fails at once while the page's network is
held for the native player, and after a 2 s wait when the realm's response
memory is still full.

Each realm keeps up to four preflight grants, each for one exact request
shape (credentials mode, method, origin, sorted header names and URL), for
the response's `Access-Control-Max-Age`: 5 seconds when absent, at most 10
minutes, and only the request that asked when it is 0. A refusal is never
reused.

### Content Security Policy

The bounded CSP subset intersects up to four response-header policies, and
up to seven once `<meta>` policies join them, and supports `default-src`,
`script-src`, `style-src`, `img-src`, `media-src`, `font-src`, `connect-src`,
`frame-src`, `object-src`, `base-uri`, `form-action`, and `frame-ancestors`,
plus `worker-src` with the standard fallback to `script-src` and then
`default-src`, and the `script-src-elem`, `script-src-attr`, `style-src-elem`
and `style-src-attr` refinements of `script-src` and `style-src`. It
recognizes `'none'`, `'self'`, wildcard, scheme, bounded host/port/path
sources, `data:` and `blob:` where the selected directive permits them, plus
script/style nonces, SHA-256 hashes and `'strict-dynamic'`. A nonce or hash
source makes `'unsafe-inline'` ineffective for that directive. Authored inline
style attributes and `on*` event-handler attributes are gated; CSSOM
`element.style` mutation and programmatic event listeners remain allowed,
matching the browser distinction between inline content and an API
operation. Permitted event-handler attributes are compiled lazily through a
bounded host path that accepts only the attribute body. It does not reopen
page access to `eval` or the Function constructor.

Security-header truncation, policy overflow, or an invalid bounded policy fails
the affected navigation closed rather than applying a partial policy.

A `<meta http-equiv="Content-Security-Policy">` in the document's head (a
connected descendant of `document.head`, as in Chrome) adds its policies to
the header's, and every policy must allow:

- It is enforced only: `Content-Security-Policy-Report-Only` in a meta is
  ignored, and `frame-ancestors` is dropped from a meta policy (`report-uri`
  and `sandbox` are not implemented at all).
- It applies from its insertion. The streaming parser adopts it before the
  next token, and a script that inserts one into the head adopts it before
  the insertion returns, so a script, stylesheet, image, frame, worker,
  `fetch()` or WebSocket admitted after that point is checked against it and
  an earlier script is not. The realm turns `eval` and the Function
  constructor off when a later meta policy refuses them, and inline event
  handlers compiled afterwards consult the updated policy.
- Removing the element does not remove the policy, a policy identical to an
  earlier meta one is not stored again, and a policy that does not fit the
  bounded table makes the document fail closed.
- The speculative preload scanner stops at a meta policy instead of fetching
  past it. A script or module preload made before a meta policy is not used
  by a later script or import, which fetches the URL itself; a redirected
  module preload is not kept in the HTTP cache, whose hits skip the
  redirect-time checks.
- A document parsed whole before any of its scripts run (a fetched child
  frame, a document committed from memory) adopts all of its head's meta
  policies before its first script; a site adapter's static page adopts
  none.
- Checks that run later than Chrome's fetch also see a policy for content
  before it: an image the page loads lazily, or an inline style that a
  stylesheet rebuild re-checks, is judged by the policy in force at that
  time, which can only refuse more.

A declarative refresh (`<meta http-equiv=refresh>` or the `Refresh` header)
is a top-level navigation from the document, built like a page-script
navigation: the document is the referrer, it never carries user activation,
and its request goes through the same top-level request policy. Only HTTP(S)
targets are followed; `javascript:`, `data:`, `file:`, `about:` and every other
scheme are refused. A refresh declared inside a child frame, sandboxed or not,
is ignored, so frames cannot navigate the top-level page this way, and the
refresh loop guard (`NAVIGATION_REFRESH_CHAIN_LIMIT`) stops a document that
keeps refreshing without user input. See
[Declarative refresh](engineering/PAGE_NAVIGATIONS.md#declarative-refresh).

### Dynamic code and workers

Page-originated `eval`, indirect eval, and the Function/AsyncFunction/
GeneratorFunction constructors are disabled unless every applicable enforced
`script-src`/`default-src` policy contains `'unsafe-eval'`. The gate is inside
the pinned QuickJS interpreter rather than a replaceable JavaScript wrapper.
Each frame realm holds its own decision: `eval` and `Function` reached
through a frame's `contentWindow` follow that frame's document policy, not
the calling page's, in both directions. A new frame realm starts with its
parent's decision, as `about:blank` and `srcdoc` documents inherit the
parent's policy, and committing a fetched document replaces it natively.
Trusted bootstrap code runs before the gate is adopted; its temporary native
worker compiler is captured in a private closure and removed from the page
global before author script. Blob workers are then admitted by `worker-src`
and compiled only through that retained host path, so they do not reopen a
general dynamic-compilation primitive.

Each dedicated worker, Blob workers included, runs in its own QuickJS context
with its own global object and JavaScript intrinsics, inside the page's charged
runtime and on the browser thread; platform names the worker does not define
fall back, read-only, to the owner's implementations (see
[Dedicated workers](engineering/JS_RUNTIME.md#dedicated-workers)).
Direct Window and Document bindings are not visible to it. Treat worker code
as same-author-origin page code, not as a privilege or origin-isolation
boundary. The public constructor is backed by a first-use bootstrap. Its native
compiler entry point is installed only for trusted module evaluation, captured
by that module, and deleted before author execution resumes, and the bounded
Blob lookup and clone helpers are hardened against replacement during eager
bootstrap.

Native scheduler/document callbacks are captured in a fixed retained registry
after bootstrap hardening and before author script runs. Native code calls
those retained functions directly; it does not repeatedly resolve writable or
enumerable page-global names. Browser bootstrap modules capture primordial
methods and constructors (`Safe*` helpers) before author script runs so
prototype-pollution attacks on `Object.prototype`, `Array.prototype`,
`Map.prototype`, `Set.prototype`, `Promise.prototype`, `RegExp.prototype`, or
`Symbol` cannot hijack internal state or bridge calls. Two source checks
(`tilefinch-bootstrap-hardening-contracts`, `tilefinch-js-bridge-contracts`)
and a test that replaces most of these built-ins with hostile versions
(`tilefinch-poisoned-primordials-tests`) hold this boundary. Author code may
shadow a compatibility name without replacing the browser's delivery,
mutation, frame-lifecycle, timing, or document-state callback. This reduces
both lookup work and the authority of the shared JavaScript realm, but it is
not process isolation.

Users can also disable author JavaScript globally or for the current site.
The per-site deny list is bounded to 16 sites and is consulted before a page
runtime is admitted; changing either control cancels an in-flight navigation
and reloads under the new policy. These controls are an availability and
compatibility escape hatch for problematic pages, not an origin-isolation
boundary and not a substitute for CSP.

### Subresource Integrity and resource grants

External classic/module scripts, parser-inserted or script-inserted, and
linked stylesheets enforce bounded Subresource Integrity metadata with
SHA-256, SHA-384, and SHA-512. A script-inserted script keeps the
`integrity` value it had when it was prepared; SRI and the CSP integrity
grant both use that value, and a script-inserted classic script with
`crossorigin` is a CORS request, as a parser-inserted one is. The
strongest recognized algorithm wins and any matching digest at that strength
admits the response. Malformed recognized metadata and metadata beyond the
2,048-byte/32-token limits fail closed. Cross-origin integrity requires an
explicit `crossorigin` attribute and a successful CORS response; those
responses bypass caches that cannot retain CORS provenance. A script's `data:`
URL counts as same-origin and is checked in the same way. Integrity failure
dispatches the resource error path and the bytes are never compiled or added
to the cascade.

Every admitted external script, stylesheet, and image response also produces a
compact native resource grant from the immutable request context and the final
response. The grant records request mode, credentials mode, destination,
opaque-origin state, final same-origin/same-site classification, MIME decision,
and Cross-Origin-Resource-Policy decision. Classic scripts require an
admissible response under their no-CORS context; modules additionally require
CORS and a JavaScript MIME type. `X-Content-Type-Options: nosniff` rejects
classic script and stylesheet responses with an incompatible MIME type, and
`Cross-Origin-Resource-Policy` `same-origin`/`same-site` is enforced against the
final response URL. Duplicate, oversized, unknown, or truncated policy fields
fail closed. A 304 may reuse cached representation bytes, but it rebuilds the
typed grant from the cached normalized grant plus the 304 metadata; restrictive
CORP, `nosniff`, malformed, or truncated revalidation metadata can revoke use.

The in-memory cache retains that grant with its response and matches it only
under the same top-level partition and requesting principal. Multiple
authorized representations of the same URL may coexist; a generic cache
lookup cannot consume them. Stylesheet and image consumers perform the same
grant match on reuse, including after a redirect; a unique opaque initiator
cannot be represented by the bounded serialized principal and therefore
receives no shared cache hit. Module entries additionally retain the
immutable top-level site partition; opaque-origin modules are not placed in
the shared module cache because the serialized `null` origin is not a
principal. The v1 persistent-session format does not contain the complete
grant, so resource-authorized entries remain memory-only rather than being
serialized as weaker generic entries. Save/load tests pin that fail-closed
boundary. Fonts and other generic consumers are not covered by this claim.

### Compiled bytecode

Compiled bytecode lives in two RAM-only session tables, one for modules and
one for classic external scripts, under the same partition rules:

- An entry is keyed by the top-level site, the compile name, the request
  (classic) or response (module) URL, and the SHA-256 of the exact bytes
  compiled. The bytes are not retained, so a non-cryptographic hash would let
  a colliding body run another body's code after SRI admitted it.
- It is consulted only after the fetch, CSP, SRI, CORS and MIME checks have
  admitted those bytes, and only ever replaces compiling them, never a
  request.
- Opaque-origin realms and captive sign-ins neither read nor write it.
  Partitions never share an entry, so whether a script compiled is not
  observable across top-level sites.
- A response whose `Cache-Control` carries `no-store` is compiled and run,
  but its bytecode is not kept, whether it is a classic script, a module root
  or an imported module. Bytecode outlives its HTTP response entry, and
  QuickJS bytecode retains function source text (always for classic scripts;
  for modules under 8 KiB, whose text is kept for
  `Function.prototype.toString()`), so keeping it would retain the response
  no-store asked the browser not to keep.

The opt-in **Keep compiled scripts** tier (off by default) writes those same
records to the Memory Stick and reads them back on a later launch, under the
same keys. A pack is named by its top-level site's partition with the rest of
the key, and a record is used only for byte-identical source after the same
admission. Nothing is written during a captive sign-in, while site data is
blocked, or for a no-store response (which never enters the tables). The card
is treated as the browser's own storage, as trusted as the program installed
on it; a CRC-32 per file catches torn or damaged files, not a deliberate
forgery by someone who can already rewrite the EBOOT. Clearing the HTTP
caches, turning the option off or **Clear compiled scripts** removes every
pack, and a site's **Clear data for this site** removes the packs of that
top-level site along with its RAM records. Host builds refuse a device path
for the tier, so no test or lab run can write the card. Pack layout is in
[STORAGE.md](STORAGE.md#keep-compiled-scripts-persistent-tier-off-by-default).
Installed offline apps carry their own source-bound classic bytecode,
restored with the app's responses.

### WebSockets and direct multiplayer

Page WebSockets cross the same immutable request-authority boundary before the
worker sees a URL. CSP `connect-src`, HTTPS-to-plaintext mixed-content policy,
Private Network Access, cookies, Origin, and TLS verification remain native
decisions. `connect-src` matches a socket by its scheme pair: `ws://host` and
`ws:` cover `ws` and `wss`, `wss://host` and `wss:` cover `wss`, an `http`
source covers both and an `https` source covers `wss`, as CSP3 does for the
http(s) URL a socket is fetched as. A `ws`/`wss` source never admits an
ordinary `fetch`. Redirects are refused. Two sockets, 64 KiB messages, a 64 KiB
outbound queue, and one pending receive event per socket bound both memory and
producer pressure; oversize input closes the connection instead of growing a
page-controlled buffer. Detachment discards pending delivery only after the
transport has been canceled, so a late worker event cannot enter a newer
document realm.

Direct game multiplayer is narrower than a page socket. Only a top-level
installed offline app launched from the library may open the single process-wide
channel, only during a trusted user activation, and only after an explicit
native user confirmation dialog approves waking Wi-Fi/STUN/UDP. Pages never
receive a UDP descriptor or choose an arbitrary hostname: native code owns one
fixed game-scoped protocol, rejects private, loopback, link-local, multicast,
and broadcast IPv4 addresses in remote invite codes (`fetch_private_ipv4`),
validates every header and exact payload length through a bounds-checked
binary reader (`TfCursor`), and caps messages at 512 bytes. LAN
advertisements are only candidates; a host must approve the reported peer
before a nonce-, endpoint-, and cookie-bound session can deliver page data.
Navigation cancels the channel before the old realm is retired.

Starting Internet multiplayer discloses the user's public IPv4 endpoint to the
configured STUN service and, through a numeric invite, to the intended peer.
STUN receives no game payload. The direct datagrams are not end-to-end
encrypted or suitable for secrets, and invitation checksums are typo detection
rather than authentication. The feature deliberately provides no relay,
Internet directory, account identity, background listener, or ordinary-page
escape hatch; see [Direct multiplayer](MULTIPLAYER.md).

### Frames and cross-context messages

Framed responses are checked before their DOM or JavaScript runtime is created.
`frame-ancestors` takes precedence over `X-Frame-Options`; otherwise `DENY` and
`SAMEORIGIN` are enforced, and an empty or any other value (`ALLOW-FROM`
included) refuses the frame. A nested frame is checked against every ancestor
up to the top-level page. Top-level documents ignore ancestor policy. This is
not a claim of full nested browsing-context isolation.

An iframe `sandbox` attribute starts from the deny-all state. The bounded token
parser recognizes `allow-scripts`, `allow-same-origin`, `allow-forms`,
`allow-popups`, `allow-top-navigation`,
`allow-top-navigation-by-user-activation`, and `allow-modals`; over-limit
input remains deny-all. Scripts are not given a child runtime without
`allow-scripts`, and a frame without `allow-same-origin` receives a unique
opaque origin exposed as `"null"`. A document the page makes itself keeps to
the same rules: `srcdoc`, `blob:` and written documents have the embedding
document's origin unless the sandbox takes it, a `data:` document always has
an opaque one, and all of them run under a copy of the embedding document's
content security policy with their own `<meta>` policies added. `frame-src`
decides about `data:` and `blob:` addresses. A frame inside a sandboxed
document has no permission that document lacks. A frame's own links, forms and
`location` load in the frame, requested as its document's (with an opaque
initiator if its origin is opaque); a form needs `allow-forms` and the
document's `form-action`, and the holder's `frame-src` decides about the
address. Auxiliary windows and child-driven top navigation are not implemented
for child contexts, so their allow tokens cannot grant an absent capability. Changing a fetched frame's URL or sandbox
policy retires its old runtime before constructing the replacement.

Cross-context messages are capped at 16 queued records and 64 KiB of JSON each.
`targetOrigin` is either `*` or one canonical HTTP(S) origin; opaque targets can
therefore be addressed only with `*`. Source origin and source/target lifecycle
generations are captured at enqueue, so redirects, detachment, or DOM-handle
reuse cannot relabel or redirect an older message. Cross-origin WindowProxy
objects expose only the small messaging/lifecycle surface rather than falling
through to page globals. Tilefinch does not create auxiliary browsing contexts:
a `window.open()` that asks for a new window returns `null`, and every top/child
`opener` is immutable `null`. With the name of a frame of the page it loads the
address in that frame and returns the frame's WindowProxy; with `_self` it
navigates the document itself.
An opt-in desktop host can receive an HTTP(S) address requested during a
top-level user activation. Qt opens it in a separate, transient context
without sharing the source window's profile. This consumes the activation
but leaves the popunder guard armed.

### Popunder navigations

With a single view, the "popunder" pattern would otherwise
replace the page the user asked for: a page answers a press by opening the
content in a new window and sending its own (opener) document to another site,
usually an ad server, often after a short timer. A desktop browser shows the
new window in front and the opener's navigation behind it; on Tilefinch's
single view only the opener's navigation would be visible.

The rule: when the top-level document asks `window.open()` for an HTTP(S)
document during a user activation, then for as long as that activation stays
transient (5 seconds, until the next press) a script navigation of the
document (`location` assignment, `assign()` or `replace()`) is refused when
its site (scheme and registrable domain) is none of the document's, the
requested window's, and the site of the hyperlink the user pressed.

- The pressed hyperlink is the nearest HTML `<a>` or `<area>` with an `href`
  among the pressed element and its first 63 ancestors (none past that). Its
  destination is the link's own `href`, resolved before the page's listeners
  ran, so a rewrite during the click cannot redirect it.
- When the press was on such a hyperlink, the link loads once. If the page
  did not cancel the click, the browser follows it as the click's default
  action and the refused navigation is dropped; if the page cancelled the
  click, Tilefinch follows the link in place of the refused navigation.
  Otherwise the page stays.
- Unaffected: same-site navigations (including a first-party redirect path),
  a fallback to the popup's own site when no window opened, a blank window
  the page meant to fill itself, form submissions, the browser's own handling
  of the pressed element, frames, and navigations without a preceding
  `window.open()`.

The content blocker does not see this case: its lists apply to subresources,
and top-level document navigations are never blocked by host.

### What the page policy does not cover

This is intentionally not complete CSP.
`Content-Security-Policy-Report-Only`, reporting, CSP `sandbox`, Trusted
Types, `child-src`, and COOP/COEP process isolation are not implemented. The PSP has no
process sandbox, so CSP reduces page authority inside one engine process; it
does not contain a memory-safety flaw in the engine.

## Page dialogs

`alert()`, `confirm()` and `prompt()` stop the page's script until the user
answers, and every refusal below is silent: the page gets the answer a
browser gives when it cannot show a dialog (`undefined`, `false`, `null`)
without anything appearing on screen. A dialog is refused when:

- the caller is not the top-level document's realm or a frame realm admitted
  for it. A child frame is admitted only through a chain of same-origin
  parents to the top-level document, and a sandboxed one only with
  `allow-modals`. Workers have no such globals;
- the page is hidden, which covers `visibilitychange`-to-hidden handlers.
  Tilefinch does not run `unload` or `pagehide` handlers. Desktop hosts
  opting into draft confirmation can dispatch `beforeunload` on an
  interacted-with page before departure. The host supplies the prompt
  text, never the page;
- another dialog is open;
- the user has chosen "Don't let this page show dialogs" (offered from the
  second dialog) or left the page from one. Both last for the page load and
  are never stored;
- three have been shown since the user last activated the page (a click or
  key press reaching it), or five in the last 30 seconds, activation or not;
  a loop of dialogs therefore ends after three;
- the frontend cannot show one now (another screen, HOME, suspend), which
  does not count against the page.

These limits are per page load, shared by the top-level document and the
frames admitted for it.

The dialog cannot impersonate the browser:

- The message is plain text in a box titled **Page message** with the
  requesting host ([Showing a site's host](#showing-a-sites-host)). The
  browser's own address bar stays on screen above it.
- The text is read as at most 1024 UTF-16 code units, then copied under the
  page's memory budget into at most 640 bytes and 8 lines. Malformed UTF-8
  and lone surrogates become U+FFFD. Control characters and bidi embedding,
  override, isolate, mark and invisible-operator characters are removed.
  Anything cut ends with an ellipsis.
- A `prompt()` default and answer are shown as single lines under those same
  rules and kept to at most 255 bytes of whole characters; the page receives
  them as written, with NUL and malformed text as U+FFFD.
- Buttons held when a dialog opens never answer it, and OK arms after half a
  second; Circle, Triangle and Square act at once.

A dialog left unanswered for ten minutes is dismissed. Time spent in a dialog
is not counted against the script watchdog or the navigation watchdog.

## Page microphone capture

`navigator.mediaDevices.getUserMedia({audio})` gives a page the PSP's
microphone. The threats are a page that listens without the user knowing
(in the background, from a frame, or after the user thinks it stopped), a
page that fakes or hides the browser's prompt or indicator, and a page that
tricks a button press into a grant. Every admission decision is made in C
(`src/js_media_capture.c`); the page-side module is only the API surface, and
a page calling its bridge directly meets the same checks.

- **Secure contexts only.** `navigator.mediaDevices` and `MediaStream` are
  absent from insecure documents. A request needs a potentially trustworthy,
  non-opaque origin at every level up to the top-level document, and a
  frame under an insecure parent gets `SecurityError`.
- **Frames.** The permission belongs to the top-level origin. A child frame
  may use it only through a chain of frames each delegated `microphone` by
  its parent's `allow` attribute (default allowlist `'self'`; `*`, `'src'`,
  `'self'` and exact origins admit, anything else, `'none'` included,
  refuses), at most eight deep; anything else gets `NotAllowedError` without
  a prompt. The prompt names the top-level host and indicates when a frame
  requested access (`from_frame`), so a frame cannot impersonate the top-level
  document silently. Workers have no access.
- **Hidden pages and tab switches.** A page that is not visible never prompts
  and never starts capture; hiding the page or switching, opening, or closing
  a tab stops any active capture immediately.
- **The prompt** is drawn by the browser below its own address bar, which
  stays on screen, names the requesting host as page dialogs do, and cannot
  be styled or covered by the page. It runs as a modal inside the page's
  script, as `alert()` does, and its open time is paused out of the script
  and navigation watchdogs. Buttons held when it opens never answer it, and
  the Allow rows arm after 500 ms; Block and Circle act at once. An
  unanswered prompt is dismissed after two minutes. A dismissal remembers
  nothing and gives `NotAllowedError`; the page may ask again only after a
  new user activation, and at most three dismissals per page load. One
  prompt can be open at a time; HOME and suspend dismiss it, and it is
  refused (`NotAllowedError`) while the native player or a system screen is
  up.
- **Persistence.** "Always allow" and "Block" store only the origin and the
  decision as `MIC` records in the site-permission profile, within its
  16-site limit; with no room, "Always allow" is disabled and Block is not
  stored. "Allow this time" is kept on the top-level realm and ends with the
  page load. **Reset permissions**, the per-site **Microphone** row set to
  Ask, and per-site removal forget it, and any change stops a live capture
  that is no longer granted. `navigator.permissions.query({name:
  "microphone"})` reports the current state and fires `change`.
- **The indicator** is drawn by the browser over the final composite of
  every screen (page, menus, full screen, the native player) while capture
  is live. Its state is the capture session's own flag, set when the worker
  starts and cleared only after it stops, never page state. A page can draw
  a look-alike while not capturing, but cannot remove or cover the real one.
- **Stopping.** Page tools → Stop microphone, navigation, page close, PSP
  suspend, a native media session, voice typing, the system keyboard (which
  would cover the indicator), revoking the permission and the end of the
  page load stop capture, and so does an input that fails or stalls after
  it started. Every track then gets a trusted `ended` event. Page capture
  and voice typing never run together: voice typing listens only once the
  stopped capture's worker has gone and no transfer of it may still write;
  otherwise it reports the microphone busy and does not listen.
- **Audio data.** One bounded capture worker fills a fixed ring of about
  0.84 s of 16-bit mono samples, allocated under the browser budget while
  capture is live and zeroed when it stops, with seqlock wrap-around re-read
  validation on consumption. The firmware cannot cancel a
  transfer, so the two blocks the input writes are freed only once a poll
  shows its last transfer ended; otherwise they stay allocated and the next
  capture reuses them once the input is idle. Samples reach only the page
  realm that holds a live track. Nothing is written to the Memory Stick,
  logged (the log records duration, block count and peak level only) or
  sent anywhere by the browser.
- **Web Audio.** `createMediaStreamSource()` admits a stream only while the
  track it chooses (the stream's first audio track by `id`) is a live track
  of the calling realm in the live session, checked in C. Each source
  follows that one track: the mixer feeds the source's path silence (zeros
  before any filter or analyser) while the page has set its `enabled` to
  false, and the browser stops the source when the track or the session
  ends, even while a clone keeps the microphone on. The samples go through a
  16 KiB ring inside the realm's own audio engine, which is cleared when the
  last source ends and zeroed before it is freed. An `AnalyserNode` holds
  what its sources played only in that engine. Microphone audio reaches the
  output only while headphones are connected, so a page cannot build an
  acoustic feedback loop through the PSP's own speaker.
- **Limits.** One capture session per process, at most eight live tracks per
  realm (`clone()` included); more get `AbortError`.

## Native media and visual work bounds

Native media and visual effects retain explicit work and destination bounds.
The optional decoder validates in-band H.264 geometry before worker dispatch,
again at decoded-picture publication, and at the RGB565 CSC destination; AAC
output may expose only mono or stereo planes. Fixed and sticky backdrop blur
keeps its small per-command radius/area limits and is additionally limited to
four commands per layout. Exceeding that aggregate limit removes the cosmetic
blur from the layout so it cannot disable the retained fixed-layer cache and
repeat unbounded raster work every frame.

## Reader mode is not a security boundary

Reader mode is not a sanitizer or a content-security boundary. It hides page
regions with user-origin CSS only; hidden nodes remain in the DOM, their
scripts retain the same authority, and toggling the mode off reveals them
again. Its bounded content-shape classification and DOM markers are
presentation hints, never evidence that advertising, tracking, or hostile
content was removed. Network blocking is a separate pre-transport policy
described in [CONTENT_BLOCKING.md](CONTENT_BLOCKING.md).

## Site information and per-site controls

The unified **Page tools → Site information** screen reports the committed
page's copied TLS version/issuer snapshot, bounded cookie/storage usage for
that origin, and whether its storage is in RAM or on the Memory Stick. Its
**Permissions & controls** child exposes the same scoped compatibility grants
described above, and **Site storage** opens Site data & storage on this site.
“Clear data for this site” removes applicable cookies and exact-origin
local/session storage and OPFS; “Reset permissions” removes the site's
JavaScript, blocker, Reader, third-party-cookie, and mixed-content exceptions,
its unencrypted-audio answer and its microphone decision.
Both destructive actions require confirmation. Inspection and deletion remain
available even when global site-data admission is disabled.

## Offline snapshots and downloads

Offline Reader snapshots cross a separate persistence boundary: only escaped
body text, a bounded title, and the source URL are serialized. Live DOM
objects, scripts, forms, cookies, and event state never enter the snapshot.
Explicit offline web-app installs use a different bounded format: the current
DOM serialization and up to 32 already-loaded same-origin response bodies are
stored with their resource grants or module provenance. On reopen, the page
keeps its original origin and each response must re-enter the matching typed
cache; disk storage never converts it into a generic URL-authorized response.
No cookie jar, local storage, Service Worker, or cross-origin body is included.
Provider downloads accept direct media URLs only after the provider's host
policy validates them; internal enqueue and management routes are also
source-page gated by the PSP frontend. The offline index and payloads are
untrusted Memory Stick input on the next run and are size-checked before use.
See [OFFLINE_LIBRARY.md](OFFLINE_LIBRARY.md).

## TLS transport and trust store

Every PSP build cross-builds hash-pinned curl, Mbed TLS LTS and, for
HTTP/2 builds, nghttp2. Runtime startup checks that linked provenance and
fails closed on drift. Tilefinch narrows curl to HTTP(S), disables automatic
redirects and curl cookie state, applies peer and host verification on every
easy handle, and runs curl/nghttp2 allocations inside a fixed one-MiB budget
pool. Pinned versions, sources, and offline-build details are in
[PSP_TRANSPORT.md](engineering/PSP_TRANSPORT.md).

By default the PSP trust store is a small, reviewed set of public roots rather
than the firmware's certificate database. **Settings → Privacy & security →
Custom root CAs** (off by default) replaces the whole set with the user's own
`data/custom-roots.pem` ([trust bundle](../certs/README.md)). It includes
current GTS R1-R4 and the GlobalSign R4 compatibility anchor; expired
compatibility roots are excluded. Certificate verification remains
fail-closed. The recovery hint shown to the user is selected from Mbed TLS's
verification bits: clock validity for expired/not-yet-valid certificates,
network redirection for hostname mismatch, another network or an update for an
untrusted issuer, and an update for an unsupported signature or key.

The bounded last-error snapshot records the raw verification mask, negotiated
TLS version, peer-certificate issuer when Mbed TLS still exposes it, and the
version, byte length, and SHA-256 digest of the exact in-memory CA bundle. The
digest is computed during the bundle's existing first-use read; diagnostics do
not reopen the Memory Stick file. This distinguishes an outdated staged bundle
from an alternate public chain or a certificate injected by the local network.

## Optional signed components

Optional voice and glyph data are not trusted because they came from the
project's asset repository. Voice (`TFVMv1`/TFVP format 2) and glyph
(`TFGMv1`/TFGF format 3) components have distinct signature domains, package
formats, fixed names, bounds, component IDs, and monotonic sequences. A valid
artifact from one class cannot authorize another. Glyph packs are parsed as
untrusted bounded indexes, payload blocks are read only through the cooperative
provider, and malformed or unavailable data falls back to the embedded glyphs.
Neither optional path uses PSP firmware data or creates a new executable-code
authority. A page can cause the in-page language-pack offer only by using a
script; the offer's wording comes from the compiled-in pack catalog, never
from the page, the size it asks about comes from the verified signed
manifest, and installing takes two separate presses of Cross and then the
signed glyph-component path.

## Memory safety and build hardening

The PSP has no hardware process sandbox, so the policies above are paired
with defenses in the build and the parsers:

- **Compiler hardening.** The launcher and a chosen list of source files that
  parse untrusted input (network policy, URLs, CSP, cookies, storage, updates,
  ZIP, multiplayer packets, MP4, MP3 and HLS media, and images) are built with
  stack protection, zeroed stack variables and checked libc calls. The HTML,
  CSS, page-script and web-font code is not on that list. The PSP's stack
  guard is one fixed value an attacker can learn, so the protector detects
  corruption and slows an exploit but does not stop one.
- **Checked sizes and reads.** The parsers and decoders listed in
  `tests/test_memory_math_contracts.py` may not multiply inside an allocation
  call; they use helpers that refuse an overflowing size. Update package
  tables, multiplayer packets and ZIP local headers are read through a
  bounds-checked cursor (`TfCursor`), which also avoids the PSP's
  unaligned-load faults. The ZIP central directory is read a fixed-size
  record at a time, with each offset and length checked.
- **Checked paths.** File names inside ZIP files and update packages must be
  plain relative paths: no control characters, backslash, device name, leading
  slash, `..` or overlong name. Paths in the boot file may also start with
  `ms0:/`, `ef0:/` or `host0:/`, but may not hold a second device name, `..`
  or control characters.
- **Host media.** On the desktop host, a media address must pass the
  local-network rule and may not name the reserved internal origin. The probe
  that finds its type is an ordinary fetch and checks each redirect; FFmpeg
  then opens the address with TLS verification on and follows no redirects.
- **Optional decoder add-on.** The separately built software decoder installs
  a small kernel-mode helper (`swdec-meload.prx`) that starts the PSP's second
  processor. It refuses a start, stack or argument address that is misaligned
  or outside user RAM. Official releases do not contain it.

Static checks, allocation-failure tests and fuzzers hold these rules.
[Development](DEVELOPMENT.md#psp-compiler-hardening) lists the hardened
files' build options, [Tests](DEVELOPMENT.md#sanitizers-threadsanitizer-and-the-hostile-harness)
the checks, and [the fuzzing page](../tests/fuzz/README.md) the fuzz targets.

## Explicitly incomplete areas

The engine does not provide a complete
Fetch/CORS/CSP or mixed-content policy, all-resource cache partitioning,
certificate UI, a general permission model (the microphone is the only
powerful feature a page can ask for; every other registered permission name
answers `denied`, and an unregistered name rejects with a `TypeError`), nested
browsing-context sandboxing, or origin process isolation. The implemented CSP,
SRI, and frame-policy subset is defined above. Script, stylesheet, and image
cache partitioning and typed response grants are also defined above; neither
should be inferred for other resource classes. Unsupported directives must not
be inferred from the presence of that subset.

Security-sensitive behavior keeps failing closed as any of these pieces is
added; acceptance-site compatibility is not permission to weaken these
generic rules.
