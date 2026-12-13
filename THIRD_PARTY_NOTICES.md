# Third-party notices

The [project licenses](LICENSE) cover Tilefinch's own work only. Neither
the Community License's commercial conditions nor the project's MIT grant
replace the terms of the components below. This index covers several builds;
a notice does not mean that component is present in every binary.

Most build dependencies are downloaded at configure time, hash-pinned in
`CMakeLists.txt` and `cmake/`; their complete license texts live inside the
fetched checkouts under `<build>/_deps/<name>-src/`. The bounded font subsets,
voice models, and Public Suffix List snapshot are checked in because they are
runtime assets or immutable engine data.

## Engine and networking

- **Lexbor 3.0.0** (tag `v3.0.0`): Apache License 2.0. The checkout contains
  the complete `LICENSE` and `NOTICE` files; both must accompany binary
  distributions. Local patches use bounded entity-table records and share
  equivalent internal element dispatch; original entity values and public
  interface functions are preserved.
- **Bellard QuickJS**, commit `04be246001599f5995fa2f2d8c91a0f198d3f34c`
  (upstream VERSION 2026-06-04): MIT License. It is the only JavaScript
  engine, in every build including the PSP build. The engine is vendored
  under `third_party/quickjs` with the repository's bounded-lifetime and
  responsiveness changes applied (listed in `third_party/quickjs/README.md`;
  the original patch files under `patches/` are retained as history). The
  vendored tree contains upstream's complete `LICENSE` file. Additional MIT
  source notices: Copyright (c) 2016-2017 and 2024 Fabrice Bellard;
  Copyright (c) 2017-2025 Fabrice Bellard and Charlie Gordon.
- **stb**, commit `31c1ad37456438565541f4919958214b6e762fb4`: dual
  public-domain / MIT single-file libraries. The build uses `stb_truetype.h`
  v1.26 and `stb_image.h`, both with budget-allocation hooks. Shipping the
  MIT text satisfies either alternative.
- **NanoSVG**, commit `239e102ec2c691f2902e20ace2ed36ee4a35cfe6`: zlib
  License. The build uses its parser and rasterizer with budget-allocation
  hooks. Local patches under `patches/` bound hostile geometry, read short
  numbers in single precision, skip rows the rasterizer draws nothing on,
  and keep a style declaration that ends its text from reading past it.
- **libwebp 1.6.0**: BSD-3-Clause-style license plus Google's additional
  patent grant. Tilefinch links only the static decode library, with encoders,
  tools, animation helpers, SIMD, and threading disabled. Decode output is a
  caller-owned target-sized buffer and upstream scratch allocations are
  charged to the resource budget. Local patches extend qualifying alpha
  streams' byte-wide history and omit an unused frame alpha reservation.
  Complete `COPYING` and `PATENTS` texts are
  checked in under `third_party/notices/libwebp/`.
- **Brotli 1.2.0**: MIT license. Only the pinned common and decoder C sources
  are linked into the browser for bounded WOFF2 fonts. Decoder state uses the
  capped font allocator; input/output advance in cancellable slices. The host
  unit tests separately use the encoder to generate owned font fixtures.
  The complete license is in `third_party/notices/brotli/LICENSE`.
- **FreeType 2.14.3**: dual-licensed FreeType License (FTL) or GPLv2.
  **Tilefinch elects the FTL** for all use and distribution of FreeType; the
  GPLv2 alternative is not exercised. The FTL's credit clause requires the
  notice "Portions of this software are copyright © The FreeType Project
  (www.freetype.org). All rights reserved." in distributions, and this file
  carries it: Portions of this software are copyright © The FreeType Project
  (www.freetype.org). All rights reserved. The checkout also bundles
  zlib-licensed gzip code and Old-MIT HarfBuzz-derived autofit sources; carry
  those notices too. Complete texts are in the checkout's `LICENSE.TXT` and
  `docs/FTL.TXT`.
  Local patches route WOFF2 allocation and cancellation through the browser,
  compact tables not consumed by its outline backend, and make partial
  variation initialization and retries safe after allocation refusal. The
  outline-only backend omits embedded bitmap image decoding while preserving
  strike metadata and sizing behavior.
- **Public Suffix List** (exact snapshot and source in `public_suffix/README.md` in the notice bundle):
  MPL-2.0 data encoded as a checked-in DAFSA. The fixed-set decoder in
  `src/public_suffix.c` was adapted from libpsl/Chromium under its
  BSD-3-Clause license. Source, generation details, hashes, and both license
  texts are under `third_party/public_suffix/`; MPL-2.0 §3.2 requires telling
  binary recipients how to obtain the data's source form (the README there
  records the upstream commit and hash).
- **libcurl 8.22.0**: curl license (MIT-style). The default PSP release
  cross-builds this hash-pinned official source archive inside the project;
  `TILEFINCH_PSP_TRANSPORT_MODE=LEGACY` is a non-release escape hatch.
- **mbed TLS 3.6.7 LTS**: dual Apache-2.0 / GPL-2.0-or-later; Tilefinch
  elects Apache-2.0. The default PSP release cross-builds the hash-pinned
  official source archive with a narrow PSP time portability patch
  (`patches/mbedtls-3.6.6-psp.patch`), plus an Allegrex bignum
  multiply-accumulate core (`patches/mbedtls-3.6.6-psp-bnmul.patch`) that
  adds a `maddu`-based `MULADDC` block to `library/bn_mul.h` beside the
  stock MIPS32 one. Both patches are applied to the extracted tree; the
  bignum block is compiled only when
  `TILEFINCH_PSP_ALLEGREX_BIGNUM_ASM=ON` defines
  `TILEFINCH_ALLEGREX_MULADDC`, and upstream's own MIPS32 block is left
  byte-for-byte intact as the fallback. Neither patch changes
  verification, cipher selection, or any security behaviour.
- **nghttp2 1.69.0**: MIT License. The default PSP build uses its library for
  TLS-negotiated HTTP/2 with HTTP/1.1 fallback. It can be excluded with
  `TILEFINCH_PSP_HTTP2=OFF` for comparison or emergency fallback.
- **zlib 1.3.1**: built from pinned upstream source for the owned PSP
  transport, or linked from the PSPDEV SDK in other PSP builds, under
  the zlib license.
- **Project Nayuki QR Code generator**, commit
  `2c9044de6b049ca25cb3cd1649ed7e27aa055138`: MIT License. Tilefinch
  vendors the allocation-free C encoder under `third_party/qrcodegen/` for
  the user-triggered diagnostic export screen; the complete license is
  reproduced in the source headers and at
  `third_party/notices/qrcodegen/LICENSE`.
- **Unicode 17.0**: Arabic shaping tables derive from ArabicShaping.txt
  and UnicodeData.txt. See `third_party/notices/unicode/LICENSE` (Unicode
  License v3).
- **WHATWG Encoding**: compiled labels and single-byte mappings derive from
  the [Encoding Standard](https://encoding.spec.whatwg.org/). For the
  portions incorporated into source, see the BSD 3-Clause terms in
  `third_party/notices/whatwg/LICENSE`.
- **SheenBidi 3.0.0**: Apache License 2.0. Tilefinch vendors the allocation-
  bounded C implementation of Unicode Bidirectional Algorithm rules and its
  generated Unicode 17 bidi/bracket tables. The optional text-editing API is
  disabled; paragraph allocations are routed through Tilefinch's page budget.
  The complete license is at `third_party/notices/sheenbidi/LICENSE`.
- **WebAssembly Micro Runtime (WAMR) 2.4.5**: Apache License 2.0. The PSP
  build packages its bounded fast interpreter as `tilefinch-wasm.prx` and
  loads it only when a page first requests the WebAssembly namespace. JIT,
  AOT, WASI, threads, shared memory, reference types, and unbounded memories
  are disabled. The complete license, including LLVM exceptions, is at
  `third_party/notices/wamr/LICENSE`.
- **SIMDe**, pinned through WAMR 2.4.5: MIT License. WAMR uses this portable
  compatibility layer to interpret standard fixed-width WebAssembly SIMD on
  the PSP's scalar Allegrex core. The complete license is at
  `third_party/notices/simde/LICENSE`. Additional MIT header credits:
  Copyright 2017–2021 Evan Nemerson; 2023 Michael R. Crusoe;
  2023 Yi-Yen Chung (copyright owned by Andes Technology);
  2023 Ju-Hung Li (copyright owned by NTHU pllab).
- **OpenSSL** (host builds only): `OpenSSL::Crypto` is linked into host
  SDK, laboratory and test binaries. Apache License 2.0. Not part of the PSP
  EBOOT.

## Voice recognition

- **PocketSphinx 5.1.1** (PyPI source release, patched under
  `patches/pocketsphinx/`): a compound BSD-style license — the CMU
  BSD-2-Clause-style grant with a DARPA/NSF acknowledgement paragraph, plus
  BSD-3-Clause (WebRTC VAD), MIT (jsmn), and BSD-2-Clause (json-builder)
  for embedded portions. The complete compound text is checked in at
  `third_party/POCKETSPHINX_LICENSE.txt` (byte-identical to the fetched
  checkout's `LICENSE`) and must accompany binaries; its clause 2 is an
  explicit binary-redistribution notice requirement.
- **Alpha Cephei US English acoustic model** (`psp-assets/voice-model/en-us/`,
  distributed only in the optional signed voice component): BSD-2-Clause,
  "Copyright (c) 2015 Alpha
  Cephei Inc." The license text lives in
  `psp-assets/voice-model/en-us/README`; its binary-redistribution clause
  requires reproducing the notice in accompanying documentation.
- **Search dictionaries and language models**
  (`psp-assets/voice-model/search/` and `extra-wide/`): built by the PSP
  Search Speech Prototype from CMU Sphinx project data. The pronunciation
  dictionaries (`search.dict`, 1,463 and 7,763 entries) are subsets derived
  from the **CMU Pronouncing Dictionary (CMUdict)**, Copyright (C) Carnegie
  Mellon University, distributed under a Simplified BSD (2-clause) license
  whose use "for any research or commercial purpose is completely
  unrestricted" with an attribution request. The `search.lm.bin` language
  models were generated by the prototype over those word lists in the CMU
  Sphinx binary LM format and carry the same attribution. Redistribution of
  these files should reproduce the CMUdict notice alongside the Alpha Cephei
  acoustic-model notice above.

## Fonts

- **DejaVu Fonts 2.37**: Bitstream Vera / Arev license terms, DejaVu changes
  public domain. The configure step downloads the official TTF release with
  its complete `LICENSE`; the five checked-in `DejaVu*-Latin.ttf` files are
  bounded Latin/punctuation subsets of the same release, distributed with
  `fonts/LICENSE-DejaVu.txt`. The Vera license has its own
  binary-redistribution notice requirement.
- **TilefinchSans-Regular.ttf / TilefinchSans-Bold.ttf**: checked-in
  Arial/Helvetica-metric fallback faces under the SIL Open Font License 1.1,
  `fonts/LICENSE-TilefinchSans.txt` (Arimo/Tinos/Cousine and Liberation
  ancestry). Reserved-Font-Name provenance (verified against the shipped
  `name` tables with fontTools): the faces are renamed derivatives
  of Liberation Sans 2.1.5 (version string `Version 2.1.5`; copyright
  "Digitized data copyright (c) 2010 Google Corporation" and "Copyright (c)
  2012 Red Hat, Inc."), itself an Arimo derivative. The ancestors' OFL
  declares "Arimo, Tinos and Cousine" (Google) and "Liberation" (Red Hat)
  as Reserved Font Names. Every naming field in both shipped TTFs (name IDs
  1, 3, 4, and 6) reads "Tilefinch Sans" / "TilefinchSans-*" and contains
  none of those Reserved Font Names, satisfying OFL condition 3; the
  ancestor names appear only in the retained attribution fields (the
  trademark notice, ID 7, and the description, ID 10), which the OFL
  requires to be preserved and does not treat as the font's name.
- **GNU Unifont 17.0.04**: a generated bitmap subset provides common
  GB2312/Shift-JIS Japanese and Chinese glyphs plus bounded symbol/emoji
  ranges. `tools/generate_font_fallback.py` selects and block-compresses the
  SHA-256-pinned upstream `unifont_all-17.0.04.hex.gz`; Unifont is
  dual-licensed and this project elects the SIL Open Font License 1.1 option,
  recorded in `fonts/LICENSE-Unifont.txt` and the
  `src/generated/font_fallback_bitmaps.inc` header.

OFL-licensed font files must travel with their license texts, not only with a
notice in this file.

## Platform SDK and tools

- **Danzeff OSK layout and control convention**: the native text-entry mode
  uses the character ordering created by Danzel and Jeff Chen and follows the
  texture-free Danzeff-G rewrite by Geecko. BSD-3-Clause; the complete notice
  is checked in at `third_party/notices/danzeff/LICENSE` and accompanies PSP
  binary distributions.

- **PSPDEV SDK**: PSPSDK and newlib have their own licenses. The launcher
  and browser link **pthread-embedded** (LGPL; see `NOTICES/pspdev/pthread-embedded/`,
  including `COPYING.LIB`). The MIT notice for platform patches does not
  cover that library as a whole. The launcher and browser use Tilefinch's
  own SystemCtrl import declarations. The separate optional XMB redirect
  plugin (`OPTIONAL/tilefinch_xmb.prx`) links the PSP CFW SDK kernel import
  library and is distributed under the GNU General Public License,
  version 3; see `NOTICES/pspdev/psp-cfw-sdk/gpl-3.0.txt`. The plugin
  contains no code under the Tilefinch Community License. Its own source
  (`src/psp_xmb_redirect.c`, `src/xmb_redirect_policy.c` and
  `include/tilefinch/xmb_redirect_policy.h`) is in the Source code
  download of the [matching release](https://github.com/stjanovitz/tilefinch/releases);
  the kernel import library's source is in that release's relink ZIP,
  beside the pthread-embedded source and the rebuild instructions.
- **TLS trust bundle**: the PSP package stages the 27 public CA root
  certificates listed in `certs/README.md`; they contain no private keys.
  Mozilla- and Microsoft Azure Linux-derived CA-store data is MPL-2.0,
  not covered by the project licenses. The license text is included at
  `third_party/public_suffix/LICENSE.MPL-2.0`. Certificate sources,
  issuer-specific terms, and a fingerprint inventory covering all 27 roots
  are recorded in `third_party/notices/ca-bundle/NOTICE.md`, staged as
  `NOTICES/ca-bundle/NOTICE.md`. The Microsoft root matches its issuer's
  MPL-2.0 Azure Linux CA package, not a license inferred from a website or
  policy document.
- **PPSSPP** 1.20.4 was used only to execute the EBOOT during validation and
  is not redistributed.

## Optional components

- **FFmpeg** n8.1.2 (LGPL-2.1-or-later in Tilefinch's configuration): used by
  the host media laboratory and by the replaceable PSP software-decoder PRX.
  The PSP build enables only H.264, `aac_fixed`, and the H.264 parser; it does
  not enable GPL components. The exact PSP changes are in
  `third_party/patches/ffmpeg-n8.1.2-swdec.patch`, and
  `scripts/prepare-swdec-ffmpeg.sh` reconstructs the linkable component input
  from the upstream tag. The license is checked in at
  `third_party/notices/ffmpeg/COPYING.LGPLv2.1`.
- **System FFmpeg** (optional SDL desktop player): the system libraries
  can have different licensing terms from the PSP build. See
  [desktop redistribution guidance](docs/LICENSING.md#optional-desktop-playback).
- **Apple JavaScriptCore**: macOS-only diagnostic spike, off by default.

## Distributing binaries

The SDK and Linux desktop install carry the project terms and host notices
under `share/licenses/tilefinch/` by default, and so does the PSP device
SDK. The macOS app uses `Contents/Resources/NOTICES/`. Keep the notices with redistributed libraries.
Check separately any additional libraries or fonts you bundle instead of
using system copies. The PSP install uses `NOTICES/`. Each browser slot
also includes its own notice bundle in `fonts/NOTICES.txt`, including after
an automatic update. The root notices stay with the original installation.

A PSP browser release archive must bundle, at minimum: the Lexbor `LICENSE` and
`NOTICE`;
the FreeType FTL text and credit line (plus its embedded zlib/HarfBuzz
notices); the MIT texts for Brotli, QuickJS, stb, and the QR encoder; the SheenBidi
Apache-2.0 text; the Unicode and WHATWG notices; the NanoSVG zlib text; the
libwebp copyright license and patent grant;
Public Suffix List MPL-2.0 and Chromium BSD-3-Clause texts with the source
pointer; the TLS CA-bundle provenance/redistribution notice and the shared
MPL-2.0 text; the complete PocketSphinx compound license; the DejaVu and both OFL
font licenses alongside the font files; the
curl, nghttp2, mbed TLS, WAMR, SIMDe, and zlib texts for the PSP stack; the PSPDEV
component notices; the FFmpeg LGPL-2.1 text when the software-decoder PRX is
included; and the Danzeff BSD-3-Clause notice. Retain all applicable
upstream notices whenever binaries are redistributed.

The optional voice component is distributed independently and must contain
the Alpha Cephei acoustic-model notice plus the verbatim CMUdict Simplified
BSD license and its provenance notice. The component packager embeds those
files as `LICENSES/ALPHA_CEPHEI_LICENSE.txt`,
`LICENSES/CMUDICT_LICENSE.txt`, and `LICENSES/CMUDICT_NOTICE.md`. The browser
install tree also carries copies of these component notices proactively, even
though it deliberately omits the model and dictionaries themselves.

The `tilefinch-psp-install-tree` target stages all of this
automatically. The exact upstream texts are checked in under
`third_party/notices/` (copied from the hash-pinned `_deps` checkouts and
the PSPDEV SDK's `psp/share/licenses/` tree); `cmake/StagePspInstall.cmake`
copies them, together with this file, the project `LICENSE`,
`third_party/public_suffix/`, `third_party/POCKETSPHINX_LICENSE.txt`, and
the Alpha Cephei model notice and complete CMUdict license, into a `NOTICES/`
directory at the root of the staged install tree, and stages the DejaVu/OFL
font license texts
beside the font files in `slot-a/fonts/`. After staging, the script checks
the tree against `cmake/PspNoticesManifest.cmake`, a manifest that mirrors
the checklist above item by item, and fails the build if any listed file is
missing — keep the manifest and this checklist in sync when either changes.
The verbatim CMUdict license is checked in at
`third_party/notices/cmudict/LICENSE`; the staged-install manifest and the
voice-component packager both enforce its presence.
