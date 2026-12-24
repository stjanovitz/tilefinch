# Public Suffix List snapshot

`src/public_suffix_dafsa.inc` is an ASCII/punycode DAFSA generated from the
[Public Suffix List](https://publicsuffix.org/) at commit
[`fb7b2f6c14cfb03225337305b59adbc9a0fadc1e`](https://raw.githubusercontent.com/publicsuffix/list/fb7b2f6c14cfb03225337305b59adbc9a0fadc1e/public_suffix_list.dat)
(2026-12-23), downloaded from
the official published list. The source list's SHA-256 is
`7ecd6f01abce58910eafb7c4c6995ef2110c2bb1c492e25744cc0c9f4546d041`.

Generation command, using libpsl commit
`3e02f2cd038209e873c970709a9eeeead4d70afa`:

```sh
python3 src/psl-make-dafsa --encoding=ascii --output-format=cxx \
  list/public_suffix_list.dat suffixes_ascii_dafsa.h
```

The checked-in graph is 55,257 bytes in the linked image, needs no heap, and
contains both ICANN and PRIVATE rules. Tilefinch accepts only ASCII-serialized
URL hosts, so the graph contains punycode rules but omits duplicate UTF-8
spellings. Refresh the snapshot as a security maintenance task when the PSL
changes; cookie Domain admission fails closed for invalid/unclassifiable host
syntax.

The PSL data is covered by MPL-2.0. The fixed-set decoder was adapted from
libpsl/Chromium under its BSD license. See the adjacent license files.
