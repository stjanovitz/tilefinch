#!/usr/bin/env python3
"""Pin the deliberately compact PSP trust bundle and its release roots."""

import base64
import hashlib
import pathlib
import re
import sys


EXPECTED_CERTIFICATE_COUNT = 26
REQUIRED_SHA256_FINGERPRINTS = {
    # Amazon Root CA 1
    "8ecde6884f3d87b1125ba31ac3fcb13d7016de7f57cc904fe1cb97c6ae98196e",
    # DigiCert Global Root G2
    "cb3ccbb76031e5e0138f8dd39a23f9de47ffc35e43c1144cea27d46a5ab1cb5f",
    # DigiCert Global Root G3
    "31ad6648f8104138c738f39ea4320133393e3a18cc02296ef97c2ac9ef6731d0",
    # DigiCert TLS ECC P384 Root G5
    "018e13f0772532cf809bd1b17281867283fc48c6e13be9c69812854a490c1b05",
    # DigiCert TLS RSA4096 Root G5
    "371a00dc0533b3721a7eeb40e8419e70799d2b0a0f2c1d80693165f7cec4ad75",
    # GTS Root R1
    "d947432abde7b7fa90fc2e6b59101b1280e0e1c7e4e40fa3c6887fff57a7f4cf",
    # GTS Root R3
    "34d8a73ee208d9bcdb0d956520934b4e40e69482596e8b6f73c8426b010a6f48",
    # GTS Root R4
    "349dfa4058c5e263123b398ae795573c4e1313c83fe68f93556cd5e8031b3c7d",
    # GlobalSign ECC Root CA R4
    "b085d70b964f191a73e4af0d54ae7a0e07aafdaf9b71dd0862138ab7325a24a2",
    # GlobalSign ECC Root CA R5
    "179fbc148a3dd00fd24ea13458cc43bfa7f59c8182d783a513f6ebec100c8924",
    # GlobalSign Root CA R3
    "cbb522d7b7f127ad6a0113865bdf1cd4102e7d0759af635a7cf4720dc963c53b",
    # GlobalSign Root R46
    "4fa3126d8d3a11d1c4855a4f807cbad6cf919d3a5a88b03bea2c6372d93c40c9",
    # Go Daddy Root Certificate Authority G2
    "45140b3247eb9cc8c5b4f0d7b53091f73292089e6e5a63e2749dd3aca9198eda",
    # HARICA TLS RSA Root CA 2021
    "d95d0e8eda79525bf9beb11b14d2100d3294985f0c62d9fabd9cd999eccb7b1d",
    # ISRG Root X1
    "96bcec06264976f37460779acf28c5a7cfe8a3c0aae11a8ffcee05c0bddf08c6",
    # IdenTrust Commercial Root CA 1
    "5d56499be4d2e08bcfcad08a3e38723d50503bde706948e42f55603019e528ae",
    # QuoVadis Root CA 2 G3
    "8fe4fb0af93a4d0d67db0bebb23e37c71bf325dcbcdd240ea04daf58b47e1840",
    # SSL.com Root Certification Authority ECC
    "3417bb06cc6007da1b961c920b8ab4ce3fad820e4aa30b9acbc4a74ebdcebc65",
    # SSL.com TLS ECC Root CA 2022
    "c32ffd9f46f936d16c3673990959434b9ad60aafbb9e7cf33654f144cc1ba143",
    # SSL.com TLS RSA Root CA 2022
    "8faf7d2e2cb4709bb8e0b33666bf75a5dd45b5de480f8ea8d4bfe6bebc17f2ed",
    # Sectigo Public Server Authentication Root E46
    "c90f26f0fb1b4018b22227519b5ca2b53e2ca5b3be5cf18efe1bef47380c5383",
    # Sectigo Public Server Authentication Root R46
    "7bb647a62aeeac88bf257aa522d01ffea395e0ab45c73f93f65654ec38f25a06",
    # Starfield Root Certificate Authority G2
    "2ce1cb0bf9d2f9e102993fbe215152c3b2dd0cabde1c68e5319b839154dbb7f5",
    # Starfield Services Root Certificate Authority G2
    "568d6905a2c88708a4b3025190edcfedb1974a606a13c6e5290fcb2ae63edab5",
    # USERTrust ECC Certification Authority
    "4ff460d54b9c86dabfbcfc5712e0400d2bed3fbc4d4fbdaa86e06adcd2a9ad7a",
    # USERTrust RSA Certification Authority
    "e793c9b02fd8aa13e21c31228accb08119643b749c898964b1746d46c3d4cbd2",
}


def main() -> int:
    source_root = pathlib.Path(sys.argv[1])
    pem = (source_root / "certs" / "roots.pem").read_text(encoding="ascii")
    bodies = re.findall(
        r"-----BEGIN CERTIFICATE-----\s*(.*?)\s*-----END CERTIFICATE-----",
        pem,
        flags=re.DOTALL,
    )
    if len(bodies) != EXPECTED_CERTIFICATE_COUNT:
        raise AssertionError(
            f"expected {EXPECTED_CERTIFICATE_COUNT} roots, found {len(bodies)}"
        )

    fingerprints = []
    for body in bodies:
        der = base64.b64decode("".join(body.split()), validate=True)
        fingerprints.append(hashlib.sha256(der).hexdigest())

    if len(set(fingerprints)) != len(fingerprints):
        raise AssertionError("the trust bundle contains a duplicate certificate")
    missing = REQUIRED_SHA256_FINGERPRINTS.difference(fingerprints)
    if missing:
        raise AssertionError(
            "required release roots are missing or changed: "
            + ", ".join(sorted(missing))
        )

    notices = (source_root / "THIRD_PARTY_NOTICES.md").read_text(encoding="utf-8")
    assert f"stages the {len(bodies)} public CA root" in notices, (
        "the redistribution notice must match the actual certificate count"
    )
    ca_notice_path = source_root / "third_party/notices/ca-bundle/NOTICE.md"
    ca_notice = ca_notice_path.read_text(encoding="utf-8")
    assert f"contains {len(bodies)}" in ca_notice
    assert "https://curl.se/docs/caextract.html" in ca_notice
    assert "NOTICES/public_suffix/LICENSE.MPL-2.0" in ca_notice
    inventory = ca_notice.split("## Complete certificate inventory\n", 1)[1].split(
        "## Issuer terms\n", 1
    )[0]
    inventory_fingerprints = re.findall(r"`([0-9a-f]{64})`", inventory)
    assert sorted(inventory_fingerprints) == sorted(fingerprints), (
        "every bundled certificate must have exactly one redistribution entry"
    )
    entries = [line for line in inventory.splitlines() if re.search(r"`[0-9a-f]{64}`", line)]
    assert all("Mozilla MPL" in line for line in entries)
    assert (source_root / "third_party/public_suffix/LICENSE.MPL-2.0").is_file()
    manifest = (source_root / "cmake/PspNoticesManifest.cmake").read_text(
        encoding="utf-8"
    )
    assert "NOTICES/ca-bundle/NOTICE.md" in manifest
    assert "NOTICES/public_suffix/LICENSE.MPL-2.0" in manifest
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
