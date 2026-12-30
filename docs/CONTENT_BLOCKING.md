# Content blocking

This page is the reference for PSP owners who want to know exactly what
Tilefinch blocks, and for anyone preparing a custom list. Tilefinch provides
request blocking and conservative cosmetic hiding as performance and comfort
features. **Basic blocking and cosmetic hiding are on by default**, and each
can be changed independently under **Menu → Settings → Privacy & security**.

Tilefinch also hides common cookie-consent overlays by default. This is a
separate comfort policy: it stays active when request blocking is Off, never
clicks an acceptance button, and never creates a consent cookie. **Menu →
Page tools → Site information → Permissions & controls → Cookie notices**
switches between **Hide** and **Show** for the current site (its registrable
domain), and at most 16 Show exceptions are kept.

## Modes

- **Off** performs no request matching and disables cosmetic hiding.
- **Basic** matches the host suffixes [listed below](#built-in-basic-rules),
  only for third-party subresources: advertising, auction and ad-verification
  hosts, and hosts of tag managers, A/B testing clients, and analytics,
  session-replay and error-reporting scripts. **Menu → Settings → Privacy &
  security → Paywall scripts → Block** adds the paywall and subscription SDK
  hosts; it is **Allow** by default. The table is compiled into the browser;
  it performs no boot-time file I/O.
- **Custom** reads `data/adblock.txt`. Switching to Custom fails without
  changing the active mode if the file cannot be read or validated.

**Permissions & controls → Content blocking** bypasses blocking for the
current registrable site. Allowing `en.example.org`, for example, records
`example.org`, so the choice also covers `m.example.org`. The set holds at
most **32** sites, and request matching never reads the Memory Stick.

An optional `data/adblock-allow.txt` can list more bare hostnames or HTTP(S)
URLs, one per line; blank lines and lines starting with `!` or `#` are
ignored. **Menu → Settings → Privacy & security → Load allowlist** reads and
merges that file only when you ask. The import is limited to 32 KiB and 511
bytes per line, merges duplicate sites, and stops safely when the 32-site set
is full. Imported entries are saved with your settings, so the file is a
source to import from, not something read at request time.

Changing a site exception reloads the current page at once, so network work
already under way agrees with the new policy. Cosmetic hiding also changes at
once and is an independent switch: turning off **Hide page ads** leaves
request blocking active.

After a successful load, the bottom bar shows `B` and the number of requests
blocked on that page, **Permissions & controls → Blocked here** shows the same
number, and the **Content blocker** row in Settings shows a small running
total across successful loads. Only the count is saved; the page's count is
not saved at all. Tilefinch keeps no blocked URLs or per-site blocking
history.

## Built-in Basic rules

Basic blocks third-party subresources on these dedicated advertising,
auction and ad-verification host suffixes (including their subdomains), and
on the SDK hosts listed after them:

```text
33across.com               3lift.com                  adform.net
adlightning.com            adnxs.com                  ads-static.conde.digital
ads-twitter.com            adsafeprotected.com        adsrvr.org
adsymptotic.com            amazon-adsystem.com        aniview.com
ay.delivery                bidpapers.com              bidswitch.net
bmtrcs.com                 brandmetrics.com           btloader.com
casalemedia.com            confiant-integrations.net  contextweb.com
criteo.com                 criteo.net                 demdex.net
doubleclick.net            doubleverify.com           flashtalking.com
fwmrm.net                  geoedge.be                 googleadservices.com
googlesyndication.com      googletagservices.com      gumgum.com
imasdk.googleapis.com      indexww.com                kargo.com
lijit.com                  mathtag.com                media.net
ml314.com                  moatads.com                nativo.com
openx.net                  outbrain.com               permutive.app
permutive.com              primis.tech                pubmatic.com
quantserve.com             rlcdn.com                  rubiconproject.com
servenobid.com             serving-sys.com            sharethrough.com
smaato.net                 smartadserver.com          sonobi.com
sovrn.com                  spotxchange.com            springserve.com
taboola.com                teads.tv                   triplelift.com
webcontentassessor.com     yieldmo.com                zdbb.net
zedo.com
```

`imasdk.googleapis.com` serves only Google's IMA video-ad SDK (`ima3.js`);
the rest of `googleapis.com` (libraries, fonts, APIs) is not matched.

Basic also refuses third-party requests to these tag-manager, A/B testing
and tracking host suffixes, and, when **Paywall scripts** is set to **Block**,
to the paywall/subscription SDK host suffixes listed with them (including
their subdomains):

```text
Tag managers   googletagmanager.com (Google Tag Manager, gtag.js)
               adobedtm.com (Adobe Launch)  tiqcdn.com (Tealium iQ)
               ensighten.com  tagcommander.com (Commanders Act)
               segment.com  segment.io
A/B testing    optimizely.com  visualwebsiteoptimizer.com (VWO)
               abtasty.com  googleoptimize.com  kameleoon.eu  kameleoon.io
               convertexperiments.com (Convert)  tt.omtrdc.net (Adobe Target)
Tracking and   analytics.tiktok.com  bat.bing.com
error reports  browser-intake-datadoghq.com  bugsnag.com  chartbeat.com
               chartbeat.net  clarity.ms  cloudflareinsights.com
               connect.facebook.net  ct.pinterest.com
               datadoghq-browser-agent.com  fullstory.com  hotjar.com
               martech.condenastdigital.com  newrelic.com  nr-data.net
               parse.ly  parsely.com  privacy.condenastdigital.com
               sc-static.net  scorecardresearch.com  sentry-cdn.com
               snap.licdn.com
Paywall SDKs   piano.io  tinypass.com (Piano)  poool.fr  pelcro.com
(opt-in)       laterpay.net
```

These scripts are large, run while the page loads and hold script memory for
the life of the page, and the page is sent without needing them. Each entry is
a vendor's own delivery or collection host, not a shared CDN. Feature-flag
services and recommendation and personalisation engines are not listed,
because pages read their answers to work or to fill in content.

A page that waits on one of these scripts keeps working when it is refused:

- An anti-flicker snippet that hides the page until Google Optimize or Google
  Tag Manager answers is ended at once, and the callbacks a page attaches to
  Google Tag Manager pushes (`eventCallback`) and gtag events
  (`event_callback`), which some link handlers wait on before they navigate,
  are called.
- Adobe Target's pre-hiding style (`#at-body-style`) is removed when Adobe
  Launch or Target is refused, and VWO's SmartCode hiding is finished.
- Other snippets (Optimizely, AB Tasty) end on their own timeout, as they do
  in other browsers when the script fails to load.

The refused script gets its ordinary `error` event. These answers apply
whichever mode or rule refused the script, Custom included.

Paywall SDKs are loaded unless you choose to block them, because a refused
one changes what a publisher's page shows. With **Paywall scripts → Block**, a
metered or subscription page that counts reads or shows its paywall through a
refused SDK appears as the site sent it: open on a site that sends the article
and gates it in the browser, closed on a site that only sends the article to a
signed-in reader. The change applies to the requests that follow; reload a
page to apply it there. A Custom list can refuse them too; the refused script
then gets only its `error` event, with no answer. A site that needs one of
the refused scripts can be restored with **Permissions & controls → Content
blocking**; **Off** loads them everywhere.

Top-level navigation is never blocked, and a matching site exception bypasses
both Basic/Custom request rules and cosmetic hiding.

When Tilefinch opens a site's own player page to play its video, Basic and
Custom also refuse that page's third-party requests to a built-in list of
hosts not needed for playback: advertising, analytics, tag managers, error
reporting, social pixels, consent managers, captcha, payment and support chat
services (`player_page_hosts` in `src/content_blocker.c`). Site exceptions and
Custom allow rules still win.

Basic and Custom also skip a few narrowly identified inline telemetry
scripts, unless blocking is Off or the site is an exception. See
[Engineering notes](#engineering-notes).

## Built-in cosmetic hiding

Cosmetic hiding is a small user stylesheet, not an image/color transform, so
it does not alter photographs, thumbnails, or other page pixels. It hides the
following conservative markers with `display: none !important`:

```text
ins.adsbygoogle
.advertisement .advertising .ad-banner .ad-container .ad-slot .ad-wrapper
.sponsored .promoted .promotedlink
[data-ad] [data-ad-slot] [data-ad-client]
[data-csa-c-slot-id^="adplacements:"]
[aria-label="advertisement" i] [aria-label="sponsored" i]
```

The two `aria-label` markers match the whole label in any letter case
("Advertisement", "SPONSORED"); a longer label such as "Advertisement
settings" is not hidden.

It also hides class tokens beginning with `ad-slot-` or `ad-banner-`, at any
position in a whitespace-separated class list. The families deliberately
include a hyphen boundary; arbitrary `ad-*` names, embedded substrings, and
`data-ad*` attribute prefixes are not hidden. The explicit ad-placement
attribute namespace is hidden; ordinary content slots and similar substrings
remain visible. The matched container is removed from flow, including its
own reserved height and margins; the spacing of its unmatched ancestors is
left intact.

It is composed in source order with global font scaling and Reader mode, so
turning on either of those does not discard it. It is on by default, and
**Menu → Settings → Privacy & security → Hide page ads** turns off only this
stylesheet, leaving network blocking active.

## Cookie notices

The built-in cookie-notice sheet recognizes the established roots used by
OneTrust, Cookiebot, Didomi, Quantcast, TrustArc, Cookie Law Info, Osano-style
Cookie Consent, Complianz, Funding Choices, and Sourcepoint, plus a small set
of explicit `cookie-banner`, `cookie-consent`, and `cookie-notice` markers. It
also releases the matching vendors' common scroll-lock classes. Rules continue
to apply when JavaScript inserts a banner after the first paint.

Tilefinch deliberately does not search button text or automatically choose an
Accept/Reject control. Doing so would be language-dependent and could grant
tracking consent without the user seeing it. A site that needs its consent UI
for functionality can be restored immediately with **Cookie notices → Show**;
that setting is independent of the ad-blocking mode and its site exceptions.

## Custom syntax

The parser intentionally implements a low-cost subset of the
[uBlock Origin static network-filter syntax](https://github.com/gorhill/ublock/wiki/static-filter-syntax)
and common EasyList host rules:

```text
! comment
||ads.example^$third-party,script
@@||allowed.ads.example^$script
||images.example^$image
0.0.0.0 tracker.example
tracker2.example
```

Accepted forms are host-suffix block rules (`||host^`), `@@` exceptions,
hosts-file entries, and bare hostnames. Accepted party modifiers are
`third-party`/`3p`, `first-party`/`1p`, and their `~` negations. Accepted
resource modifiers are `script`, `image`, `stylesheet`/`css`, `font`,
`xmlhttprequest`/`xhr`, `subdocument`/`frame`, and `media` (video and audio
opens and range requests). `important` is accepted;
hostname matching is always ASCII case-insensitive. Rules qualified with
`other`, `ping`, or `websocket` are counted as ignored because those
transports do not pass through this policy; keeping them as active
would advertise protection they cannot provide.

Custom-list cosmetic filters, regular expressions, path filters, scriptlets,
redirects, CSP/header rewriting, and domain-scoped modifiers are counted and
ignored.
Tilefinch never approximates unsupported syntax into a broader block. An
exception matching the request wins over a matching block rule.

The file is limited to 512 KiB. A missing, oversized or unreadable file
leaves the previous configuration active. A physical line of 2,047 bytes or
more is skipped and counted as ignored (no rule this matcher keeps is that
long). The list keeps its first 4,096 rules within a 128 KiB hostname pool;
rules past either limit are counted as ignored and the status adds
`LIST TOO LONG`. These limits mean a full desktop filter bundle may need to
be reduced to its supported network rules before copying it to the PSP. When
Custom is selected, the status message reports both retained and ignored rule
counts so unsupported input is visible instead of silently appearing
active. The browser neither downloads
nor updates personal lists itself. The compiled Basic list can change only as
part of an ordinary signed Tilefinch application release. Upstream lists
remain under their own licenses; Tilefinch does not redistribute them.

If memory runs out while a new list loads, the previous list stays active.

The [uBlock filter assets](https://ublockorigin.github.io/uAssets/) and
[EasyList repository](https://github.com/easylist/easylist) are useful sources
when preparing a personal list.

## What blocking saves

Matching occurs before cache lookup, DNS/TLS/HTTP work, body allocation,
decoding, script execution, and rendering. A match therefore removes the full
downstream cost of that request. The actual page-load improvement depends on
which third-party resources a site uses. Cosmetic hiding does not alter the
DOM or prevent a request by itself. Content blocking is not a privacy or
malware-protection boundary.

## Engineering notes

- **Inline telemetry rules.** Basic and Custom refuse narrowly identified
  inline telemetry bundles. Rules require a site boundary, an exact
  first-statement trigger and all reviewed bundle markers; mentioning a
  tracker name is not enough. Matching scans at most 512 KiB without an
  allocation. The original script text stays in the DOM, while execution is
  skipped before its first effect. Reference captures use the same rule
  definitions and record the blocking separately; unrelated script errors
  and crypto refusals remain failures.
- **Refused-script answers.** When a script element gets its `error` event and
  the blocker refuses its URL, the page realm runs a small private function
  for that script's kind (Google tag, Google Analytics, Adobe Target, VWO)
  before the event, once per realm and kind; a Google tag is answered once per
  data layer, since a second container may name its own (`l=`). It is compiled
  on first use, so pages without such a script pay nothing; page functions it
  calls are guarded, and the page's callbacks run as ordinary timers. The
  kinds are keyed by host in `src/content_blocker.c` (`refused_script_shims`).
- **Cosmetic hiding.** The rules are a fixed set of CSS selectors applied in
  the normal style pass, without another DOM traversal or script. The prefix
  families compile to native scans: the first two bytes reject unrelated
  tokens before a full prefix comparison, and byte loads keep unaligned
  class spans safe on the PSP, with no per-element allocation or added cache.
  The stylesheet is shared verbatim with offline visual-reference capture
  through `src/cosmetic_blocker_css.inc`.
- **Custom lists.** The open-addressed rule index and all its strings are
  charged to the shared session budget. Replacing one custom list with
  another briefly holds both indexes, and an allocation refusal keeps the
  previous list.
- **Saved exceptions** are activated only after the first stable chrome
  frame, so a growing profile cannot hold the screen black during boot.
- **Host lab.** The desktop lab exposes the same policy for deterministic
  testing:

  ```sh
  ./build-preset-release/psp-browser-interactive-lab \
    --fixture fixtures/demo.html --content-blocker basic

  ./build-preset-release/psp-browser-interactive-lab \
    --fixture fixtures/demo.html --content-blocker custom \
    --content-blocker-list /path/to/adblock.txt
  ```
