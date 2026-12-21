# PSP TLS trust bundle

`roots.pem` is the deliberately compact trust bundle staged beside the live
PSP EBOOT. It contains twenty-six public root certificates:

- Amazon Root CA 1 (expires 2038-01-17)
- DigiCert Global Root G2 (expires 2038-01-15)
- DigiCert Global Root G3 (expires 2038-01-15)
- DigiCert TLS ECC P384 Root G5 (expires 2046-01-14)
- DigiCert TLS RSA4096 Root G5 (expires 2046-01-14)
- GlobalSign ECC Root CA - R5 (expires 2038-01-19)
- GlobalSign ECC Root CA - R4 (expires 2038-01-19)
- GlobalSign Root CA R3 (expires 2029-03-18)
- GlobalSign Root R46 (expires 2046-03-20)
- Go Daddy Root Certificate Authority - G2 (expires 2037-12-31)
- GTS Root R1 (expires 2036-06-22)
- GTS Root R3 (expires 2036-06-22)
- GTS Root R4 (expires 2036-06-22)
- HARICA TLS RSA Root CA 2021 (expires 2045-02-13)
- IdenTrust Commercial Root CA 1 (expires 2034-01-16)
- ISRG Root X1 (expires 2035-06-04)
- QuoVadis Root CA 2 G3 (expires 2042-01-12)
- Sectigo Public Server Authentication Root E46 (expires 2046-03-21)
- Sectigo Public Server Authentication Root R46 (expires 2046-03-21)
- SSL.com Root Certification Authority ECC (expires 2041-02-12)
- SSL.com TLS ECC Root CA 2022 (expires 2046-08-19)
- SSL.com TLS RSA Root CA 2022 (expires 2046-08-19)
- Starfield Root Certificate Authority - G2 (expires 2037-12-31)
- Starfield Services Root Certificate Authority - G2 (expires 2037-12-31)
- USERTrust RSA Certification Authority (expires 2038-01-18)
- USERTrust ECC Certification Authority (expires 2038-01-18)

## Redistribution notices

Certificate data is not automatically covered by the project licenses.
Keep the [CA-bundle provenance and redistribution notice](../third_party/notices/ca-bundle/NOTICE.md)
with distributions of `roots.pem`. It records the fingerprints and
redistribution basis for all 26 roots: Mozilla CA-store data (MPL-2.0)
as distributed in curl's bundle. The complete MPL text
is in [LICENSE.MPL-2.0](../third_party/public_suffix/LICENSE.MPL-2.0).
The install-tree manifest requires both the notice and that license text.

Adding a root requires recording its source and applicable redistribution
terms as well as its fingerprint. Public availability alone is not a license;
do not label direct CA downloads as MPL-2.0 without establishing that provenance.
Preserve each certificate's complete signed DER bytes when encoding it as PEM.

## Trust policy and qualification

The PEM encodings come from the Mozilla store via curl and are
checked by fingerprint. Qualification uses Mbed TLS 3.6.x with this file as
its only trust store. System curl is not an acceptable substitute on macOS:
its SecureTransport backend can consult the operating system's roots and hide
an anchor missing from the PSP bundle. Compare fingerprints against the
[Mozilla website trust records](https://github.com/mozilla-firefox/firefox/blob/release/security/nss/lib/ckfw/builtins/certdata.txt).
Verify server authentication trust and check distrust dates separately:
a CA can still publish a valid certificate after website trust is withdrawn.

The bundle includes direct Sectigo E46 and R46 anchors. Before retiring
older cross-signing roots, test the update hosts and representative browsing
chains with the proposed bundle on both native Mbed TLS and the PSP. Check
[Mozilla's planned website trust changes](https://bugzilla.mozilla.org/show_bug.cgi?id=2037523)
for the USERTrust, Starfield, Go Daddy and GlobalSign R3 roots.

The compatibility anchors cover current chains observed in the top-site and
resource-origin census when verified with Mbed TLS rather than the host
operating system's trust store. They are all self-signed public roots; no
leaf, intermediate, private, or locally generated certificate is trusted.
`tests/test_ca_bundle.py` pins the SHA-256 fingerprints of every root added for
live-chain compatibility so a download or accidental replacement cannot
silently change the trust decision.

This is not a complete WebPKI trust store. A site whose chain terminates at a
different root fails closed; Tilefinch never disables peer or hostname
verification. Before a release, revalidate the retained roots against the
authoritative CA repositories, check their expiry/revocation status, and rerun
the acceptance-site TLS probe. Adding roots is a security decision as well as
a compatibility decision, so keep this file curated instead of silently
copying the host's full store into the PSP package.

[CHANGELOG](../CHANGELOG.md) records each release's bundle changes.

After the PSP dependency build has unpacked Mbed TLS, build its native client
and run the live qualification against a current top-300 list, the
signed-update hosts, and any locally available resource traces. The ranking is
downloaded for the qualification and is not committed:

```sh
work="$TMPDIR/tilefinch-ca-audit"
mkdir -p "$work"
cmake \
  -S build-preset-psp/psp-transport/mbedtls/src/tilefinch_psp_mbedtls \
  -B "$work/mbedtls-host" \
  -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=ON \
  -DUSE_SHARED_MBEDTLS_LIBRARY=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build "$work/mbedtls-host" --target ssl_client2 -j8
curl -fsSL https://tranco-list.eu/top-1m.csv.zip -o "$work/tranco-top-1m.zip"
unzip -p "$work/tranco-top-1m.zip" | sed -n '1,300p' > "$work/tranco-top-300.csv"
scripts/audit-site-tls.py \
  --mbedtls-client "$work/mbedtls-host/programs/ssl/ssl_client2" \
  --top-sites "$work/tranco-top-300.csv" --limit 300 \
  --trace-root fidelity/captures --trace-root fidelity/candidates
```

The trace roots are optional and ignored when absent. DNS-only service apexes,
TLS protocol incompatibilities, and an apex whose certificate correctly covers
only its real service hosts are reported separately. A certificate-policy,
expiry, or missing-trust failure makes the audit exit nonzero and must be
reviewed. A confirmed broken server may be recorded as such; the audit must
not be made green by trusting its leaf or intermediate certificate.

## Optional user-supplied root bundle (`data/custom-roots.pem`)

Users can replace the trust store without waiting for a release by placing
a PEM file at `data/custom-roots.pem` (under the persistent `data/`
directory) and enabling **Settings → Privacy & security → Custom root CAs**
(`CUSTOMCA` in `profile.cfg`, off by default). While the setting is on, the
file is the whole trust store and `roots.pem` is not consulted, so the
[user guide](../docs/USER_GUIDE.md) tells users to start the file from a
copy of `roots.pem`. The choice applies at the next start: the transport
keeps one trust set for the life of the process.

At every start `tilefinch_ca_bundle_validate_file`
(`src/ca_bundle_validate.c`) enforces the 64 KiB transport buffer ceiling, a
64-certificate limit, exact `CERTIFICATE` PEM blocks only (a `-----BEGIN `
or `-----END ` marker anywhere else, a private key or an embedded NUL byte
refuses the file), and X.509 v3 BasicConstraints `cA=TRUE` on every entry.
On the PSP each block is also read by Mbed TLS's own PEM reader, which must
find the same blocks with the same bytes, and parsed alone by Mbed TLS. The
transport then trusts the file only if the bytes it loads have the SHA-256
the validator accepted (`fetch_set_pinned_ca_bundle_path`). When the file is
absent, fails validation, or changes or becomes unreadable before the
transport loads it, Tilefinch uses the bundled `roots.pem` and tells the
user; HTTPS fails closed only if the bundled roots cannot be loaded either.

The TLS session cache key includes the SHA-256 of the installed bundle
(libcurl hashes `CURLOPT_CAINFO_BLOB` into it, and the cross-boot store keeps
that key), so a session made under one trust set is never resumed under
another. A start with the user's roots in use does not save the disk HTTP
cache. Signed app updates continue to verify manifests against their own
pinned update root key rather than the TLS trust store.
