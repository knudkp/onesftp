# Code signing policy

Free code signing provided by [SignPath.io](https://about.signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).

*(Signing is active once the project has been accepted by SignPath Foundation. Until then, releases are unsigned.)*

## Scope

Only `OneSFTP.exe`, built by the GitHub Actions workflow `.github/workflows/byg.yml` from this public repository, is signed. Releases are published on [GitHub Releases](https://github.com/knudkp/onesftp/releases) by the workflow `.github/workflows/udgiv.yml`. Third-party source code (libssh2, OpenSSL) is compiled from source in the same build; no third-party binaries are signed.

## Team roles

| Role | Who |
| --- | --- |
| Authors (trusted committers) | [Knud Kjølhede Petersen](https://github.com/knudkp) |
| Reviewers (review all changes from non-committers) | [Knud Kjølhede Petersen](https://github.com/knudkp) |
| Approvers (approve every signing request) | [Knud Kjølhede Petersen](https://github.com/knudkp) |

Every signing request is approved manually by an approver. All team members use multi-factor authentication on GitHub and SignPath.

## Privacy policy

This program will not transfer any information to other networked systems unless specifically requested by the user or the person installing or operating it.

The only automatic network access is the optional update check: at most once a day OneSFTP downloads the small text file `https://knuds.net/knudepunktet/versioner/onesftp-version.txt` over HTTPS. No personal data is sent. It can be turned off under *Settings → System → Updates*. Optional company features (shared defaults file on a network share, audit log to the local Windows event log) are only active when the user or the organisation turns them on. Certificate revocation checks (OCSP/CRL) are made by Windows to the issuer of a server certificate only when the user connects to that server.

## Build integrity

* All source code for libssh2 and OpenSSL is in the repository and verified against `libssh2.sha256` and `openssl.sha256` before every build; the build stops if a single file differs.
* `byg.sh` verifies afterwards that Control Flow Guard and the CET shadow stack are present in `OneSFTP.exe`.
* The product name and version are set in `onesftp.rc` (VERSIONINFO) for every build.
