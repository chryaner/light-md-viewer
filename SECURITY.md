# Security

## Reporting a vulnerability

Report it privately, on the
[Security tab](https://github.com/chryaner/light-md-viewer/security/advisories/new). Include what an
attacker gets, a Markdown file that triggers it, and the version from the menu, About.

First reply usually takes a few days. Only the latest release is patched.

In scope: anything a document can do beyond being displayed. Memory corruption, running a program,
reading or sending files, reaching the network.

Out of scope: SmartScreen and antivirus warnings about the unsigned build.

## Unsigned binaries

The releases are not code-signed, because a certificate costs money every year and this app is free.
SmartScreen will show "Windows protected your PC" and an unknown publisher. Nothing below removes
that warning.

## Verifying a download

Compare the hash with the one GitHub shows beside the file on the release page, or with
`SHA256SUMS.txt` in `verify.zip`:

```
certutil -hashfile FILE SHA256
sha256sum FILE
```

Check where the file was built, using the [GitHub CLI](https://cli.github.com/):

```
gh attestation verify FILE --repo chryaner/light-md-viewer --signer-workflow chryaner/light-md-viewer/.github/workflows/release.yml --deny-self-hosted-runners
```

A pass means those bytes came out of this repository's release workflow, on a GitHub runner, from
the commit it prints. Keep both long flags: without them any workflow on any machine passes. Add
`--bundle attestation.jsonl`, from `verify.zip`, to check without a GitHub account. `verify.zip` also
has the virus scan report.

## Automated checks

| Check         | What it does                                                                        |
| ------------- | ----------------------------------------------------------------------------------- |
| Fuzzing       | Damaged documents through the whole app under ASan and UBSan, on pull requests and `main`. |
| CodeQL        | Scans the C++ on pull requests, `main`, every tag and weekly.                       |
| Vendored code | Compares `third_party/md4c` with the MD4C release it was copied from.               |
| Defender scan | Scans every release file. A detection stops the release. So does a missing scanner. |

What they do not prove:

- The app is C++ and parses untrusted files. Fuzzing finds bugs. It does not show there are none.
- Pictures are decoded by the operating system (WIC, gdk-pixbuf), and their bugs are reachable from
  a document with a local image.
- The Defender scan is one engine at one moment, on the machine that built the file.
- Provenance proves where a file came from, not that the source is good.
- Only the tests, the vendored code check and the scan can stop a release. Fuzzing and CodeQL run
  beside it.
