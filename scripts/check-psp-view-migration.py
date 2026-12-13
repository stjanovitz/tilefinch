"""Inventory the PSP frontend's private dependencies. No PSP runtime cost."""
import argparse
from collections import Counter
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
EXCLUDE = {"psp_main.c", "psp_app_input_script.c", "psp_ui_preview.c",
           "psp_media_range_probe.c", "psp_transport_probe.c", "psp_crypto_selftest_main.c"}
# Strip comments and literals before counting identifiers, including uses as
# function pointers. Count validation blocks inside shared sources conservatively.
NONCODE = re.compile(r'''//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*' ''', re.S | re.X)
DEPENDENCY = re.compile(
    r"\b(?:(?:browser_engine|browser_turn|browser_tabs?|browser_profile|browser_native|"
    r"offline_download_manager|file_download|tilefinch_device)_\w+|tilefinch_view_engine|"
    r"tilefinch_dispatch_page_input|BrowserEngine|BrowserSession|BrowserController|"
    r"BrowserProfile|BrowserTabs|NavigationSession|PageSelection)\b")
def count(source):
    return Counter(DEPENDENCY.findall(NONCODE.sub(" ", source.replace("\\\n", ""))))


def inventory(root):
    if not (root / "src/psp_script_main.c").is_file():
        raise ValueError("expected PSP browser sources")
    totals = Counter()
    for pattern in ("src/psp_*", "src/psp_app/**/*", "include/tilefinch/psp_*"):
        for path in root.glob(pattern):
            if (path.suffix in (".h", ".c", ".inc") and path.name not in EXCLUDE
                    and not path.name.startswith("psp_app_validation_")):
                totals.update(count(path.read_text(encoding="utf8")))
    return totals


def group(key):
    if key.startswith("tilefinch_"):
        return "bridge"
    if key[0].isupper():
        return "types"
    if key.startswith(("file_download_", "offline_download_")):
        return "downloads"
    if key.startswith("browser_profile_"):
        return "profile"
    if re.search("navigation|history|session|_tab|browser_turn_", key):
        return "navigation"
    if re.search("paint|render|frame|tile_|canvas|raster|font|layout|zoom", key):
        return "display"
    if re.search("memory|budget|reclaim|worker|runtime|script", key):
        return "runtime"
    return "page-services"


def rows(counts):
    return "".join(f"{group(k)}\t{k}\t{counts[k]}\n" for k in sorted(counts, key=lambda k: (group(k), k)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--inventory", action="store_true", help="print proposed reduced baseline")
    args = parser.parse_args()
    totals = inventory(args.root)
    if args.inventory:
        sys.stdout.write(rows(totals))
        return
    groups = Counter()
    for k, n in totals.items():
        groups[group(k)] += n
    print("PSP private references:", sum(totals.values()), dict(sorted(groups.items())))
    if totals:
        sys.stderr.write(rows(totals))
        sys.exit("Use the public view API instead of adding a private dependency.")

if __name__ == "__main__":
    main()
