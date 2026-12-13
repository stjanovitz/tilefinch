# Licensing, attribution, and independence

This page is for anyone who uses, shares, modifies or builds on Tilefinch.
It summarizes the [license](../LICENSE) in plain words. The license file
holds the complete terms, and this page is not legal advice.

## Which license applies?

**Using Tilefinch as a browser is free**, including at work. The license
has two parts for different code, not a choice between two licenses for
the same engine.

| What you use | Terms |
| --- | --- |
| libtilefinch implementation, SDK headers and underlying engine, even through a different wrapper | Tilefinch Community License 1.0 (Part A) |
| PSP frontend source, SDL frontend source and examples | MIT (Part B); linking an engine does not make the engine MIT |
| Other Tilefinch-authored files: tests, tools, documentation, translations and build files outside the Part A path list | MIT (Part B) |
| Tilefinch's changes to third-party files, including those under `third_party/` and `patches/` | The license of the file changed |
| Previously distributed MIT code, including the project code in 0.1.59 | The original MIT grant still applies to that code |
| Dependencies, data and fonts | Their own terms, listed in [third-party notices](../THIRD_PARTY_NOTICES.md) |

The path list and exceptions in Part A, section 1 control. For example,
`embed/test-view.c` is an engine file even though it is a test. The PSP
launcher entry point is MIT, but the linked launcher includes shared
update code under Part A. Independently written code does not become
Part A code just because it calls the API.

Steven Janovitz holds the copyright in the original engine code and has
authorized Twin Cedar Software LLC to license it. Contributors retain
their copyrights. Each licensor can license contributions to the extent
their owners have authorized.

## Using the engine

The engine is source-available. You can build a noncommercial port, use it
for education or research on a noncommercial basis, or use it for a
nonprofit's own mission. The Community License covers commercial use at
**US$10,000 or less in annualized revenue**. What you count depends on
who you are.

**Companies and other organizations** count all gross revenue of the whole
controlled group, not profit. It does not matter whether any of it comes
from the product that uses the engine. Exclude transactions within the
group. A car maker above the limit needs a separate commercial license
to embed the engine even if it cannot attribute a single sale to it.
An employee's use for the employer is the employer's use.

A company with a single owner is an organization.

**Individuals working for themselves**, including sole proprietors, count
only revenue from their own projects that use the engine, added together.
Wages from a regular job do not count. Neither does freelance work that
does not use the engine.

**Work solely for a client** uses the client's eligibility, not the
contractor's. The contractor needs no separate commercial license for
that engagement. An individual contractor does not count the fee toward
their own limit. The contractor's own products, shared services and
reuse for others must qualify separately.

### When to check revenue

Check at first commercial use, at each calendar month end and, for
organizations, whenever control changes. Use the preceding 12 months
of counted revenue. A new subsidiary counts its current group's revenue.
If the group or the individual's projects have operated for less than
12 months, use a good-faith estimate of the first year's total instead,
based on results to date and expected business. See Part A, section 4
for currency conversion.

For example, if your only engine project earned $300 in the last year,
your unrelated salary does not put you over the limit. If you have just
started and expect $15,000 in the first year, collecting only $300 so far
does not put you under it.

If you qualify and later exceed the limit, you may continue **existing**
commercial uses for 90 days after first losing eligibility. By then,
obtain a separate commercial license, qualify again or stop those uses.
There is no grace period if you start above the limit.

### Ordinary browsing and commercial use

Reading a website at work counts as ordinary browsing. Operating a
rendering service, bundling the engine with a device, or embedding it in
an ad-supported app counts as commercial use, even if end users pay nothing.
For commercial use outside the free grant, obtain a written license from
one of the licensors. See <https://twincedarsoftware.com> for contact
information. Bug reports still go to
[GitHub issues](https://github.com/stjanovitz/tilefinch/issues).

A breach ends the license. The license comes back if you fix the breach
within 30 days of learning of it.

## Sharing official releases

Anyone may share unmodified official Tilefinch browser releases free of
charge, whatever their revenue. This includes ad-supported homebrew sites.
The simplest option is to link to the
[official release page](https://github.com/stjanovitz/tilefinch/releases).

If you host the PSP download yourself, keep the release complete with
its notices. Alongside the binary, offer the same version's **Source code**
archive and **`tilefinch-v<version>-relink.zip`**, unmodified, at no charge.
The two archives together provide the sources and rebuild materials for
the browser, launcher and optional XMB plugin. Notices alone are not
enough. If using another distribution method, check
[LGPL 2.1 §6](https://opensource.org/license/lgpl-2-1) and
[GPLv3 §6](https://www.gnu.org/licenses/gpl-3.0.html#section6).

This permission is for the browser releases only. It does not cover
sharing libtilefinch or its SDK on their own, taking the engine out of a
release, or building the engine into a product. The ordinary terms above
apply to those.

## GPL applications

The engine cannot be combined into an application distributed under the
GPL or AGPL. Those licenses require the whole combined program to be
offered under their terms with no further restrictions, and Part A
restricts commercial use. Part A does not let anyone relicense the engine,
so the two sets of terms cannot both be met.

This does not change the terms of the LGPL and GPL components that
Tilefinch itself uses. The next section covers them.

## Redistributing a build

Keep the license and applicable notices with the software. The default SDK
and Linux installations put them under `share/licenses/tilefinch/`; the
macOS app uses `Contents/Resources/NOTICES/`. The PSP device SDK uses
`share/licenses/tilefinch/` too. On PSP the root `NOTICES/`
describes the original installation. For the running browser check
`fonts/NOTICES.txt` in its active slot: updates replace the browser, not
the original launcher or its notices.
If you redistribute a binary, check the terms of everything actually
linked or shipped, including any dependencies you supply yourself.

Both the PSP launcher and browser link pthread-embedded under the LGPL.
Its terms include the right to modify and relink for your own use and
debug modifications. For a local rebuild use the release's matching Source
code download and relink ZIP. [Rebuild instructions](PSP_RELINK.md) cover
these programs and the separate optional XMB plugin. The
[release checklist](RELEASE_PROCESS.md) addresses corresponding source
and relinking materials; license texts alone are not a substitute.

### Optional desktop playback

The SDL player links the system's FFmpeg libraries when enabled. This is
not the PSP decoder build. Before distributing a desktop binary with
playback, verify the license and configuration of the actual libraries and
their dependencies. The build checks versions, not redistribution rights.
Use an LGPL-compatible build without GPL or nonfree components, and meet
the applicable notice, source and relinking obligations. Otherwise leave
desktop playback off. See [FFmpeg's licensing guidance](https://ffmpeg.org/legal.html).

### Sharing a modified PSP build

A modified build is not an official release, so the terms in
[Using the engine](#using-the-engine) apply to it. When you share one:

- Say that it is modified.
- Include the complete `LICENSE` file and the notices: the `NOTICES/`
  directory and each slot's `fonts/NOTICES.txt`.
- Offer your changes to engine files under Part A. You do not have to
  publish source for Part A's sake.
- Provide what the LGPL requires for pthread-embedded, which the launcher
  and browser link statically: the source of the pthread-embedded you
  linked, and either the source or the object files of your build, with
  build instructions, so that a recipient can relink it against a changed
  copy of that library. The official releases do this with the Source code
  download and the relink ZIP.
- If you include the optional XMB plugin (`OPTIONAL/tilefinch_xmb.prx`),
  provide its complete source too. It is distributed under the GPL,
  version 3.

## Contributing

[CONTRIBUTING.md](../CONTRIBUTING.md#licensing-contributions) holds the
terms for contributions. Engine contributions need the contributor's
agreement to those terms. They give no right to payment or to a share of
revenue.

## Other components and credits

The browser download contains no acoustic model or speech dictionary. If you
request the optional voice component in the app, its signed package carries
the Alpha Cephei and CMUdict license files alongside the model; the browser
bundle itself carries the PocketSphinx license that its linked decoder
requires.

The optional Japanese, Chinese, Korean, Cyrillic, Extended Latin, Arabic,
Hebrew, Devanagari (Hindi), Bengali-Assamese, and color-emoji packs are
likewise not part of the download. They are generated from Noto fonts, carry
the complete SIL Open Font License notice and a digest of the source font, and
are fetched only when you ask for one.
Tilefinch does not read the PSP's proprietary firmware fonts.

Tilefinch is an independent, unofficial homebrew project. It is not
affiliated with, sponsored by, or endorsed by Sony Interactive Entertainment.
PlayStation, PSP, and related marks belong to their respective owners. The
project contains no proprietary Sony SDK material, firmware, artwork, or
branding.

ChatGPT is a trademark of OpenAI; YouTube is a trademark of Google LLC.
These names and screenshots identify browser compatibility only. Tilefinch
is not affiliated with, sponsored by, or endorsed by OpenAI or Google.

The Wikipedia screenshot shows the English article
["PlayStation Portable"](https://en.wikipedia.org/wiki/PlayStation_Portable).
Wikipedia text is licensed
[CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). Wikipedia
and its marks are trademarks of the Wikimedia Foundation, shown only to
identify browser compatibility; Tilefinch is not affiliated with the Wikimedia
Foundation.

The player and YouTube details images show *Sprite Fright*, copyright Blender
Foundation, produced by Blender Studio. Film imagery is shared under Creative
Commons Attribution, with attribution to Blender Foundation and
[studio.blender.org](https://studio.blender.org/). These captures add Tilefinch's
interface over the imagery; see the project's
[licensing and attribution information](https://studio.blender.org/projects/sprite-fright/pages/about/).

The libtilefinch sample frame (`libtilefinch/hello-frame.png`) shows a page
written for this project, set in DejaVu Sans; the font's license is
`fonts/LICENSE-DejaVu.txt`.

The PSP controls diagram (`psp-controls.svg`) is an original illustration
created for this project to explain hardware controls. It is not official
Sony artwork. The depicted controls and button symbols are used solely for
identification and instruction.
