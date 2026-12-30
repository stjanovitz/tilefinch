# PSP code layout

Audience: engineers who compare PSP device timings between two builds,
change the PSP link, or consider ordering functions in it.

## Why placement changes device timings

The Allegrex has a 16 KiB instruction cache and a 16 KiB data cache. Each is
two-way set associative with 64-byte lines, so each way is 8 KiB and an
address modulo 8 KiB picks its set.

A page load's hot code is many times the size of the cache. Which hot lines
share a set decides how many conflict misses a journey takes. When code ahead
of a hot function grows or shrinks, that function moves to other sets. The
instructions run are the same, but the device time changes. PPSSPP has no
cache model, so its timings do not move. A placement-only change therefore
looks like a regression or a win on the device and like nothing under
PPSSPP.

Only a change in the middle of the link order changes which hot lines share
a set. Growing all of `.text` from its start moves every function by the
same amount, so every pair of hot lines keeps its relative sets; it changes
only lines that straddle a 64-byte boundary (for growth that is not a
multiple of 64) and where data and the heap land.

## Comparing device runs

Validation builds print `tilefinch-code-layout:` once at boot, after the
heap report. It gives the text base, the image end and the heap base, each
with its offset within an 8 KiB way (`text-set`, `heap-set`). Two runs place
code identically only if their `text-set` values match. PSPLink loads the
dev PRX at the same address in every run and the EBOOT always loads at the
same address, so a given build keeps its sets from run to run; the heap
starts right after the image.

Device runs that replay a trace over host0 also pay for reading the trace
from the Mac. That time grows when the Mac is busy and lands inside the
measured windows. The replay prints a cumulative `tilefinch-trace-replay-io:`
line with the time spent. Subtract it before comparing windows, and take
device timings while no build or emulator run loads the host.

Some journey windows are bimodal from run to run whatever the layout: the
same build lands in one of two times several seconds apart. Repeat each
variant at least twice, alternate the builds, and compare a window only when
its repeats agree.

A device A/B of a small change mixes the change with the placement shift it
causes. To separate them, add a placement control: a build that inserts the
same number of bytes at the same place in the link order without the change.
For a change in the middle of `.text`, that means a retained section of N
bytes in the changed source file, added for the measurement only:

```c
__asm__(".pushsection .text.tf_measure_pad,\"axR\",@progbits\n"
        ".space 1024\n.popsection");
```

`R` (`SHF_GNU_RETAIN`) keeps `--gc-sections` from dropping the unreferenced
section. Never commit such a pad. For a change to data only, an ordering file
with `.rodata : { . += N; }` (see below) moves data and the heap without
moving code.

## Ordering files

`PSP_BROWSER_PSP_SECTION_ORDERING_FILE` links a GNU ld
`--section-ordering-file` into the PSP browser EBOOT and the PSPLink dev PRX,
and the configure step prints a warning. Every PSP object is compiled with
`-ffunction-sections`, so each function is its own input section and the
order is link-only. Never set the option in a shipping or baseline build. It
is there for placement controls:

- `.text : { }` followed by `.rodata : { . += N; }` moves data and the heap
  by N bytes and leaves code where it is;
- `. += N;` inside the `.text` block moves all code by N bytes, which, as
  above, keeps every hot pair's relative sets.

GNU ld silently ignores a pattern that matches nothing.
`PSP_BROWSER_PSP_LINK_MAP` writes a linker map beside each image, which shows
where the sections landed.

## Why the link keeps its natural order

Do not group profiled hot functions at the start of `.text`, by heat or by
call chain. On a PSP that order is slower than the natural link order and
does not make timings less sensitive to code changes. The heat comes from
PPSSPP program-counter samples, which count instructions rather than cache
misses, and the hot set is many times the instruction cache, so ordering by
heat reshuffles conflicts instead of removing them.
