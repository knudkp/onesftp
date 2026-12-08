# OpenSSF Best Practices – svar til skemaet / answers for the form

**Sådan bruger du filen (dansk):** Log ind på <https://www.bestpractices.dev> med GitHub → *Add project* → vælg `knudkp/onesftp`. Gå skemaet igennem fra toppen. Ved hvert punkt: vælg den status, der står her (**Met**, **N/A** eller **Unmet**), og kopiér teksten ind i feltet til begrundelse. Hvor der står en URL, skal den med i teksten. Skemaet er på engelsk, så svarene er det også.

Punkter mærket **(Knud)** handler om dig selv – læs dem, og ret dem, hvis de ikke passer.

Project: **OneSFTP** – <https://github.com/knudkp/onesftp> · Badge: **passing** (project 17791, <https://www.bestpractices.dev/projects/17791>)

---

## Basics

| Criterion | Status | Justification (paste) |
|---|---|---|
| description_good | Met | README: OneSFTP is a free, portable (single exe, no installation) secure file transfer client for Windows 11 supporting SFTP, SCP, FTP/FTPES/FTPS, WebDAV, S3, Azure Blob, SMB, HTTP/HTTPS and TFTP. https://github.com/knudkp/onesftp#readme |
| interact | Met | Download: https://github.com/knudkp/onesftp/releases/latest · feedback/bugs: https://github.com/knudkp/onesftp/issues · contributing: https://github.com/knudkp/onesftp/blob/main/CONTRIBUTING.md |
| contribution | Met | https://github.com/knudkp/onesftp/blob/main/CONTRIBUTING.md |
| contribution_requirements | Met | Coding, build, security and test requirements: https://github.com/knudkp/onesftp/blob/main/CONTRIBUTING.md |
| floss_license | Met | MIT License. |
| floss_license_osi | Met | MIT is OSI-approved. |
| license_location | Met | https://github.com/knudkp/onesftp/blob/main/LICENSE |
| documentation_basics | Met | README (Danish/English), "LÆS MIG.txt" and built-in help (F1) in Danish, English and German. https://github.com/knudkp/onesftp#readme |
| documentation_interface | Met | Built-in help (F1, all keyboard shortcuts), command line and settings described in "TECHNICAL AND SECURITY.txt": https://github.com/knudkp/onesftp/blob/main/TECHNICAL%20AND%20SECURITY.txt |
| sites_https | Met | Project site, repository and downloads are on GitHub (HTTPS only). |
| discussion | Met | GitHub Issues: searchable, URL-addressable, open to anyone, no proprietary client needed. https://github.com/knudkp/onesftp/issues |
| english | Met | README, CONTRIBUTING, SECURITY, technical documentation and the user interface are available in English. |
| maintained | Met | Actively maintained; releases in 2026, continuous CI, Dependabot and weekly CodeQL/Scorecard/fuzz runs. |

## Change Control

| Criterion | Status | Justification (paste) |
|---|---|---|
| repo_public | Met | https://github.com/knudkp/onesftp |
| repo_track | Met | Git history on GitHub records who changed what and when. |
| repo_interim | Met | All interim commits between releases are public on `main`. |
| repo_distributed | Met | Git. |
| version_unique | Met | Every release has a unique version (APP_VER in onesftp.h, enforced by the release workflow). |
| version_semver | Met | MAJOR.MINOR.PATCH (e.g. 1.7.3). |
| version_tags | Met | Each release is a Git tag (e.g. v1.7.3) created by the release workflow. |
| release_notes | Met | https://github.com/knudkp/onesftp/releases (generated from the "NYT I x.y.z" section of LÆS MIG.txt). |
| release_notes_vulns | Met | Release notes list every security fix (e.g. 1.7.3: file permissions, bounded string handling, CodeQL findings). No CVEs have been assigned to OneSFTP so far. |

## Reporting

| Criterion | Status | Justification (paste) |
|---|---|---|
| report_process | Met | Bugs: GitHub Issues https://github.com/knudkp/onesftp/issues (described in CONTRIBUTING.md). |
| report_tracker | Met | GitHub Issues. |
| report_responses | Met | All bug reports are acknowledged; the project is new and has not yet received external bug reports. |
| enhancement_responses | Met | Enhancement requests in Issues are answered; none received yet. |
| report_archive | Met | https://github.com/knudkp/onesftp/issues?q=is%3Aissue |
| vulnerability_report_process | Met | https://github.com/knudkp/onesftp/blob/main/SECURITY.md |
| vulnerability_report_private | Met | GitHub private vulnerability reporting is enabled: https://github.com/knudkp/onesftp/security/advisories/new |
| vulnerability_report_response | Met | SECURITY.md commits to a response within 14 days; no vulnerability reports received in the last 6 months. |

## Quality

| Criterion | Status | Justification (paste) |
|---|---|---|
| build | Met | byg.sh builds OneSFTP.exe from source (MSYS2 CLANG64); runs automatically in GitHub Actions on every change. |
| build_common_tools | Met | clang, lld, cmake, ninja, make, perl. |
| build_floss_tools | Met | Built entirely with FLOSS tools (MSYS2, LLVM/clang, lld, cmake). |
| test | Met | Built-in self-tests (/vaulttest, /cfgtest, /logtest, /importtest, /langtest, /portabletest, /enterprisetest), 15 libFuzzer targets (fuzz/) and protocol tests (/test) – documented in CONTRIBUTING.md. |
| test_invocation | Met | Self-tests: `OneSFTP.exe /cfgtest <logfile>` (exit code 0 = OK); fuzz: `fuzz/ci.sh`. |
| test_most | Met | Self-tests cover the credential vault, settings, import/export, logging, translations, portable mode and central policy; fuzz targets cover all parsers of external data; protocol tests (SFTP, FTPES, FTPS, WebDAV) run before every release. |
| test_continuous_integration | Met | GitHub Actions runs the self-tests, the fuzz targets, CodeQL and OpenSSF Scorecard on every push. |
| test_policy | Met | CONTRIBUTING.md: "New functionality must come with tests"; pull requests without tests are not merged. |
| tests_are_added | Met | Recent changes added tests, e.g. /enterprisetest and portable-mode checks in 1.7.3, fuzz targets for .ppk keys, language files and importers in earlier releases. |
| tests_documented_added | Met | CONTRIBUTING.md (Test policy). |
| warnings | Met | clang -Wall -Wextra (byg.sh). |
| warnings_fixed | Met | The code builds with zero compiler warnings. |
| warnings_strict | Met | -Wall -Wextra kept at zero warnings; CodeQL security-extended on every push. |

## Security

| Criterion | Status | Justification (paste) |
|---|---|---|
| know_secure_design **(Knud)** | Met | The developer applies secure design principles: least privilege (no admin rights, no installer), secure defaults (strong crypto only, TLS 1.2+, host key verification), defence in depth (CFG, CET, ASLR, DEP, DLLs only from System32, encrypted credentials), fail-safe defaults and minimal attack surface (OpenSSL built without networking/TLS/engines). |
| know_common_errors **(Knud)** | Met | Common errors are mitigated: bounded string functions, all external data treated as hostile and fuzz-tested, no format strings from external data, no credentials in logs, control characters stripped from log lines, path traversal checks, CodeQL security-extended. |
| crypto_published | Met | Only published algorithms: ML-KEM hybrids, Curve25519/ECDH, ChaCha20-Poly1305, AES-GCM/CTR, HMAC-SHA2, Ed25519/ECDSA/RSA-SHA2, Argon2id (RFC 9106), TLS via Windows Schannel. |
| crypto_call | Met | No own cryptography: uses OpenSSL 3.5 LTS, libssh2, Windows Schannel, BCrypt and DPAPI. |
| crypto_floss | Met | All functionality can be implemented with FLOSS (OpenSSL, libssh2); protocols are open standards. |
| crypto_keylength | Met | Default "strong cryptography" only allows ed25519/ECDSA/RSA-SHA2 host keys, ≥2048-bit DH groups and 128/256-bit ciphers; RSA key strength enforced by OpenSSL 3.5 defaults. |
| crypto_working | Met | No broken algorithms by default (no SHA-1, CBC, DSA, RC4, SSL/TLS 1.0/1.1). Legacy SSH algorithms only if the user explicitly turns off "strong cryptography" for an old server. |
| crypto_weaknesses | Met | SHA-1, CBC and DSA are disabled by default; they can only be enabled manually for legacy servers, and Settings → Security then flags it as a missing recommended protection. |
| crypto_pfs | Met | SSH key exchange is ephemeral (ML-KEM hybrid/ECDH); TLS via Schannel uses ECDHE. |
| crypto_password_storage | N/A | OneSFTP does not authenticate users. Saved server credentials are encrypted with AES-256-GCM plus Windows DPAPI; the optional master password is never stored and is stretched with Argon2id (256 MiB, salted). |
| crypto_random | Met | All keys, nonces and salts come from BCryptGenRandom (system CSPRNG) or OpenSSL. |
| delivery_mitm | Met | Downloads via HTTPS (GitHub Releases) with published SHA-256; from 1.7.4 a Sigstore build-provenance attestation. The in-app update check uses HTTPS only and does not follow redirects. |
| delivery_unsigned | Met | OneSFTP never downloads or installs anything automatically; the update check only reads a version file over HTTPS. |
| vulnerabilities_fixed_60_days | Met | No unpatched publicly known vulnerabilities. |
| vulnerabilities_critical_fixed | Met | Critical issues are fixed immediately (SECURITY.md). |
| no_leaked_credentials | Met | No private credentials in the repository; GitHub secret scanning and push protection are enabled. |

## Analysis

| Criterion | Status | Justification (paste) |
|---|---|---|
| static_analysis | Met | CodeQL (security-extended) on every push and weekly: https://github.com/knudkp/onesftp/actions/workflows/codeql.yml |
| static_analysis_common_vulnerabilities | Met | CodeQL security-extended covers buffer overflows, format strings, path injection, use-after-free etc. |
| static_analysis_fixed | Met | All CodeQL findings have been fixed (0 open). |
| static_analysis_often | Met | On every push. |
| dynamic_analysis | Met | 15 libFuzzer targets with AddressSanitizer and UndefinedBehaviorSanitizer on every push and weekly: https://github.com/knudkp/onesftp/actions/workflows/fuzz.yml |
| dynamic_analysis_unsafe | Met | C code is fuzzed with ASan and UBSan (memory-safety and undefined-behaviour checks). |
| dynamic_analysis_enable_assertions | Met | Fuzz builds enable sanitizers and abort on any error (-fno-sanitize-recover). |
| dynamic_analysis_fixed | Met | All issues found by fuzzing have been fixed (listed in the release notes). |

---

Når skemaet er gemt og alle punkter er **Met/N/A**, får projektet et "passing"-mærke med et nummer. Send nummeret til Claude, så kommer mærket på forsiden (README).
