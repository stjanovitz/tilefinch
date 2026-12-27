#!/usr/bin/env python3
"""Offline contract tests for the Basic view physical-device release gate."""

from pathlib import Path
import runpy
import sys
import tempfile
import unittest


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
gate = runpy.run_path(str(Path(__file__).resolve().parents[1]
                          / "scripts/run-psplink-basic-view.py"))
JourneyError = gate["JourneyError"]
START = "https://news.example.test/top"
ARTICLE = "https://news.example.test/article"
SEARCH, RESULTS = gate["SEARCH"], gate["RESULTS"]
TERMINAL = ("tilefinch-input-script: outcome=complete steps=1/2\n"
            "tilefinch-log: finish outcome=clean-exit healthy=1\n")


def receipt(mark, generation, scroll, url, focus=None, index=1):
    lines = (f"tilefinch-input-page: mark={mark} generation={generation} loaded=1 "
             f"resources-pending=0 scroll={scroll} url={url}\n")
    if focus is not None:
        kind, identity, href = focus
        lines += (f"tilefinch-input-chrome: mark={mark} visible=1 loading=0 reader=0 basic=1\n"
                  f"tilefinch-input-focus-target: mark={mark} kind={kind} index={index} "
                  f"indicator=browser id={identity} class= url={href}\n")
    return lines


class BasicDeviceGateTests(unittest.TestCase):
    def test_psplink_module_list_must_not_contain_live_tilefinch(self):
        with self.assertRaisesRegex(JourneyError, "No PSPLink"):
            gate["require_retired"]("")
        gate["require_retired"]("UID: 0x12345678 Attr: 0000 - Name: psplink\r\n")
        with self.assertRaisesRegex(JourneyError, "still running"):
            gate["require_retired"]("UID: 0x12345678 Attr: 0000 - Name: Tilefinch\r\n")

    def test_headline_requires_cross_document_identity_and_scroll(self):
        link = (1, "", "/article")
        first = receipt("headline", 1, 517, START, link)
        opened = receipt("article", 2, 0, ARTICLE)
        returned = receipt("headline-back", 3, 517, START, link)
        gate["verify"](first + opened + returned + TERMINAL, "headlines", START, ARTICLE)
        for wrong in (
            receipt("article", 1, 0, START + "#article") + returned,
            opened + returned.replace("scroll=517", "scroll=500"),
            opened + returned.replace("url=/article", "url=/other"),
            opened + returned.replace("basic=1", "basic=0"),
            opened + returned + returned,
        ):
            with self.subTest(wrong=wrong), self.assertRaises(JourneyError):
                gate["verify"](first + wrong + TERMINAL, "headlines", START, ARTICLE)
        with self.assertRaises(JourneyError):
            gate["verify"](first + opened + returned, "headlines", START, ARTICLE)

    def test_draft_requires_really_editing_the_restored_field(self):
        field = (2, "tilefinch-extracted-query", "")
        original = receipt("query", 1, 0, SEARCH, field)
        first = receipt("submitted", 2, 0, RESULTS + "psp")
        returned = receipt("query-back", 3, 0, SEARCH, field)
        second = receipt("edited", 4, 0, RESULTS + "pspp")
        gate["verify"](original + first + returned + second + TERMINAL, "search", START, ARTICLE)
        for wrong in (
            returned + second.replace("q=pspp", "q=p"),
            returned.replace("tilefinch-extracted-query", "query") + second,
            returned.replace("generation=3", "generation=2") + second,
        ):
            with self.subTest(wrong=wrong), self.assertRaises(JourneyError):
                gate["verify"](original + first + wrong + TERMINAL, "search", START, ARTICLE)

    def test_changed_results_require_the_moved_story_and_no_replacement_focus(self):
        index, story = gate["INDEX"], gate["STORY"]
        link = (1, "tilefinch-extracted-story", "/story")
        before = receipt("original", 1, 0, index, link, 0)
        first = receipt("story-first", 2, 0, story)
        moved = receipt("moved", 3, 700, index, link, 1)
        second = receipt("story-second", 4, 0, story)
        replaced = receipt("replaced", 5, 0, index) + (
            "tilefinch-input-chrome: mark=replaced basic=1\n"
            "tilefinch-input-pointer: mark=replaced x=0 y=0 focus-kind=0 node=\n")
        log = before + first + moved + second + replaced + TERMINAL
        gate["verify"](log, "changed", START, ARTICLE)
        for wrong in (
            log.replace("scroll=700", "scroll=0"),
            log.replace("focus-kind=0", "focus-kind=1"),
            log.replace("generation=4", "generation=3"),
        ):
            with self.subTest(wrong=wrong), self.assertRaises(JourneyError):
                gate["verify"](wrong, "changed", START, ARTICLE)

    def test_choice_requires_the_same_submitted_value_after_back(self):
        choice, result = gate["CHOICE"], gate["CHOICE_RESULT"]
        area = (2, "tilefinch-extracted-area", "")
        send = (2, "tilefinch-extracted-send", "")
        original = receipt("area", 1, 0, choice, area) + receipt("send", 1, 0, choice, send)
        first = receipt("choice-first", 2, 0, result)
        back = receipt("choice-back", 3, 0, choice, send)
        second = receipt("choice-second", 4, 0, result)
        gate["verify"](original + first + back + second + TERMINAL, "choice", START, ARTICLE)
        with self.assertRaises(JourneyError):
            gate["verify"](original + first + back + second.replace("area=national", "area=local")
                           + TERMINAL, "choice", START, ARTICLE)

    def test_trace_requires_both_anonymous_linked_response_bodies(self):
        with tempfile.TemporaryDirectory() as directory:
            trace = Path(directory)
            (trace / "trace.meta").write_text("capture-complete=yes\nrecord-count=2\norigin-ms=1\n")
            for index, (url, body) in enumerate((
                    (START, b'<a href="/article">Read the article</a>'),
                    (ARTICLE, b"<main>Article body</main>"))):
                (trace / f"{index:04}.body").write_bytes(body)
                (trace / f"{index:04}.meta").write_text(
                    f"url={url}\neffective-url={url}\nmethod=GET\nsuccess=1\nstatus=200\n"
                    f"content-type=text/html\nlength={len(body)}\n")
            self.assertEqual(len(gate["paired_documents"](trace, START, ARTICLE)[0]), 2)
            start = trace / "0000.body"
            start.write_bytes(start.read_bytes().replace(b"/article", b"/another"))
            with self.assertRaisesRegex(JourneyError, "does not link"):
                gate["paired_documents"](trace, START, ARTICLE)
            start.write_bytes(start.read_bytes().replace(b"/another", b"/article"))
            article = trace / "0001.meta"
            article.write_text(article.read_text() + "request-cookie-bytes=12\n")
            with self.assertRaisesRegex(JourneyError, "anonymous"):
                gate["paired_documents"](trace, START, ARTICLE)


if __name__ == "__main__":
    unittest.main()
