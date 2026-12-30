"""Device evidence, not just scripted button counts, must pass the journey."""

from pathlib import Path
import runpy
import sys
import tempfile
import unittest


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
tool = runpy.run_path(str(Path(sys.path[0]) / "run-psplink-responsiveness.py"))
JourneyError = tool["JourneyError"]


class CensusTest(unittest.TestCase):
    def test_loading_scroll_needs_a_visible_moved_preview(self):
        request = "tilefinch-preview-validation: scroll=page-down y=48/200 content-end=320 requested-us=90\n"
        shown = "tilefinch-preview-published: at-us=110 y=48 complete=0\n"
        ready = "tilefinch-boot-timing: stage=interactive-ready elapsed=200us\n"
        verify = tool["preview_feedback"]
        # Synchronous presentation can log before the scroll call returns.
        self.assertEqual(verify(shown + request + ready), 20)
        for log in (request + ready, shown + ready, request + ready + shown,
                    shown.replace("y=48", "y=0") + request + ready,
                    shown.replace("110", "80") + request + ready):
            with self.assertRaises(JourneyError):
                verify(log)

    def test_receipts_and_movement_required_even_after_clean_exit(self):
        url = "https://example.test/"
        lines = ["tilefinch-input-timing: focus-hashes=0",
                 "tilefinch-input-request: step=1 buttons=0x0008 requested-us=35 sampled-us=45 wait-us=10",
                 "tilefinch-input-request: step=2 buttons=0x0200 requested-us=165 sampled-us=190 wait-us=25"]
        for step, button in enumerate([2, 8, 512, 2, 1, 512, 512, 512, 256]):
            lines.append(f"tilefinch-input-script-edge: step={step} buttons={button:#06x} "
                         f"receiver=main ready=0 at-us={step * 100}")
        for action in [4, 6, 4, 4, 3]:
            lines.append(f"tilefinch-focus-feedback: action={action} shown=1 visible=1 elapsed=500us rect=0,0,12,12")
        for action in [17, 17, 17, 17, 16]:
            lines.append(f"tilefinch-scroll-feedback: action={action} elapsed=700us first-visible=600us")
        for mark, y in zip("pair held reverse scroll burst back".split(), (20, 20, 20, 40, 80, 60)):
            lines.append(f"tilefinch-input-page: mark={mark} generation=1 loaded=1 "
                         f"resources-pending=0 scroll={y} url={url}")
        lines += ["tilefinch-input-focus-target: mark=held kind=1 index=3 indicator=browser",
                  "tilefinch-input-focus-target: mark=reverse kind=1 index=2 indicator=browser",
                  "tilefinch-input-focus-target: mark=scroll kind=1 index=2 indicator=browser",
                  "tilefinch-input-focus-target: mark=burst kind=1 index=2 indicator=browser",
                  "tilefinch-input-focus-target: mark=back kind=1 index=2 indicator=browser",
                  "tilefinch-trace-replay-io: mark=back opens=1 reads=1 bytes=500 us=20",
                  "tilefinch-input-script: outcome=complete steps=22/22",
                  "tilefinch-log: finish outcome=clean-exit healthy=1", ""]
        log = "\n".join(lines)
        verify = tool["verify"]
        result = verify("engine: tilefinch-script-breaker: reason=time consecutive=1\n" + log, url)
        self.assertFalse(result["checks"])
        self.assertEqual(result["script_breakers"], ["time"])
        for mark in ("scroll", "burst", "back"):
            key = f"mark={mark} kind=1 index=2"
            with self.subTest(mark=mark):
                self.assertTrue(verify(log.replace(key, key + "0"), url)["checks"])
                self.assertTrue(verify(log.replace(key, "missing"), url)["checks"])
        with self.assertRaisesRegex(JourneyError, "stalled at 3/22"):
            verify(log.replace("outcome=complete steps=22", "outcome=stalled steps=3"), url)
        for missing in ["step=2 buttons=0x0200 requested", "buttons=0x0100", "focus-hashes=0",
                        "mark=held generation=1", "outcome=complete", "healthy=1"]:
            with self.subTest(missing=missing), self.assertRaises(JourneyError):
                verify(log.replace(missing, "missing"), url)
        for broken in [log.replace("scroll=60", "scroll=80"), log.replace("index=2", "index=3"),
                       log.replace("action=6", "action=4"), log.replace("bytes=500", "bytes=0"),
                       log.replace("sampled-us=190 wait-us=25", "sampled-us=890 wait-us=725"),
                       log.replace("sampled-us=45 wait-us=10", "sampled-us=645 wait-us=610"),
                       log.replace("action=16", "action=17")]:
            self.assertTrue(verify(broken, url)["checks"])

    def test_stage_only_replay_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            capture = root / "example/capture"
            capture.mkdir(parents=True)
            (capture.parent / "meta.json").write_text('{"url":"https://example.test/"}')
            (capture / "trace.meta").write_text("record-count=1\ncapture-complete=yes\n")
            for filename in ("0000.meta", "0000.body", "0000.request", "other.txt"):
                (capture / filename).write_text("fixture")
            stage = root / "stage"
            stage.mkdir()
            tool["prepare_case"](stage, root, "example")
            self.assertEqual({p.name for p in (stage / "example").iterdir()},
                             {"trace.meta", "0000.meta", "0000.body", "0000.request"})
            self.assertIn("profile=realistic\n", (stage / "boot.cfg").read_text())
            self.assertIn(b"POLICY\t1\t0\n", (stage / "profile.cfg").read_bytes())
            control = root / "control"
            control.mkdir()
            tool["prepare_case"](control, root, "example", javascript=False)
            self.assertIn(b"POLICY\t0\t0\n", (control / "profile.cfg").read_bytes())
            with self.assertRaises(JourneyError):
                tool["prepare_case"](stage, root, "../example")
            with self.assertRaisesRegex(JourneyError, "Invalid replay name"):
                tool["prepare_case"](stage, root, "none")

    def test_incomplete_trace(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            capture = root / "example/capture"
            capture.mkdir(parents=True)
            (capture.parent / "meta.json").write_text('{"url":"https://example.test/"}')
            (capture / "trace.meta").write_text("record-count=1\ncapture-complete=no\n")
            (root / "stage").mkdir()
            with self.assertRaisesRegex(JourneyError, "Incomplete"):
                tool["prepare_case"](root / "stage", root, "example")

    def test_boundary_and_superseded_are_not_successes(self):
        data = tool["feedback"]("""
tilefinch-scroll-feedback: action=8 elapsed=400us first-visible=400us y=10/10 noop=1
tilefinch-scroll-feedback: action=8 elapsed=800us first-visible=500us superseded=1 visible-source=replacement
tilefinch-scroll-feedback: action=8 elapsed=700us first-visible=300us y=8/10
tilefinch-focus-first-visible: action=4 elapsed=600us native=1
tilefinch-focus-feedback-incomplete: action=4 reason=superseded
tilefinch-focus-feedback: action=4 shown=1 visible=1 elapsed=900us rect=10,10,20,20
""")
        self.assertEqual(data["focus"], [[900, 900]])
        self.assertEqual(data["superseded_focus_previews"], [["4", 600]])
        self.assertEqual(data["scroll"], [[300, 700]])
        self.assertEqual(data["noop"], 1)
        self.assertEqual(data["superseded"], 2)

    def test_paired_superseded_scroll_counts_once(self):
        data = tool["feedback"]("""
tilefinch-focus-feedback-incomplete: action=17 reason=superseded
tilefinch-scroll-feedback: action=17 elapsed=700us first-visible=300us y=8/10
tilefinch-scroll-feedback: action=17 elapsed=800us first-visible=500us superseded=1 visible-source=replacement
""")
        self.assertEqual(data["scroll"], [[300, 700]])
        self.assertEqual(data["superseded"], 1)

    def test_offscreen_focus_is_not_visible_feedback(self):
        data = tool["feedback"]("""
tilefinch-focus-feedback: action=4 shown=1 visible=1 elapsed=10us rect=-10000,0,1,1
tilefinch-focus-feedback: action=4 shown=1 visible=1 elapsed=20us rect=0,-32,20,32
tilefinch-focus-feedback: action=4 shown=1 visible=1 elapsed=30us rect=480,2,20,10
tilefinch-focus-feedback: action=4 shown=1 visible=1 elapsed=40us rect=-4,0,20,32
""")
        self.assertEqual(data["focus"], [[40, 40]])
        self.assertEqual(len(data["unconfirmed_focus"]), 3)

    def test_first_visible_is_not_completion(self):
        data = tool["feedback"]("""
tilefinch-focus-first-visible: action=4 elapsed=5000us native=1
tilefinch-focus-feedback: action=4 shown=1 visible=1 elapsed=33000us
tilefinch-scroll-feedback: action=preview presses=1 first-visible=8000us
tilefinch-scroll-feedback: action=completion elapsed=97000us first-visible=23000us
""")
        self.assertEqual(data["focus"], [[5000, 33000]])
        self.assertEqual(data["scroll"], [[23000, 97000]])
        self.assertEqual(data["previews"], [8000])
        with self.assertRaises(JourneyError):
            tool["feedback"]("tilefinch-focus-first-visible: action=4 elapsed=5000us\n")
        with self.assertRaises(JourneyError):
            tool["feedback"]("tilefinch-scroll-feedback: action=17 elapsed=75us first-visible=85us")

    def test_no_synthetic_visibility_for_authored_ring(self):
        data = tool["feedback"]("""
tilefinch-focus-feedback: action=4 shown=1 visible=0 elapsed=10000us
tilefinch-focus-first-visible: action=6 elapsed=5000us native=1
tilefinch-focus-feedback: action=6 shown=1 visible=0 elapsed=20000us
""")
        self.assertEqual(data["focus"], [[5000, 20000]])
        self.assertEqual(data["unconfirmed_focus"], [["4", 10000]])


if __name__ == "__main__":
    unittest.main()
