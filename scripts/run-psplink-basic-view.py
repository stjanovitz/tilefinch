#!/usr/bin/env python3
"""Run the offline Basic view release checks on a physical PSP."""

import argparse
import hashlib
from html.parser import HTMLParser
import os
from pathlib import Path
import re
import shutil
import subprocess
import time
from urllib.parse import urljoin, urlsplit


ROOT = Path(__file__).resolve().parents[1]
SEARCH = "https://history-form.test/search"
RESULTS = "https://history-form.test/results?q="
INDEX = "https://history-form.test/index"
STORY = "https://history-form.test/story"
CHOICE = "https://history-form.test/choice"
CHOICE_RESULT = "https://history-form.test/results?q=morning&area=national"
DOCUMENT_LIMIT = 4 * 1024 * 1024
ASSETS = ("psp-browser-script-dev.prx", "tilefinch-wasm.prx",
          "boot-defaults.cfg", "roots.pem")


class JourneyError(Exception):
    pass


def require(condition, message):
    if not condition:
        raise JourneyError(message)


def fields(path, maximum=64 * 1024):
    require(path.is_file() and not path.is_symlink()
            and path.stat().st_size <= maximum, "Missing or oversized trace metadata")
    return dict(line.split("=", 1) for line in path.read_text().splitlines()
                if "=" in line)


class ArticleLink(HTMLParser):
    def __init__(self, source, destination):
        super().__init__()
        self.source, self.destination = source, destination
        self.found = False

    def handle_starttag(self, tag, attrs):
        if tag == "a":
            href = dict(attrs).get("href")
            if href and urljoin(self.source, href) == self.destination:
                self.found = True


def paired_documents(trace, start, article):
    urls = [urlsplit(url) for url in (start, article)]
    require(start != article and all(
        url.scheme == "https" and url.netloc and url.username is None
        and not url.fragment for url in urls
    ) and urls[0].netloc == urls[1].netloc,
        "Use two different, same-origin HTTPS documents, without fragments")
    require(all(len(url) < 512 and not any(c.isspace() for c in url)
                for url in (start, article)), "Invalid trace address")
    info = fields(trace / "trace.meta")
    require(info.get("capture-complete") == "yes" and info.get("record-count") == "2"
            and re.fullmatch(r"\d{1,16}", info.get("origin-ms", "")),
            "Expected a complete, two-document trace with a recorded clock")
    records = {}
    for index in range(2):
        path = trace / f"{index:04}.meta"
        meta = fields(path)
        body = trace / f"{index:04}.body"
        url = meta.get("url")
        require(url in (start, article) and url not in records
                and meta.get("effective-url") == url
                and meta.get("method") == "GET" and meta.get("success") == "1"
                and meta.get("status") == "200"
                and meta.get("content-type", "").split(";", 1)[0].lower() == "text/html"
                and all(meta.get(field, "0") == "0" for field in
                        ("request-cookie-bytes", "request-body-length", "set-cookie-count")),
                "Expected two anonymous, successful HTML GET responses with no redirects")
        require(body.is_file() and not body.is_symlink()
                and 0 < body.stat().st_size <= DOCUMENT_LIMIT
                and meta.get("length") == str(body.stat().st_size),
                "Missing or mismatched document body")
        records[url] = (body.read_bytes(), path.read_bytes())
    link = ArticleLink(start, article)
    link.feed(records[start][0].decode("utf-8", errors="replace"))
    require(link.found, "The headlines document does not link to the recorded article")
    return [records[start], records[article]], info["origin-ms"]


def search_records():
    form = ("<!doctype html><meta charset=utf-8>"
            "<meta name=viewport content='width=device-width,initial-scale=1'>"
            "<title>Search Stories</title>"
            "<main><h1>Search Stories</h1><p>Find a story by keyword.</p>"
            "<form role=search action=/results><label for=query>Keyword</label>"
            "<input type=search id=query name=q><button id=submit>Search</button>"
            "</form></main>")
    pages = [(SEARCH, form)] + [
        (RESULTS + query, "<!doctype html><title>Search results</title>"
         f"<main><h1>Results for {query}</h1><p>One story found.</p></main>")
        for query in ("psp", "pspp")
    ]
    yield from synthetic_records(pages)


def changed_records():
    title = "<!doctype html><main><h1>Local news</h1>"
    link = '<p><a id="story" href="/story">Local story</a></p>'
    other = '<p><a id="other" href="/other">Another story</a></p>'
    pad = "<p>Reported elsewhere in town and now available to read.</p>" * 20
    # Exact same-URL records are consumed in order. A repeated link to the
    # article uses the one reusable article response, not a fabricated jump.
    yield from synthetic_records([
        (INDEX, title + link + other + "</main>"),
        (STORY, "<!doctype html><main><h1>Local story</h1><p>Article text.</p></main>"),
        (INDEX, title + other + pad + link + "</main>"),
        (INDEX, title + link.replace('/story', '/replacement') + other + "</main>"),
    ])


def choice_records():
    start = ('<!doctype html><main><h1>Browse coverage</h1><form action="/results" role="search">'
             '<label for="query">Query</label><input id="query" name="q" type="search" value="morning">'
             '<label for="area">Area</label><select id="area" name="area">')
    local = '<option value="local" selected>Local</option>'
    end = '</select><button id="send" type="submit">Search</button></form></main>'
    yield from synthetic_records([
        (CHOICE, start + local + '<option value="national">National</option>' + end),
        (CHOICE_RESULT, "<!doctype html><main><h1>National coverage</h1><p>Results.</p></main>"),
        (CHOICE, start + '<option>national</option>' + local + end),
    ])


def synthetic_records(pages):
    for url, page in pages:
        body = page.encode("utf-8")
        meta = (f"psp-http-trace=1\nmethod=GET\nurl={url}\n"
                "success=1\nasync-delay-pumps=0\nexternal-cancel=0\n"
                f"transport-timeout=0\nerror=\nstatus=200\nlength={len(body)}\n"
                f"effective-url={url}\ncontent-type=text/html; charset=utf-8\n"
                "etag=\nlast-modified=\ncf-mitigated=\naccept-ch=\n"
                "critical-ch=\nserver=fixture\ncf-ray=\nset-cookie-count=0\n")
        yield body, meta.encode("utf-8")


def stage_case(stage, name, start, records, epoch, stops):
    trace = stage / name
    trace.mkdir()
    for index, (body, meta) in enumerate(records):
        (trace / f"{index:04}.body").write_bytes(body)
        (trace / f"{index:04}.meta").write_bytes(meta)
    (trace / "trace.meta").write_text(
        f"psp-http-trace-clock=1\norigin-ms={epoch}\n"
        f"capture-complete=yes\nrecord-count={len(records)}\n")
    profile = b"TILEFINCH_PROFILE\t1\nPOLICY\t0\t0\n"
    checksum = 2166136261
    for value in profile:
        checksum = ((checksum ^ value) * 16777619) & 0xFFFFFFFF
    (stage / "profile.cfg").write_bytes(
        profile + f"END\t{len(profile)}\t{checksum:08X}\n".encode())
    (stage / "boot.cfg").write_text(
        f"url={start}\ntrace={name}\ntrace_keyed=1\nprofile=realistic\n"
        "ticks=0\ndump_frame=0\nexit_after_report=0\ninput_script=basic-test.txt\n"
        "exit_to=ms0:/PSP/GAME/PSPLINK/EBOOT.PBP\nvalidation_js_profile=0\n")
    steps = ["wait 30", "tap select", "press 2 down", "tap cross",
             "press 2 down", "tap cross", "wait 25"]
    if name == "headlines":
        steps += [f"press {stops} down", "wait 32", "mark headline",
                  "tap cross", "wait 40", "mark article",
                  "tap circle", "wait 65", "mark headline-back"]
    elif name == "search":
        steps += ["press 2 right", "wait 16", "mark query", "tap cross",
                  "wait 4", "stick 1 right cross", "wait 1", "stick 1 down-left cross",
                  "wait 1", "stick 1 right cross", "wait 1", "tap rtrigger+start",
                  "wait 35", "mark submitted", "tap circle", "wait 45", "mark query-back",
                  "tap cross", "wait 4", "stick 1 right cross", "wait 1",
                  "tap rtrigger+start", "wait 35", "mark edited"]
    elif name == "changed":
        steps += ["tap down", "mark original", "tap cross", "mark story-first",
                  "tap circle", "mark moved", "tap cross", "mark story-second",
                  "tap circle", "mark replaced"]
    else:
        steps += ["press 4 right", "mark area", "tap cross", "tap right", "mark send",
                  "tap cross", "mark choice-first", "tap circle", "mark choice-back",
                  "tap cross", "mark choice-second"]
    (stage / "basic-test.txt").write_text("\n".join([*steps, "end", ""]))


def unique_record(log, pattern, label):
    matches = re.findall(pattern, log, re.M)
    require(len(matches) == 1, f"Expected one device record for {label}")
    return matches[0]


def verify(log, name, start, article):
    require("tilefinch-log: finish outcome=clean-exit healthy=1\n" in log
            and re.search(r"^tilefinch-input-script: outcome=complete\b", log, re.M),
            "The PSP or input script did not finish cleanly")

    def page(label):
        generation, scroll, url = unique_record(log,
            rf"^tilefinch-input-page: mark={label} generation=(\d+) loaded=1 "
            rf"resources-pending=\d+ scroll=(\d+) url=(.+)$", label)
        return int(generation), int(scroll), url

    def basic_view(label):
        unique_record(log, rf"^tilefinch-input-chrome: mark={label} [^\n]*\bbasic=1\b",
                      f"{label} in Basic view")

    def basic_focus(label):
        basic_view(label)
        return unique_record(log,
            rf"^tilefinch-input-focus-target: mark={label} kind=(\d+) index=(\d+) "
            rf"indicator=(browser|authored) id=(.*?) class=.*? url=(.*)$", f"{label} focus")

    if name == "headlines":
        before, destination, after = map(page, ("headline", "article", "headline-back"))
        require(before[2] == after[2] == start and destination[2] == article
                and before[0] < destination[0] < after[0],
                "The headline did not open the captured article and return across documents")
        target = basic_focus("headline")
        require(before[1] == after[1] > 0 and basic_focus("headline-back") == target
                and urljoin(start, target[-1]) == article,
                "Back did not restore the exact headline, focus and nonzero scroll")
        return f"Headlines: Back restored Basic view, headline focus and scroll ({before[1]} px)"

    if name == "changed":
        original, first, moved, second, replaced = map(
            page, ("original", "story-first", "moved", "story-second", "replaced"))
        require([p[2] for p in (original, first, moved, second, replaced)]
                == [INDEX, STORY, INDEX, STORY, INDEX]
                and original[0] < first[0] < moved[0] < second[0] < replaced[0],
                "Changed results did not traverse distinct documents in order")
        before, after = basic_focus("original"), basic_focus("moved")
        require(before[0] == after[0] == "1"
                and before[3] == after[3] == "tilefinch-extracted-story"
                and urljoin(INDEX, before[4]) == urljoin(INDEX, after[4]) == STORY
                and before[1] != after[1] and moved[1] > original[1],
                "Back did not reveal the same moved story")
        basic_view("replaced")
        unique_record(log, r"^tilefinch-input-pointer: mark=replaced .*\bfocus-kind=0\b.*$",
                      "replacement left unarmed")
        return "Changed results: Back revealed the moved story and left the replaced story unarmed"

    if name == "choice":
        area, send, first, returned, second = map(
            page, ("area", "send", "choice-first", "choice-back", "choice-second"))
        require(area[2] == send[2] == returned[2] == CHOICE
                and first[2] == second[2] == CHOICE_RESULT
                and area[0] == send[0] < first[0] < returned[0] < second[0]
                and basic_focus("area")[3] == "tilefinch-extracted-area"
                and basic_focus("send")[3] == "tilefinch-extracted-send"
                and basic_focus("choice-back")[3] == "tilefinch-extracted-send",
                "The reordered choice did not preserve its submitted value and focus")
        return "Reordered choice: the same edited value reached both result requests"

    before, searched, after, edited = map(page, ("query", "submitted", "query-back", "edited"))
    require(before[2] == after[2] == SEARCH and searched[2] == RESULTS + "psp"
            and edited[2] == RESULTS + "pspp" and before[0] < searched[0] < after[0] < edited[0],
            "The original query or the edited query did not reach its exact separate result document")
    target = basic_focus("query")
    require(before[1] == after[1] and basic_focus("query-back") == target
            and target[3] == "tilefinch-extracted-query",
            "Back did not restore focus and scroll to the extracted search field")
    return "Search: Back restored the Basic view search field; editing and resubmitting worked"


def digest(path):
    sha = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(128 * 1024), b""):
            sha.update(block)
    return sha.hexdigest()


def require_retired(modules):
    require(not re.search(r"(?:^|\s)Name: Tilefinch\s*$", modules, re.M),
            "Tilefinch is still running; exit it normally before retrying")


def run(args):
    records, epoch = paired_documents(args.trace, args.headlines_url, args.article_url)
    require(os.environ.get("PSPDEV"), "Set PSPDEV to the PSP SDK directory")
    require(1 <= args.headline_stops <= 50, "Headline Down presses must be between 1 and 50")
    for filename in (*ASSETS, "fonts/TilefinchSans-Regular.ttf"):
        require((args.build_dir / filename).is_file(), f"Missing validation build asset: {filename}")
    args.out.mkdir(parents=True)
    stage = args.out / "host0"
    stage.mkdir()
    for filename in ASSETS:
        shutil.copyfile(args.build_dir / filename, stage / filename)
    shutil.copytree(args.build_dir / "fonts", stage / "fonts")
    prx = stage / ASSETS[0]
    prx_hash = digest(prx)
    require(prx_hash == digest(args.build_dir / ASSETS[0]),
            "The validation binary changed during staging")
    (args.out / "prx.sha256").write_text(f"{prx_hash}  {ASSETS[0]}\n")
    env = dict(os.environ, HOST_ROOT=str(stage))
    link = ROOT / "scripts/psplink-shell.sh"

    def command(argv, output, timeout, command_env=env):
        with output.open("wb") as stream:
            result = subprocess.run(argv, env=command_env, stdout=stream,
                                    stderr=subprocess.STDOUT, timeout=timeout)
        require(result.returncode == 0, f"Device command failed; see {output}")
        return output.read_text(errors="replace")

    # Probe any existing tracked bridge at its original root before the hold
    # command can replace it. A live browser still needs its open host0 files.
    state = Path(os.environ.get("PSPLINK_STATE_DIR")
                 or Path(os.environ.get("TMPDIR") or "/tmp") / "tilefinch-psplink")
    registered_root = state / ".tilefinch-usbhostfs.root"
    if registered_root.is_file():
        old = registered_root.read_text().splitlines()
        require(old and old[0], "The existing PSPLink root record is empty")
        old_root = Path(old[0])
        require(old_root.is_dir(), "The existing PSPLink root is gone; check that bridge first")
        require_retired(command([link, "exec", "modlist"], args.out / "device-before.txt",
                                30, dict(env, HOST_ROOT=str(old_root))))

    bridge_log = args.out / "bridge.log"
    with bridge_log.open("wb") as stream:
        hold = subprocess.Popen([link, "hold"], env=env, stdout=stream, stderr=subprocess.STDOUT)
        try:
            for _ in range(160):
                if "PSPLink hold ready;" in bridge_log.read_text(errors="replace"):
                    break
                require(hold.poll() is None, f"USB bridge failed; see {bridge_log}")
                time.sleep(0.25)
            else:
                raise JourneyError(f"USB bridge did not become ready; see {bridge_log}")

            for name, start, responses in (
                ("headlines", args.headlines_url, records),
                ("search", SEARCH, list(search_records())),
                ("changed", INDEX, list(changed_records())),
                ("choice", CHOICE, list(choice_records())),
            ):
                if args.case and name not in args.case:
                    continue
                result = args.out / name
                result.mkdir()
                modules = command([link, "exec", "modlist"], result / "modules-before.txt", 30)
                require_retired(modules)
                stage_case(stage, name, start, responses, epoch, args.headline_stops)
                for filename in ("boot.cfg", "basic-test.txt"):
                    shutil.copyfile(stage / filename, result / filename)
                report = stage / "tilefinch-validation.txt"
                previous_inode = report.stat().st_ino if report.exists() else 0
                require(hold.poll() is None and digest(prx) == prx_hash,
                        "The USB bridge or binary changed before launch")
                launched = command([link, "exec", f"ld host0:/{ASSETS[0]}"],
                                   result / "launch.txt", 30)
                require("Failed to Load/Start module" not in launched,
                        f"PSPLink rejected the module; see {result}")
                command([ROOT / "scripts/psplink-await-report.sh", report,
                         str(previous_inode), "110", "1"], result / "wait.txt", 120)
                shutil.copyfile(report, result / report.name)
                modules = command([link, "exec", "modlist"], result / "modules-after.txt", 30)
                require_retired(modules)
                require(hold.poll() is None and digest(prx) == prx_hash,
                        "USB continuity or binary integrity could not be verified")
                print(verify(report.read_text(errors="replace"), name, start, args.article_url),
                      flush=True)
        finally:
            # Stop only the host-side lifetime monitor. Do not unload a PSP
            # module or remove its files after an incomplete run.
            if hold.poll() is None:
                hold.terminate()
                hold.wait(timeout=5)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--trace", type=Path, required=True, help="Private paired HTML trace")
    parser.add_argument("--headlines-url", required=True)
    parser.add_argument("--article-url", required=True)
    parser.add_argument("--headline-stops", type=int, required=True, help="D-pad Down presses in Basic view")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build-preset-psp-validation")
    parser.add_argument("--out", type=lambda path: Path(path).resolve(), required=True,
                        help="New private directory for staging and evidence")
    parser.add_argument("--case", choices=("headlines", "search", "changed", "choice"),
                        action="append", help="Run only a named case for diagnosis")
    try:
        run(parser.parse_args())
    except (JourneyError, OSError, ValueError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f"Basic view device gate did not pass: {error}\n")
