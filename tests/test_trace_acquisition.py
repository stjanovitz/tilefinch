#!/usr/bin/env python3
"""Hermetic tests for the digest-pinned trace acquisition boundary."""

from __future__ import annotations

import hashlib
import importlib.util
import json
import re
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
TOOL_PATH = ROOT / "benchmarks" / "acquire-trace-plan.py"
SPEC = importlib.util.spec_from_file_location("trace_acquisition", TOOL_PATH)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError("cannot load trace acquisition module")
ACQUIRE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ACQUIRE)


def _optional_test_binary(index: int, expected_name: str) -> Path | None:
    if len(sys.argv) <= index:
        return None
    candidate = Path(sys.argv[index])
    if (
        not candidate.name.startswith(expected_name)
        or not candidate.is_file()
        or not os.access(candidate, os.X_OK)
    ):
        return None
    return candidate.resolve()


RECORDER_BINARY = _optional_test_binary(1, "psp-browser-trace-acquire")
NATIVE_INVENTORY_BINARY = _optional_test_binary(
    2, "psp-browser-trace-inventory"
)


FAKE_RECORDER = r'''#!/usr/bin/env python3
import argparse
import os
import sys
from pathlib import Path

FORBIDDEN = (
    "HTTP_PROXY", "http_proxy", "HTTPS_PROXY", "https_proxy",
    "ALL_PROXY", "all_proxy", "NO_PROXY", "no_proxy", "NETRC",
    "CURL_HOME", "TILEFINCH_TRACE_RAW_COOKIES",
    "TILEFINCH_DIAGNOSTIC_MOBILE_SAFARI",
)
if any(name in os.environ for name in FORBIDDEN):
    raise SystemExit(91)

parser = argparse.ArgumentParser()
parser.add_argument("--method", required=True)
parser.add_argument("--url", required=True)
parser.add_argument("--output", type=Path, required=True)
parser.add_argument("--max-bytes", required=True)
parser.add_argument("--timeout-ms", required=True)
parser.add_argument("--origin", default="")
args = parser.parse_args()

marker = os.environ.get("FAKE_RECORDER_MARKER")
if marker:
    with open(marker, "a", encoding="utf-8") as stream:
        stream.write(args.method + " " + args.url + (" Origin=" + args.origin if args.origin else "") + "\n")
mode = os.environ.get("FAKE_RECORDER_MODE", "ok")
if mode == "fail-head" and args.method == "HEAD":
    raise SystemExit(17)

args.output.mkdir(mode=0o700)
body = b"decoded response bytes"
if mode == 'origin-body':
    body = args.origin.encode('ascii') or body
if args.method == "HEAD":
    body = b"not allowed" if mode == "head-body" else b""

value = 0xCBF29CE484222325
for byte in body:
    value ^= byte
    value = (value * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF

headers = ["date: Wed, 21 Oct 2015 07:28:00 GMT"]
cookies = []
if args.method == "GET":
    headers.extend([
        "content-encoding: gzip",
        "location: https://redirect.example.test/not-followed",
    ])
    cookies = [
        "set-cookie-0=sid=xxxx; Path=/; Secure; HttpOnly; SameSite=Lax; "
        "Expires=Wed, 21 Oct 2099 07:28:00 GMT",
        "set-cookie-url-0=" + args.url,
    ]

meta = {
    "psp-http-trace": "13",
    "cookie-values": "redacted",
    "method": args.method,
    "url": args.url,
    "logical-request-url": args.url,
    "success": "1",
    "async-delay-pumps": "0",
    "external-cancel": "0",
    "transport-timeout": "0",
    "redirect-origin-tainted": "0",
    "error": "",
    "request-body-length": "0",
    "request-body-hash": "cbf29ce484222325",
    "request-content-type": "",
    "request-cookie-bytes": "0",
    "request-has-cf-clearance": "0",
    "request-cookie-provenance-count": "0",
    "request-cookie-provenance-complete": "1",
    "request-cookie-provenance-evictions": "0",
    "request-extra-header-bytes": "0",
    "request-extra-header-shape": "@cache=0;",
    "request-allow-http-errors": "1",
    "request-enforce-cors": "0",
    "request-redirect-same-origin-only": "0",
    "request-cors-cached-response-validated": "0",
    "request-if-none-match": "",
    "request-if-modified-since": "",
    "request-referer": "",
    "request-origin": args.origin if mode != "wrong-origin" else "https://wrong.example.test",
    "request-accept": "",
    "request-sec-fetch-dest": "",
    "request-sec-fetch-mode": "",
    "request-sec-fetch-site": "",
    "request-send-client-hints": "0",
    "request-client-hint-tokens": "",
    "request-client-hint-origin": "",
    "request-send-low-client-hints": "0",
    "request-sec-fetch-user": "0",
    "request-upgrade-insecure": "0",
    "request-user-agent": "Tilefinch acquisition test",
    "request-diagnostic-mobile-safari": "0",
    "request-credentials": "0",
    "request-credential-origin": "",
    "request-initiator-url": "",
    "request-referrer-source": "",
    "request-referrer-policy": "",
    "status": "302" if args.method == "GET" else "204",
    "length": str(len(body)),
    "response-body-hash": f"{value:016x}",
    "effective-url": args.url,
    "content-type": "text/plain",
    "etag": "",
    "last-modified": "",
    "cf-mitigated": "0",
    "accept-ch": "",
    "critical-ch": "",
    "server": "fixture",
    "cf-ray": "",
    "response-referrer-policy-metadata-valid": "1",
    "response-referrer-policy-present": "0",
    "response-referrer-policy": "",
    "response-security-headers-truncated": "0",
    "response-security-metadata": "1,0,0,0,0,0,0,0,0,0,0,0,0,0,0",
    "response-security-allow-origin": "",
    "response-header-count": str(len(headers)),
    "set-cookie-count": "1" if cookies else "0",
    "set-cookies-truncated": "0",
}
if mode == "old-version":
    meta["psp-http-trace"] = "9"
lines = [f"{key}={value}" for key, value in meta.items()]
lines.extend(f"response-header-{index}={header}" for index, header in enumerate(headers))
lines.extend(cookies)
(args.output / "0000.meta").write_text("\n".join(lines) + "\n", encoding="utf-8")
(args.output / "0000.body").write_bytes(body)
if mode == "partial":
    trace_info = "psp-http-trace-clock=1\norigin-ms=9000\nrecord-count=2\n"
else:
    trace_info = (
        "psp-http-trace-clock=1\norigin-ms=9000\n"
        "capture-complete=yes\nrecord-count=1\n"
    )
(args.output / "trace.meta").write_text(trace_info, encoding="utf-8")
'''

FAKE_NATIVE_INVENTORY = r'''#!/usr/bin/env python3
import argparse
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--response-keyed", type=Path, required=True)
parser.add_argument("--expect-records", type=int, required=True)
args = parser.parse_args()
values = {}
for line in (args.response_keyed / "trace.meta").read_text(encoding="utf-8").splitlines():
    if "=" in line:
        key, value = line.split("=", 1)
        values[key] = value
if values.get("capture-complete") != "yes" or int(values.get("record-count", "-1")) != args.expect_records:
    raise SystemExit(1)
print(f"trace-inventory-ok mode=response-keyed records={args.expect_records}")
'''

MUTATING_NATIVE_INVENTORY = r'''#!/usr/bin/env python3
import argparse
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--response-keyed", type=Path, required=True)
parser.add_argument("--expect-records", type=int, required=True)
args = parser.parse_args()
values = {}
for line in (args.response_keyed / "trace.meta").read_text(encoding="utf-8").splitlines():
    if "=" in line:
        key, value = line.split("=", 1)
        values[key] = value
if values.get("capture-complete") != "yes" or int(values.get("record-count", "-1")) != args.expect_records:
    raise SystemExit(1)
print(
    f"trace-inventory-ok mode=response-keyed records={args.expect_records}",
    flush=True,
)
if args.expect_records > 1:
    body = args.response_keyed / "0000.body"
    body.write_bytes(body.read_bytes() + b"mutated-after-native-inventory\n")
'''

MUTATING_CLOSURE_NODE = r'''#!/usr/bin/env python3
import os
import subprocess
import sys
from pathlib import Path

payload = sys.stdin.buffer.read()
completed = subprocess.run(
    [os.environ["TILEFINCH_TEST_REAL_NODE"], *sys.argv[1:]],
    check=False,
    input=payload,
    stdout=subprocess.PIPE,
    stderr=subprocess.PIPE,
)
sys.stdout.buffer.write(completed.stdout)
sys.stdout.buffer.flush()
sys.stderr.buffer.write(completed.stderr)
sys.stderr.buffer.flush()
if completed.returncode != 0:
    raise SystemExit(completed.returncode)
if len(sys.argv) > 1 and Path(sys.argv[1]).name == "verify-trace-acquisition.js":
    try:
        merged = Path(sys.argv[sys.argv.index("--merged") + 1])
    except (ValueError, IndexError):
        raise SystemExit(92)
    body = merged / "0000.body"
    body.write_bytes(body.read_bytes() + b"mutated-after-route-closure\n")
'''


def _stub_cache_root() -> Path | None:
    """A per-user directory that outlives one test run, for the constant
    stub executables.

    The first execution of a newly written executable is authorized by one
    system-wide macOS scanner whose latency grows under load: about 0.2 s
    idle, more when other first executions are queued.  (It was never shown
    to reach the tooling's 120 s subprocess cap.  The 120 s failures once
    attributed to it were an inherited standard input; see _run.)  Keeping
    each stub at a content-addressed
    path means a given stub text is written, and therefore assessed, once per
    machine rather than once per run.  The scanner itself is untouched.

    The directory is private to this user (0700, owned by us); anything else
    at that path is ignored in favour of a per-run temporary directory."""
    override = os.environ.get("TILEFINCH_TEST_STUB_CACHE")
    root = Path(override) if override else (
        Path(tempfile.gettempdir()) / f"tilefinch-test-stubs-{os.getuid()}"
    )
    try:
        root.mkdir(mode=0o700, exist_ok=True)
        info = root.lstat()
        if (
            not root.is_dir() or root.is_symlink()
            or info.st_uid != os.getuid() or info.st_mode & 0o077
        ):
            return None
    except OSError:
        return None
    return root


class TraceAcquisitionTests(unittest.TestCase):
    # The stub executables are constant read-only fixtures.  They live at
    # content-addressed paths in a per-user cache that survives the run (see
    # _stub_cache_root) so a stub is first-executed once per machine, with a
    # per-class temporary directory as the fallback.  Isolation is unchanged:
    # every trace, output, and marker still lives under a private per-test
    # directory, and a cached stub is reused only when its bytes match.
    @classmethod
    def setUpClass(cls) -> None:
        cls.tools = tempfile.TemporaryDirectory(
            prefix="tilefinch-trace-acquisition-tools-"
        )
        cls.stub_cache = _stub_cache_root()
        cls.recorder = cls._stub("fake-recorder.py", FAKE_RECORDER)
        cls.mutating_inventory = cls._stub(
            "mutating-native-inventory.py", MUTATING_NATIVE_INVENTORY
        )
        cls.mutating_node_directory = cls._stub(
            "mutating-node-bin/node", MUTATING_CLOSURE_NODE
        ).parent
        if NATIVE_INVENTORY_BINARY is None:
            cls.native_inventory = cls._stub(
                "fake-native-inventory.py", FAKE_NATIVE_INVENTORY
            )
        else:
            cls.native_inventory = NATIVE_INVENTORY_BINARY

    @classmethod
    def tearDownClass(cls) -> None:
        cls.tools.cleanup()

    @classmethod
    def _stub(cls, relative: str, source: str) -> Path:
        data = source.encode("utf-8")
        digest = hashlib.sha256(data).hexdigest()[:24]
        if cls.stub_cache is not None:
            path = cls.stub_cache / digest / relative
            try:
                if path.is_file() and not path.is_symlink():
                    info = path.lstat()
                    if (
                        info.st_uid == os.getuid()
                        and not info.st_mode & 0o077
                        and path.read_bytes() == data
                    ):
                        return path
                # mkdir(parents=True) applies the mode to the leaf only, so
                # create each level explicitly to keep the whole tree 0700.
                directory = cls.stub_cache / digest
                directory.mkdir(mode=0o700, exist_ok=True)
                for part in Path(relative).parts[:-1]:
                    directory = directory / part
                    directory.mkdir(mode=0o700, exist_ok=True)
                # Publish atomically so a concurrent run never executes a
                # partially written stub; the last writer wins with identical
                # bytes.
                staging = path.with_name(f".{path.name}.{os.getpid()}")
                staging.write_bytes(data)
                staging.chmod(0o700)
                os.replace(staging, path)
                return path
            except OSError:
                pass
        path = Path(cls.tools.name) / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        path.chmod(0o700)
        return path

    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory(
            prefix="tilefinch-trace-acquisition-"
        )
        self.root = Path(self.temporary.name)
        self.source = self.root / "source"
        recorder_environment = os.environ.copy()
        for name in (
            "HTTP_PROXY", "http_proxy", "HTTPS_PROXY", "https_proxy",
            "ALL_PROXY", "all_proxy", "NO_PROXY", "no_proxy", "NETRC",
            "CURL_HOME", "TILEFINCH_TRACE_RAW_COOKIES",
            "TILEFINCH_DIAGNOSTIC_MOBILE_SAFARI",
        ):
            recorder_environment.pop(name, None)
        completed = subprocess.run(
            [
                str(self.recorder),
                "--method", "GET",
                "--url", "https://source.example.test/",
                "--output", str(self.source),
                "--max-bytes", "4096",
                "--timeout-ms", "1000",
            ],
            check=False,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            env=recorder_environment,
        )
        if completed.returncode != 0:
            raise RuntimeError(f"cannot construct source fixture: {completed.stderr!r}")
        (self.source / "trace.meta").write_text(
            "psp-http-trace-clock=1\n"
            "origin-ms=123456789\n"
            "capture-complete=yes\n"
            "record-count=1\n",
            encoding="utf-8",
        )
        self.marker = self.root / "recorder.calls"
        self.requests = [
            self._request("GET", "https://assets.example.test/a.css", "style"),
            self._request("HEAD", "https://media.example.test/b.js", "script"),
        ]
        self.diagnostic, self.contract = self._write_authority(self.requests)

    def tearDown(self) -> None:
        self.temporary.cleanup()

    @staticmethod
    def _request(method: str, url: str, resource_type: str) -> dict[str, object]:
        return {
            "method": method,
            "url": url,
            "url_sha256": hashlib.sha256(url.encode("utf-8")).hexdigest(),
            "resource_types": [resource_type],
            "occurrences": 1,
        }

    def _write_authority(
        self, requests: list[dict[str, object]], *, mode: str = ACQUIRE.PLAN_MODE
    ) -> tuple[Path, Path]:
        source_sha, _source_bytes = ACQUIRE.trace_digest(
            self.source, 1024 * 1024
        )
        entries: list[dict[str, object]] = []
        for request in requests:
            resource_types = request["resource_types"]
            occurrences = request["occurrences"]
            assert isinstance(resource_types, list)
            assert isinstance(occurrences, int)
            for occurrence in range(occurrences):
                resource_type = resource_types[occurrence % len(resource_types)]
                entries.append(
                    {
                        "classification": "unmatched",
                        "method": request["method"],
                        "resource_type": resource_type,
                        "url": request["url"],
                        "url_sha256": request["url_sha256"],
                        "url_truncated": False,
                    }
                )
        diagnostic_origins = [
            ACQUIRE._url_authority(entry["url"], "test diagnostic URL")[1]
            for entry in entries
        ]
        unexpected_requests = {
            "total": len(entries),
            "retained": len(entries),
            "truncated": 0,
            "overflow": False,
            "multiset_sha256": ACQUIRE._diagnostic_multiset_digest(entries),
            "by_method": ACQUIRE._bounded_diagnostic_counter(
                entry["method"] for entry in entries
            ),
            "by_resource_type": ACQUIRE._bounded_diagnostic_counter(
                entry["resource_type"] for entry in entries
            ),
            "by_origin": ACQUIRE._bounded_diagnostic_counter(diagnostic_origins),
            "entries": entries,
        }
        diagnostic = self.root / "diagnostic.json"
        diagnostic.write_text(
            json.dumps(
                {
                    "trace_sha256": source_sha,
                    "capture_transport": "cdp-response-keyed",
                    "replay_environment": {"origin_ms": 123456789},
                    "replay_ledger": {
                        "mode": "cdp-response-keyed",
                        "records": 1,
                        "claimed": 1,
                        "requests": len(entries) + 1,
                        "matched": 1,
                        "served": 1,
                        "rejected": 0,
                        "unmatched": len(entries),
                        "conflicts": 0,
                        "invalid": 0,
                        "claimed_routes": [0],
                        "route_selection_version": ACQUIRE.REFERENCE_ROUTE_SELECTION,
                        "occurrence_claims": 0,
                        "reusable_claims": 1,
                        "occurrence_exhausted": 0,
                        "unexpected_requests": unexpected_requests,
                    },
                    "acquisition_plan": {
                        "mode": mode,
                        "complete": True,
                        "request_count": len(requests),
                        "unplannable": 0,
                        "requests": requests,
                    },
                    **({"browser_request_origins": {
                        "version": "unmatched-request-origin-v1",
                        "overflow": False,
                        "conflicts": False,
                        "entries": [{
                            "method": request["method"],
                            "url": request["url"],
                            "request_origin": request["request_origin"],
                        } for request in requests],
                    }} if mode == ACQUIRE.ORIGIN_PLAN_MODE else {}),
                    **({"browser_request_origins": {
                        "version": "unmatched-request-origin-v2", "overflow": False,
                        "total": len(entries),
                        "entries": sorted([{
                            "method": request["method"], "url": request["url"],
                            "request_origin": request["request_origin"],
                            "resource_type": resource_type,
                            "occurrences": sum(1 for i in range(request["occurrences"])
                                if request["resource_types"][i % len(request["resource_types"])] == resource_type),
                        } for request in requests for resource_type in request["resource_types"]],
                            key=lambda row:(row["method"], row["url"], row["request_origin"], row["resource_type"])),
                    }} if mode == ACQUIRE.VARIANT_PLAN_MODE else {}),
                },
                sort_keys=True,
                separators=(",", ":"),
            ),
            encoding="utf-8",
        )
        origins = sorted(
            {
                ACQUIRE._url_authority(item["url"], "test URL")[1]
                for item in requests
            }
        )
        contract_data = {
            "schema": 1,
            "name": "hermetic-test",
            "diagnostic_sha256": hashlib.sha256(
                diagnostic.read_bytes()
            ).hexdigest(),
            "allowlist_sha256": ACQUIRE._allowlist_digest(requests, mode),
            "source_trace_sha256": source_sha,
            "source_record_count": 1,
            "source_origin_ms": 123456789,
            "request_count": len(requests),
            "max_response_bytes": 4096,
            "timeout_ms": 1000,
            "max_trace_bytes": 1024 * 1024,
            "allowed_methods": ["GET", "HEAD"],
            "allowed_schemes": ["https"],
            "allowed_origins": origins,
        }
        contract = self.root / "contract.json"
        contract.write_text(
            json.dumps(contract_data, sort_keys=True, separators=(",", ":")),
            encoding="utf-8",
        )
        return diagnostic, contract

    def _environment(self, mode: str = "ok") -> dict[str, str]:
        environment = os.environ.copy()
        for name in (
            "HTTP_PROXY",
            "http_proxy",
            "HTTPS_PROXY",
            "https_proxy",
            "ALL_PROXY",
            "all_proxy",
            "NO_PROXY",
            "no_proxy",
            "NETRC",
            "CURL_HOME",
            "TILEFINCH_TRACE_RAW_COOKIES",
            "TILEFINCH_DIAGNOSTIC_MOBILE_SAFARI",
        ):
            environment[name] = "must-not-reach-recorder"
        environment["FAKE_RECORDER_MODE"] = mode
        environment["FAKE_RECORDER_MARKER"] = str(self.marker)
        return environment

    @staticmethod
    def _refresh_unexpected_evidence(diagnostic: dict[str, object]) -> None:
        ledger = diagnostic["replay_ledger"]
        assert isinstance(ledger, dict)
        summary = ledger["unexpected_requests"]
        assert isinstance(summary, dict)
        entries = summary["entries"]
        assert isinstance(entries, list)
        origins = [
            ACQUIRE._url_authority(entry["url"], "test diagnostic URL")[1]
            for entry in entries
        ]
        summary.update(
            {
                "total": len(entries),
                "retained": len(entries),
                "truncated": 0,
                "overflow": False,
                "multiset_sha256": ACQUIRE._diagnostic_multiset_digest(entries),
                "by_method": ACQUIRE._bounded_diagnostic_counter(
                    entry["method"] for entry in entries
                ),
                "by_resource_type": ACQUIRE._bounded_diagnostic_counter(
                    entry["resource_type"] for entry in entries
                ),
                "by_origin": ACQUIRE._bounded_diagnostic_counter(origins),
            }
        )
        ledger["unmatched"] = len(entries)
        ledger["requests"] = (
            ledger["matched"] + ledger["conflicts"] + ledger["invalid"] + len(entries)
        )

    def _mutated_validation(
        self,
        mutate: object,
        *,
        reauthorize_plan: bool = False,
    ) -> list[dict[str, object]]:
        diagnostic_data = json.loads(self.diagnostic.read_text(encoding="utf-8"))
        assert callable(mutate)
        mutate(diagnostic_data)
        mutated = self.root / "mutated-diagnostic.json"
        mutated.write_text(
            json.dumps(diagnostic_data, sort_keys=True, separators=(",", ":")),
            encoding="utf-8",
        )
        contract = ACQUIRE._validate_contract(self.contract).copy()
        contract["diagnostic_sha256"] = hashlib.sha256(mutated.read_bytes()).hexdigest()
        if reauthorize_plan:
            plan = diagnostic_data["acquisition_plan"]
            requests = plan["requests"]
            contract["request_count"] = len(requests)
            contract["allowlist_sha256"] = ACQUIRE._allowlist_digest(requests, plan["mode"])
            contract["allowed_origins"] = sorted(
                {
                    ACQUIRE._url_authority(request["url"], "test plan URL")[1]
                    for request in requests
                }
            )
        return ACQUIRE._validate_plan(mutated, contract)

    def _run(
        self,
        output: Path,
        mode: str = "ok",
        *,
        native_inventory: Path | None = None,
        environment_updates: dict[str, str] | None = None,
    ) -> subprocess.CompletedProcess[str]:
        environment = self._environment(mode)
        if environment_updates is not None:
            environment.update(environment_updates)
        # Every run gets a standard input that stays open and never reaches
        # end-of-file, which is what a CI runner or a parent process commonly
        # leaves behind.  The tool must not pass it to its helpers: the node
        # wrapper below reads standard input to the end, so an inherited open
        # pipe used to park it until the tool's 120 s cap and turn a security
        # assertion into an intermittent timeout, depending only on how the
        # test happened to be launched.
        hostile_input, never_written = os.pipe()
        try:
            return subprocess.run(
                [
                    sys.executable,
                    str(TOOL_PATH),
                    "--contract",
                    str(self.contract),
                    "--diagnostic",
                    str(self.diagnostic),
                    "--source-trace",
                    str(self.source),
                    "--output-trace",
                    str(output),
                    "--recorder",
                    str(self.recorder),
                    "--native-inventory",
                    str(native_inventory or self.native_inventory),
                ],
                check=False,
                text=True,
                stdin=hostile_input,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                env=environment,
            )
        finally:
            os.close(hostile_input)
            os.close(never_written)

    def test_response_cookie_accepts_trailing_empty_attribute_only(self) -> None:
        url = "https://capture.example.test/"
        meta = {
            "set-cookie-count": "1",
            "set-cookie-0": "sid=xxxx; Path=/; Secure; HttpOnly; ",
            "set-cookie-url-0": url,
        }
        ACQUIRE._validate_response_cookies(meta, url, [])
        for cookie in (
            "sid=xxxx; ; Secure",
            "sid=secret; Path=/; ",
            "sid=xxxx; Domain=other.test; ",
            "sid=xxxx; Partitioned; ",
        ):
            with self.subTest(cookie=cookie):
                meta["set-cookie-0"] = cookie
                with self.assertRaises(ACQUIRE.AcquisitionError):
                    ACQUIRE._validate_response_cookies(meta, url, [])

    def test_atomic_merge_retains_origin_and_redacted_response_cookie(self) -> None:
        source_sha, _source_bytes = ACQUIRE.trace_digest(
            self.source, 1024 * 1024
        )
        output = self.root / "merged"
        completed = self._run(output)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        summary = json.loads(completed.stdout)
        self.assertEqual(summary["record_count"], 3)
        self.assertEqual(summary["origin_ms"], 123456789)
        published_sha, published_bytes = ACQUIRE.trace_digest(
            output, 1024 * 1024
        )
        self.assertEqual(summary["trace_sha256"], published_sha)
        self.assertEqual(summary["trace_bytes"], published_bytes)
        _published_info, _published_raw, published_keys = (
            ACQUIRE._trace_inventory(output)
        )
        self.assertEqual(
            published_keys,
            {
                ("GET", "https://source.example.test/", ""),
                *((item["method"], item["url"], "") for item in self.requests),
            },
        )
        info, _raw = ACQUIRE._metadata(output / "trace.meta")
        self.assertEqual(info["capture-complete"], "yes")
        self.assertEqual(info["record-count"], "3")
        self.assertEqual(info["origin-ms"], "123456789")
        acquired, _raw = ACQUIRE._metadata(output / "0001.meta")
        self.assertEqual(acquired["status"], "302")
        self.assertEqual(acquired["effective-url"], self.requests[0]["url"])
        self.assertEqual(acquired["request-cookie-bytes"], "0")
        self.assertEqual(acquired["request-has-cf-clearance"], "0")
        self.assertEqual(acquired["request-credentials"], "0")
        self.assertEqual(
            acquired["set-cookie-0"],
            "sid=xxxx; Path=/; Secure; HttpOnly; SameSite=Lax; "
            "Expires=Wed, 21 Oct 2099 07:28:00 GMT",
        )
        self.assertEqual(acquired["set-cookie-url-0"], self.requests[0]["url"])
        self.assertIn("content-encoding: gzip", acquired.values())
        self.assertIn(
            "location: https://redirect.example.test/not-followed",
            acquired.values(),
        )
        self.assertEqual((output / "0001.body").read_bytes(), b"decoded response bytes")
        head, _raw = ACQUIRE._metadata(output / "0002.meta")
        self.assertEqual(head["method"], "HEAD")
        self.assertEqual(head["length"], "0")
        self.assertEqual((output / "0002.body").read_bytes(), b"")
        source_sha_after, _source_bytes = ACQUIRE.trace_digest(
            self.source, 1024 * 1024
        )
        self.assertEqual(source_sha_after, source_sha)
        self.assertEqual(len(self.marker.read_text(encoding="utf-8").splitlines()), 2)
        self.assertFalse(any(self.root.glob(".merged.*")))

    def test_mutating_route_closure_never_publishes_attested_bytes(self) -> None:
        source_sha, _source_bytes = ACQUIRE.trace_digest(
            self.source, 1024 * 1024
        )
        real_node = ACQUIRE._node_executable()
        wrapper_directory = self.mutating_node_directory
        output = self.root / "merged"
        completed = self._run(
            output,
            environment_updates={
                "PATH": str(wrapper_directory)
                + os.pathsep
                + os.environ.get("PATH", ""),
                "TILEFINCH_TEST_REAL_NODE": str(real_node),
            },
        )
        self.assertNotEqual(completed.returncode, 0)
        self.assertIn(
            "final staged trace changed after external validation",
            completed.stderr,
        )
        self.assertFalse(output.exists())
        self.assertFalse(any(self.root.glob(".merged.*")))
        source_sha_after, _source_bytes = ACQUIRE.trace_digest(
            self.source, 1024 * 1024
        )
        self.assertEqual(source_sha_after, source_sha)

    def test_mutating_native_inventory_never_publishes_attested_bytes(self) -> None:
        source_sha, _source_bytes = ACQUIRE.trace_digest(
            self.source, 1024 * 1024
        )
        output = self.root / "merged"
        completed = self._run(
            output, native_inventory=self.mutating_inventory
        )
        self.assertNotEqual(completed.returncode, 0)
        self.assertIn(
            "final staged trace changed after external validation",
            completed.stderr,
        )
        self.assertFalse(output.exists())
        self.assertFalse(any(self.root.glob(".merged.*")))
        source_sha_after, _source_bytes = ACQUIRE.trace_digest(
            self.source, 1024 * 1024
        )
        self.assertEqual(source_sha_after, source_sha)

    def test_recorder_failure_never_publishes_partial_output(self) -> None:
        source_sha, _source_bytes = ACQUIRE.trace_digest(
            self.source, 1024 * 1024
        )
        output = self.root / "merged"
        completed = self._run(output, "fail-head")
        self.assertNotEqual(completed.returncode, 0)
        self.assertIn("isolated recorder exited 17", completed.stderr)
        self.assertFalse(output.exists())
        self.assertFalse(any(self.root.glob(".merged.*")))
        source_sha_after, _source_bytes = ACQUIRE.trace_digest(
            self.source, 1024 * 1024
        )
        self.assertEqual(source_sha_after, source_sha)

    def test_existing_output_is_never_replaced_or_contacted(self) -> None:
        output = self.root / "merged"
        output.mkdir()
        sentinel = output / "owned-by-caller"
        sentinel.write_bytes(b"keep")
        completed = self._run(output)
        self.assertNotEqual(completed.returncode, 0)
        self.assertIn("output trace already exists", completed.stderr)
        self.assertEqual(sentinel.read_bytes(), b"keep")
        self.assertFalse(self.marker.exists())

    def test_recorder_must_finalize_exactly_one_record(self) -> None:
        output = self.root / "merged"
        completed = self._run(output, "partial")
        self.assertNotEqual(completed.returncode, 0)
        self.assertIn("finalized clock metadata", completed.stderr)
        self.assertFalse(output.exists())
        self.assertFalse(any(self.root.glob(".merged.*")))

    def test_head_body_is_rejected_before_publication(self) -> None:
        output = self.root / "merged"
        completed = self._run(output, "head-body")
        self.assertNotEqual(completed.returncode, 0)
        self.assertIn("HEAD acquisition retained a response body", completed.stderr)
        self.assertFalse(output.exists())

    def test_recorder_must_emit_current_trace_security_contract(self) -> None:
        output = self.root / "merged"
        completed = self._run(output, "old-version")
        self.assertNotEqual(completed.returncode, 0)
        self.assertIn(
            "acquired record psp-http-trace differs",
            completed.stderr,
        )
        self.assertFalse(output.exists())

    def test_digest_tamper_fails_before_recorder(self) -> None:
        self.diagnostic.write_bytes(self.diagnostic.read_bytes() + b"\n")
        completed = subprocess.run(
            [
                sys.executable,
                str(TOOL_PATH),
                "--contract",
                str(self.contract),
                "--diagnostic",
                str(self.diagnostic),
                "--source-trace",
                str(self.source),
                "--validate-only",
            ],
            check=False,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            env=self._environment(),
        )
        self.assertNotEqual(completed.returncode, 0)
        self.assertIn("diagnostic SHA-256 mismatch", completed.stderr)
        self.assertFalse(self.marker.exists())

    def test_large_viewport_evidence_keeps_authority_and_size_guards(self) -> None:
        data = json.loads(self.diagnostic.read_text())
        data['full_document'] = {'bounded_test_evidence': 'x' * (1100 * 1024)}
        self.diagnostic.write_text(json.dumps(data))
        contract = ACQUIRE._validate_contract(self.contract)
        contract['diagnostic_sha256'] = ACQUIRE._file_sha256(self.diagnostic)
        self.assertEqual(ACQUIRE._validate_plan(self.diagnostic, contract), self.requests)
        # Contracts retain their smaller ceiling; only reference evidence
        # receives the larger bound, still pinned to the approved digest.
        with self.assertRaisesRegex(ACQUIRE.AcquisitionError, 'exceeds'):
            ACQUIRE._load_json(self.diagnostic, 'contract')
        data['full_document']['bounded_test_evidence'] = 'x' * (8 * 1024 * 1024)
        self.diagnostic.write_text(json.dumps(data))
        contract['diagnostic_sha256'] = ACQUIRE._file_sha256(self.diagnostic)
        with self.assertRaisesRegex(ACQUIRE.AcquisitionError, 'exceeds'):
            ACQUIRE._validate_plan(self.diagnostic, contract)

    def test_v2_plan_is_bound_to_exact_complete_unmatched_evidence(self) -> None:
        contract = ACQUIRE._validate_contract(self.contract)
        self.assertEqual(
            ACQUIRE._validate_plan(self.diagnostic, contract),
            self.requests,
        )

        def stale_route(diagnostic: dict[str, object]) -> None:
            diagnostic["replay_ledger"]["route_selection_version"] = "ranked-occurrence-v1"

        def wrong_transport(diagnostic: dict[str, object]) -> None:
            diagnostic["capture_transport"] = "loopback"

        def wrong_ledger_mode(diagnostic: dict[str, object]) -> None:
            diagnostic["replay_ledger"]["mode"] = "response-keyed"

        def wrong_trace(diagnostic: dict[str, object]) -> None:
            diagnostic["trace_sha256"] = "0" * 64

        def wrong_record_count(diagnostic: dict[str, object]) -> None:
            diagnostic["replay_ledger"]["records"] = 2

        def wrong_origin(diagnostic: dict[str, object]) -> None:
            diagnostic["replay_environment"]["origin_ms"] = 123456790

        def incomplete_entries(diagnostic: dict[str, object]) -> None:
            summary = diagnostic["replay_ledger"]["unexpected_requests"]
            summary["total"] += 1
            summary["truncated"] = 1

        def inconsistent_counter(diagnostic: dict[str, object]) -> None:
            summary = diagnostic["replay_ledger"]["unexpected_requests"]
            summary["by_method"]["GET"] += 1

        def inconsistent_multiset(diagnostic: dict[str, object]) -> None:
            summary = diagnostic["replay_ledger"]["unexpected_requests"]
            summary["multiset_sha256"] = "0" * 64

        def non_unmatched_entry(diagnostic: dict[str, object]) -> None:
            summary = diagnostic["replay_ledger"]["unexpected_requests"]
            summary["entries"][0]["classification"] = "conflict"
            self._refresh_unexpected_evidence(diagnostic)

        def duplicate_occurrence_without_plan_count(
            diagnostic: dict[str, object]
        ) -> None:
            summary = diagnostic["replay_ledger"]["unexpected_requests"]
            summary["entries"].append(dict(summary["entries"][0]))
            self._refresh_unexpected_evidence(diagnostic)

        def impossible_claims(diagnostic: dict[str, object]) -> None:
            ledger = diagnostic["replay_ledger"]
            ledger["claimed"] = 0
            ledger["claimed_routes"] = []

        cases = (
            ("stale-route", stale_route, "route_selection_version"),
            ("wrong-transport", wrong_transport, "capture_transport"),
            ("wrong-ledger-mode", wrong_ledger_mode, "replay_ledger mode"),
            ("wrong-trace", wrong_trace, "trace_sha256"),
            ("wrong-record-count", wrong_record_count, "records does not bind"),
            ("wrong-origin", wrong_origin, "origin_ms"),
            ("truncated", incomplete_entries, "incomplete or inconsistent"),
            ("counter", inconsistent_counter, "does not exactly match"),
            ("multiset", inconsistent_multiset, "multiset SHA-256"),
            ("classification", non_unmatched_entry, "not an exact unmatched"),
            (
                "duplicate-occurrence",
                duplicate_occurrence_without_plan_count,
                "exact canonical projection",
            ),
            ("impossible-claims", impossible_claims, "route claims"),
        )
        for label, mutate, expected in cases:
            with self.subTest(label=label), self.assertRaisesRegex(
                ACQUIRE.AcquisitionError, expected
            ):
                self._mutated_validation(mutate)

        def omit_authorized_request(diagnostic: dict[str, object]) -> None:
            plan = diagnostic["acquisition_plan"]
            plan["requests"] = plan["requests"][:-1]
            plan["request_count"] = len(plan["requests"])

        with self.assertRaisesRegex(
            ACQUIRE.AcquisitionError, "exact canonical projection"
        ):
            self._mutated_validation(omit_authorized_request, reauthorize_plan=True)

    def _origin_authority(self) -> None:
        self.requests = [
            {**request, "request_origin": "https://page.example.test" if index == 0 else ""}
            for index, request in enumerate(self.requests)
        ]
        self.diagnostic, self.contract = self._write_authority(
            self.requests, mode=ACQUIRE.ORIGIN_PLAN_MODE
        )

    def _variant_authority(self):
        self.requests = [{**self._request('GET', 'https://assets.example.test/shared.js', kind),
            'request_origin': origin, 'occurrences': count}
            for origin, kind, count in [('', 'script', 2),
                ('https://other.example.test', 'script', 1),
                ('https://page.example.test', 'fetch', 3)]]
        self.diagnostic, self.contract = self._write_authority(
            self.requests, mode=ACQUIRE.VARIANT_PLAN_MODE)

    def test_origin_variants_are_independently_acquired_and_replayable(self):
        self._variant_authority()
        contract = ACQUIRE._validate_contract(self.contract)
        self.assertEqual(ACQUIRE._validate_plan(self.diagnostic, contract), self.requests)
        output = self.root / 'variants'
        completed = self._run(output)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        self.assertEqual(self.marker.read_text().splitlines(), [
            'GET https://assets.example.test/shared.js',
            'GET https://assets.example.test/shared.js Origin=https://other.example.test',
            'GET https://assets.example.test/shared.js Origin=https://page.example.test'])
        for i, request in enumerate(self.requests, 1):
            meta, _ = ACQUIRE._metadata(output / f'{i:04d}.meta')
            self.assertEqual(meta['request-origin'], request['request_origin'])

    def test_origin_variant_evidence_cannot_be_omitted_duplicated_or_reassigned(self):
        self._variant_authority()
        def mutate(diagnostic, case):
            evidence = diagnostic['browser_request_origins']
            rows = evidence['entries']
            if case == 'missing': rows.pop()
            elif case == 'duplicate': rows.append(dict(rows[0]))
            elif case == 'order': rows.reverse()
            elif case == 'count': rows[0]['occurrences'] += 1
            elif case == 'type': rows[0]['resource_type'] = 'image'
            elif case == 'origin': rows[0]['request_origin'] = 'https://invented.example.test'
            elif case == 'opaque': rows[0]['request_origin'] = 'null'
            elif case == 'overflow': evidence['overflow'] = True
            elif case == 'total': evidence['total'] += 1
        for case in ('missing', 'duplicate', 'order', 'count', 'type', 'origin',
                     'opaque', 'overflow', 'total'):
            with self.subTest(case=case), self.assertRaises(ACQUIRE.AcquisitionError):
                self._mutated_validation(lambda d: mutate(d, case), reauthorize_plan=True)

    def test_new_origin_can_extend_retained_url_without_changing_old_variant(self):
        self.requests = [{**self._request('GET', 'https://source.example.test/', 'fetch'),
            'request_origin': origin}
            for origin in ('https://other.example.test', 'https://page.example.test')]
        self.diagnostic, self.contract = self._write_authority(
            self.requests, mode=ACQUIRE.VARIANT_PLAN_MODE)
        output = self.root / 'extended-origin'
        completed = self._run(output, 'origin-body')
        self.assertEqual(completed.returncode, 0, completed.stderr)
        self.assertEqual((output / '0000.meta').read_bytes(), (self.source / '0000.meta').read_bytes())
        self.assertEqual((output / '0000.body').read_bytes(), (self.source / '0000.body').read_bytes())
        for index, request in enumerate(self.requests, 1):
            self.assertEqual((output / f'{index:04d}.body').read_bytes(),
                             request['request_origin'].encode('ascii'))
        self.assertTrue(ACQUIRE._already_retained(self.requests[0],
            ACQUIRE._trace_inventory(output)[2]))
        self.assertTrue(ACQUIRE._already_retained({'method':'GET', 'url':'https://source.example.test/'},
            ACQUIRE._trace_inventory(output)[2]))

    def test_javascript_variant_evidence_matches_python_authority(self):
        script = r'''
const c=require(process.argv[1]),a=require(process.argv[2]);
const d=c.createRequestDiagnostics(),o=a.createOriginEvidence({variants:true});
for(const [origin,type] of [['','script'],['https://page.example.test','fetch'],['','script']]) {
 d.record('unmatched','GET',type,'https://assets.example.test/shared.js');
 o.record('GET','https://assets.example.test/shared.js',origin,type);
}
console.log(JSON.stringify({summary:d.summary(),origins:o.summary(),
 plan:c.buildReadOnlyAcquisitionPlan(d.summary(),o.summary())}));
'''
        result = subprocess.run([shutil.which('node'), '-e', script,
            str(ROOT / 'benchmarks/capture-reference.js'),
            str(ROOT / 'benchmarks/reference-capture-audit.js')], capture_output=True, text=True, check=True)
        generated = json.loads(result.stdout)
        self.requests = generated['plan']['requests']
        self.diagnostic, self.contract = self._write_authority(self.requests, mode=ACQUIRE.VARIANT_PLAN_MODE)
        def replace_evidence(diagnostic):
            diagnostic['browser_request_origins'] = generated['origins']
            diagnostic['replay_ledger']['unexpected_requests'] = generated['summary']
        self.assertEqual(self._mutated_validation(replace_evidence), self.requests)

    def test_variant_acquisition_refuses_a_recorder_origin_mismatch(self):
        self._variant_authority()
        output = self.root / 'wrong-variant'
        completed = self._run(output, 'wrong-origin')
        self.assertNotEqual(completed.returncode, 0)
        self.assertIn('request-origin differs', completed.stderr)
        self.assertFalse(output.exists())
        self.assertEqual(len(self.marker.read_text().splitlines()), 1)

    def test_closure_refuses_swapping_origin_record_identity(self):
        self._variant_authority()
        output = self.root / 'swapped-origin'
        completed = self._run(output, 'origin-body')
        self.assertEqual(completed.returncode, 0, completed.stderr)
        meta = output / '0001.meta'
        meta.write_text(meta.read_text().replace('request-origin=\n',
            'request-origin=https://page.example.test\n'))
        with self.assertRaises(ACQUIRE.AcquisitionError):
            ACQUIRE._run_route_closure(ACQUIRE._node_executable(), self.source, output,
                ACQUIRE.trace_digest(self.source, 1024*1024)[0],
                ACQUIRE.trace_digest(output, 1024*1024)[0], 1, 4, 123456789, self.requests)

    def test_origin_plan_is_pinned_and_recorder_sends_only_observed_origin(self) -> None:
        self._origin_authority()
        contract = ACQUIRE._validate_contract(self.contract)
        self.assertEqual(ACQUIRE._validate_plan(self.diagnostic, contract), self.requests)
        self.assertNotEqual(
            ACQUIRE._allowlist_digest(self.requests, ACQUIRE.ORIGIN_PLAN_MODE),
            ACQUIRE._allowlist_digest(self.requests),
        )
        output = self.root / "origin-merged"
        completed = self._run(output)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        calls = self.marker.read_text(encoding="utf-8").splitlines()
        self.assertEqual(calls, [
            "GET https://assets.example.test/a.css Origin=https://page.example.test",
            "HEAD https://media.example.test/b.js",
        ])
        for index, request in enumerate(self.requests, 1):
            meta, _raw = ACQUIRE._metadata(output / f"{index:04d}.meta")
            self.assertEqual(meta["request-origin"], request["request_origin"])
            self.assertEqual(meta["request-cookie-bytes"], "0")
            self.assertEqual(meta["request-credentials"], "0")

    def test_origin_plan_requires_complete_exact_origin_evidence(self) -> None:
        self._origin_authority()

        def missing(diagnostic: dict[str, object]) -> None:
            del diagnostic["browser_request_origins"]

        def duplicate(diagnostic: dict[str, object]) -> None:
            evidence = diagnostic["browser_request_origins"]
            evidence["entries"].append(dict(evidence["entries"][0]))

        def conflicting(diagnostic: dict[str, object]) -> None:
            evidence = diagnostic["browser_request_origins"]
            evidence["entries"][0]["request_origin"] = "https://other.example.test"

        def extra(diagnostic: dict[str, object]) -> None:
            diagnostic["browser_request_origins"]["entries"][0]["url"] += "?extra"

        def omitted(diagnostic: dict[str, object]) -> None:
            diagnostic["browser_request_origins"]["entries"].pop()

        def overflow(diagnostic: dict[str, object]) -> None:
            diagnostic["browser_request_origins"]["overflow"] = True

        def conflicts(diagnostic: dict[str, object]) -> None:
            diagnostic["browser_request_origins"]["conflicts"] = True

        def changed_plan(diagnostic: dict[str, object]) -> None:
            diagnostic["acquisition_plan"]["requests"][0]["request_origin"] = "https://other.example.test"

        def unsorted(diagnostic: dict[str, object]) -> None:
            diagnostic["browser_request_origins"]["entries"].reverse()

        for label, mutate in [
            ("missing", missing), ("duplicate", duplicate),
            ("conflicting", conflicting), ("extra", extra),
            ("omitted", omitted), ("overflow", overflow),
            ("conflicts", conflicts), ("changed-plan", changed_plan),
            ("unsorted", unsorted),
        ]:
            with self.subTest(label=label), self.assertRaises(ACQUIRE.AcquisitionError):
                self._mutated_validation(mutate, reauthorize_plan=True)

        for value in [
            "null", "http://page.example.test", "https://page.example.test/",
            "https://page.example.test:443", "https://PAGE.example.test",
            "https://user:pass@page.example.test", "https://page.example.test\r\nx: y",
            None, [],
        ]:
            with self.subTest(origin=value), self.assertRaises(ACQUIRE.AcquisitionError):
                ACQUIRE._request_origin(value, "test Origin")

    def test_origin_changes_require_new_allowlist_authority(self) -> None:
        self._origin_authority()
        def change_both(diagnostic: dict[str, object]) -> None:
            diagnostic["acquisition_plan"]["requests"][0]["request_origin"] = "https://other.example.test"
            diagnostic["browser_request_origins"]["entries"][0]["request_origin"] = "https://other.example.test"
        with self.assertRaisesRegex(ACQUIRE.AcquisitionError, "allowlist SHA-256 mismatch"):
            self._mutated_validation(change_both)

    def test_recorder_origin_roundtrip_preserves_observed_header(self) -> None:
        request = {**self.requests[0], "request_origin": "https://page.example.test"}
        output = self.root / "origin-roundtrip"
        ACQUIRE._run_recorder(self.recorder, request, output, 4096, 1000)
        meta, _raw = ACQUIRE._metadata(output / "0000.meta")
        self.assertEqual(meta["request-origin"], request["request_origin"])
        ACQUIRE._validate_acquired_record(output, request, 4096)

    def test_large_valid_inventory_is_not_refused_at_old_64k_limit(self) -> None:
        urls = [f"https://assets.example.test/{index:04d}/" + "x" * 300 for index in range(260)]
        inventory = {
            "trace_dir": str(self.source),
            "trace_sha256": ACQUIRE.trace_digest(self.source, 1024 * 1024)[0],
            "records": 260, "routes": 260, "ambiguous_routes": 0,
            "occurrence_routes": 0, "response_cookies": 0, "ignored_response_cookies": 0,
            "clock_origin_ms": 123456789,
            "route_selection_version": ACQUIRE.REFERENCE_ROUTE_SELECTION,
            "urls": urls,
        }
        raw = json.dumps(inventory).encode("utf-8")
        self.assertGreater(len(raw), 64 * 1024)
        with mock.patch.object(ACQUIRE.subprocess, "run", return_value=
                               subprocess.CompletedProcess([], 0, raw, b"")):
            self.assertEqual(
                ACQUIRE._inspect_reference_trace(Path(sys.executable), self.source),
                inventory,
            )
        for stdout, stderr in [(b"x" * (1024 * 1024 + 1), b""),
                               (b"{}", b"x" * (1024 * 1024 + 1))]:
            with self.subTest(stream="stdout" if len(stdout) > 1024 * 1024 else "stderr"):
                with mock.patch.object(ACQUIRE.subprocess, "run", return_value=
                                       subprocess.CompletedProcess([], 0, stdout, stderr)):
                    with self.assertRaises(ACQUIRE.AcquisitionError):
                        ACQUIRE._bounded_command([sys.executable], "inventory", 1)

    def test_acquired_origin_must_match_plan_even_without_credentials(self) -> None:
        self._origin_authority()
        output = self.root / "wrong-origin"
        completed = self._run(output, mode="wrong-origin")
        self.assertNotEqual(completed.returncode, 0)
        self.assertIn("request-origin differs", completed.stderr)
        self.assertFalse(output.exists())

    def test_url_authority_rejects_non_https_and_credentialed_urls(self) -> None:
        for url in (
            "http://assets.example.test/a.css",
            "https://user:secret@assets.example.test/a.css",
            "https://assets.example.test/a.css#fragment",
            "https://assets.example.test/a\\b",
        ):
            with self.subTest(url=url), self.assertRaises(ACQUIRE.AcquisitionError):
                ACQUIRE._url_authority(url, "test URL")

    def test_origin_authority_rejects_values_beyond_ecmascript_date(self) -> None:
        contract_data = json.loads(self.contract.read_text(encoding="utf-8"))
        contract_data["source_origin_ms"] = ACQUIRE.ECMASCRIPT_DATE_MAX_MS + 1
        invalid_contract = self.root / "invalid-origin-contract.json"
        invalid_contract.write_text(
            json.dumps(contract_data, sort_keys=True, separators=(",", ":")),
            encoding="utf-8",
        )
        with self.assertRaises(ACQUIRE.AcquisitionError):
            ACQUIRE._validate_contract(invalid_contract)

        (self.source / "trace.meta").write_text(
            "psp-http-trace-clock=1\n"
            f"origin-ms={ACQUIRE.ECMASCRIPT_DATE_MAX_MS + 1}\n"
            "capture-complete=yes\n"
            "record-count=1\n",
            encoding="utf-8",
        )
        with self.assertRaises(ACQUIRE.AcquisitionError):
            ACQUIRE._trace_inventory(self.source)


    def test_request_body_sidecar_must_match_its_record(self) -> None:
        meta_path = self.source / "0000.meta"
        original = meta_path.read_text(encoding="utf-8")
        body = b'{"placement":"side"}'
        meta_path.write_text(
            original.replace("request-body-length=0", f"request-body-length={len(body)}")
            .replace("request-body-hash=cbf29ce484222325",
                     f"request-body-hash={ACQUIRE._fnv1a64(body)}"),
            encoding="utf-8",
        )
        sidecar = self.source / "0000.request"
        sidecar.write_bytes(body)
        ACQUIRE._trace_inventory(self.source)
        sidecar.write_bytes(body + b" ")
        with self.assertRaises(ACQUIRE.AcquisitionError):
            ACQUIRE._trace_inventory(self.source)
        meta_path.write_text(original, encoding="utf-8")
        sidecar.write_bytes(body)
        with self.assertRaises(ACQUIRE.AcquisitionError):
            ACQUIRE._trace_inventory(self.source)


class TraceFormatDriftTests(unittest.TestCase):
    def test_acquisition_expects_the_trace_version_the_engine_writes(self) -> None:
        writer = (ROOT / "src" / "fetch" / "fetch_trace_capture.c").read_text(encoding="utf-8")
        versions = set(re.findall(r'"psp-http-trace=([0-9]+)\\n"', writer))
        self.assertEqual(versions, {ACQUIRE.CURRENT_TRACE_VERSION})


class RecorderPolicyTests(unittest.TestCase):
    @unittest.skipUnless(RECORDER_BINARY is not None, "recorder binary not supplied")
    def test_explicit_cache_mode_is_recorded_without_identity_rewriting(self) -> None:
        for mode, number in (("default", 0), ("no-cache", 1), ("no-store", 2), ("reload", 3)):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as root:
                output = Path(root) / "trace"
                result = subprocess.run([str(RECORDER_BINARY), "--method", "GET",
                    "--url", "https://example.invalid/", "--cache-mode", mode,
                    "--output", str(output), "--max-bytes", "1024", "--timeout-ms", "100"],
                    capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 1, result.stderr)
                metadata = ACQUIRE._metadata(output / "0000.meta")[0]
                self.assertEqual(metadata["request-extra-header-shape"], f"@cache={number};")
        with tempfile.TemporaryDirectory() as root:
            output = Path(root) / "must-not-exist"
            result = subprocess.run([str(RECORDER_BINARY), "--method", "GET",
                "--url", "https://example.invalid/", "--cache-mode", "invalid",
                "--output", str(output), "--max-bytes", "1024", "--timeout-ms", "100"],
                capture_output=True, timeout=5)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertFalse(output.exists())

    @unittest.skipUnless(RECORDER_BINARY is not None, "recorder binary not supplied")
    def test_header_file_content_type_uses_the_typed_request_field(self) -> None:
        for value in ("Content-Type: application/json",
                      "X-Test: before\ncOnTeNt-TyPe: application/json\nX-Other: after",
                      "X-Test: before\nContent-Type:\tapplication/json"):
            with self.subTest(value=value), tempfile.TemporaryDirectory() as root:
                headers = Path(root) / "headers"
                headers.write_text(value + "\n")
                output = Path(root) / "trace"
                result = subprocess.run([str(RECORDER_BINARY), "--method", "GET",
                    "--url", "https://example.invalid/", "--headers-file", str(headers),
                    "--output", str(output), "--max-bytes", "1024", "--timeout-ms", "100"],
                    capture_output=True, timeout=5)
                # DNS/transport fails, but request-policy admission must succeed.
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertTrue(output.exists())
                metadata = ACQUIRE._metadata(output / "0000.meta")[0]
                self.assertEqual(metadata["request-content-type"], "application/json")
                expected_shape = "@cache=0;"
                if value.startswith("X-Test:"):
                    expected_shape += "x-test:7"
                    if "X-Other:" in value:
                        expected_shape += ",x-other:6"
                self.assertEqual(metadata["request-extra-header-shape"], expected_shape)

    @unittest.skipUnless(RECORDER_BINARY is not None, "recorder binary not supplied")
    def test_header_file_rejects_ambiguous_or_invalid_content_type(self) -> None:
        for value in ("Content-Type: application/json\nContent-Type: text/plain",
                      "Content-Type:", "Content-Type: " + "x" * 256):
            with self.subTest(value=value), tempfile.TemporaryDirectory() as root:
                headers = Path(root) / "headers"
                headers.write_text(value + "\n")
                output = Path(root) / "must-not-exist"
                result = subprocess.run([str(RECORDER_BINARY), "--method", "GET",
                    "--url", "https://example.invalid/", "--headers-file", str(headers),
                    "--output", str(output), "--max-bytes", "1024", "--timeout-ms", "100"],
                    capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertFalse(output.exists())

    @unittest.skipUnless(RECORDER_BINARY is not None, "recorder binary not supplied")
    def test_preflight_admission_is_read_only_and_explicit(self) -> None:
        for method, origin, names, expected in (
                ("GET", "https://page.invalid", "x-test", 1),
                ("POST", "https://page.invalid", "x-test", 2),
                ("GET", "null", "x-test", 2),
                ("GET", "https://page.invalid", "bad:name", 2),
                ("GET", "https://page.invalid", "x-test\nAuthorization: bad", 2)):
            with self.subTest(method=method, origin=origin, names=names), tempfile.TemporaryDirectory() as root:
                output = Path(root) / "trace"
                result = subprocess.run([str(RECORDER_BINARY), "--method", "OPTIONS",
                    "--url", "https://example.invalid/", "--origin", origin,
                    "--preflight-method", method, "--preflight-headers", names,
                    "--output", str(output), "--max-bytes", "1024", "--timeout-ms", "100"],
                    capture_output=True, timeout=5)
                self.assertEqual(result.returncode, expected, result.stderr)
                self.assertEqual(output.exists(), expected == 1)

    @unittest.skipUnless(RECORDER_BINARY is not None, "recorder binary not supplied")
    def test_header_file_cannot_supply_credentials_or_transport_headers(self) -> None:
        for header in ("Authorization: secret", "Cookie: name=value", "X-API-Key: secret",
                       "X-Session-Token: secret", "Host: elsewhere.invalid", "X-Test: value\r\nOther: injected"):
            with self.subTest(header=header), tempfile.TemporaryDirectory() as root:
                headers = Path(root) / "headers"; headers.write_text(header + "\n")
                output = Path(root) / "must-not-exist"
                result = subprocess.run([str(RECORDER_BINARY), "--method", "GET",
                    "--url", "https://example.invalid/", "--headers-file", str(headers),
                    "--output", str(output), "--max-bytes", "1024", "--timeout-ms", "100"],
                    capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertFalse(output.exists())

    @unittest.skipUnless(RECORDER_BINARY is not None, "recorder binary not supplied")
    def test_host_recorder_rejects_noncanonical_origin_before_network(self) -> None:
        for origin in ("http://example.invalid", "https://example.invalid/",
                       "https://example.invalid/path", "https://example.invalid:443",
                       "https://example.invalid\r\nX-Test: bad", "null"):
            with self.subTest(origin=origin), tempfile.TemporaryDirectory() as root:
                output = Path(root) / "must-not-exist"
                completed = subprocess.run(
                    [str(RECORDER_BINARY), "--method", "GET", "--url",
                     "https://example.invalid/", "--output", str(output),
                     "--max-bytes", "1024", "--timeout-ms", "10000",
                     "--origin", origin], capture_output=True, check=False)
                self.assertEqual(completed.returncode, 2)
                self.assertFalse(output.exists())

    @unittest.skipUnless(RECORDER_BINARY is not None, "recorder binary not supplied")
    def test_host_recorder_rejects_http_before_network(self) -> None:
        recorder = RECORDER_BINARY
        self.assertIsNotNone(recorder)
        with tempfile.TemporaryDirectory(prefix="tilefinch-recorder-policy-") as root:
            output = Path(root) / "must-not-exist"
            completed = subprocess.run(
                [
                    str(recorder),
                    "--method",
                    "GET",
                    "--url",
                    "http://example.invalid/",
                    "--output",
                    str(output),
                    "--max-bytes",
                    "1024",
                    "--timeout-ms",
                    "10000",
                ],
                check=False,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            self.assertEqual(completed.returncode, 2)
            self.assertFalse(output.exists())

    @unittest.skipUnless(RECORDER_BINARY is not None, "recorder binary not supplied")
    def test_host_recorder_refuses_raw_cookie_capture_before_network(self) -> None:
        recorder = RECORDER_BINARY
        self.assertIsNotNone(recorder)
        with tempfile.TemporaryDirectory(prefix="tilefinch-recorder-policy-") as root:
            output = Path(root) / "must-not-exist"
            environment = os.environ.copy()
            environment["TILEFINCH_TRACE_RAW_COOKIES"] = "1"
            completed = subprocess.run(
                [
                    str(recorder),
                    "--method",
                    "GET",
                    "--url",
                    "https://example.invalid/",
                    "--output",
                    str(output),
                    "--max-bytes",
                    "1024",
                    "--timeout-ms",
                    "10000",
                ],
                check=False,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                env=environment,
            )
            self.assertEqual(completed.returncode, 2)
            self.assertIn(b"refuses TILEFINCH_TRACE_RAW_COOKIES", completed.stderr)
            self.assertFalse(output.exists())


@unittest.skipUnless(
    NATIVE_INVENTORY_BINARY is not None,
    "native inventory binary not supplied",
)
class RetainedNprAuthorityTests(unittest.TestCase):
    def test_stale_round1_npr_authority_is_rejected_without_network(self) -> None:
        diagnostic = (
            ROOT.parent
            / "tilefinch-corpora"
            / "visual-references-qualified-20260717-v1"
            / "npr"
            / "reference-diagnostic.json"
        )
        source = (
            ROOT.parent
            / "tilefinch-corpora"
            / "visual-qualified-20260717-v1"
            / "npr"
        )
        if not diagnostic.is_file() or not (source / "trace.meta").is_file():
            self.skipTest("retained NPR authority is not present in this checkout")
        completed = subprocess.run(
            [
                sys.executable,
                str(TOOL_PATH),
                "--contract",
                str(
                    ROOT
                    / "benchmarks"
                    / "acquisition-plans"
                    / "npr-visual-round1.json"
                ),
                "--diagnostic",
                str(diagnostic),
                "--source-trace",
                str(source),
                "--native-inventory",
                str(NATIVE_INVENTORY_BINARY),
                "--validate-only",
            ],
            check=False,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        self.assertNotEqual(completed.returncode, 0)
        self.assertIn("route_selection_version", completed.stderr)
        self.assertEqual(completed.stdout, "")

if __name__ == "__main__":
    # Keep an optional recorder binary argument out of unittest's option parser.
    sys.argv[1:] = []
    unittest.main()
