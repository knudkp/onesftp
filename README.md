# OneSFTP

[![OpenSSF Best Practices](https://www.bestpractices.dev/projects/17791/badge)](https://www.bestpractices.dev/projects/17791)
[![OpenSSF Scorecard](https://api.scorecard.dev/projects/github.com/knudkp/onesftp/badge)](https://scorecard.dev/viewer/?uri=github.com/knudkp/onesftp)
[![Byg OneSFTP](https://github.com/knudkp/onesftp/actions/workflows/byg.yml/badge.svg)](https://github.com/knudkp/onesftp/actions/workflows/byg.yml)
[![Fuzz-test](https://github.com/knudkp/onesftp/actions/workflows/fuzz.yml/badge.svg)](https://github.com/knudkp/onesftp/actions/workflows/fuzz.yml)
[![CodeQL](https://github.com/knudkp/onesftp/actions/workflows/codeql.yml/badge.svg)](https://github.com/knudkp/onesftp/actions/workflows/codeql.yml)

**Sikker filoverførsel til Windows 11 – én exe-fil, ingen installation.**
*Secure file transfer for Windows 11 – one exe file, no installation.* (English below)

SFTP · SCP · FTP · FTPES · FTPS · WebDAV · Amazon S3 (+ R2, B2, Wasabi, DigitalOcean Spaces, MinIO) · Azure Blob · Windows-deling (SMB) · HTTP/HTTPS (læsning) · TFTP

OneSFTP er en filoverførselsklient med to paneler i stil med WinSCP og Total Commander – samme tastatur, samme arbejdsgang. Skrevet i ren C (Win32), uden .NET, Java, Python, telemetri eller reklamer. Brugerfladen findes på dansk, tysk og engelsk.

[Code signing policy](CODE_SIGNING_POLICY.md) · [Teknik og sikkerhed](TEKNIK%20OG%20SIKKERHED.txt) · [Technical and security](TECHNICAL%20AND%20SECURITY.txt) · [Technik und Sicherheit](TECHNIK%20UND%20SICHERHEIT.txt) · [Læs mig](L%C3%86S%20MIG.txt)

## Hent / Download

* **[Seneste udgivelse (Releases)](https://github.com/knudkp/onesftp/releases/latest)** – `OneSFTP.exe` + SHA-256, bygget automatisk af GitHub Actions fra koden her.
* Fra 1.7.4 har hver udgivelse også et fødselsbevis (`OneSFTP.exe.sigstore.json`), der beviser, at exe-filen er bygget af GitHub fra præcis denne kode. Efterprøv med `gh attestation verify OneSFTP.exe --repo knudkp/onesftp`.
* Også på [knuds.net/knudepunktet](https://knuds.net/knudepunktet) (onesftp.zip med samme exe-fil).
* Om OneSFTP viser exe-filens SHA-256, så du kan sammenligne.
* [Code signing policy](CODE_SIGNING_POLICY.md) – Free code signing provided by [SignPath.io](https://about.signpath.io/), certificate by [SignPath Foundation](https://signpath.org/) (once accepted).

## Det kan OneSFTP

* To paneler med lokale filer og servere – samme taster som WinSCP og Total Commander (F5 kopiér, F6 flyt, F7 mappe, F8 slet, F3/F4 vis/rediger).
* Forbindelser til SFTP, SCP, FTP, FTPES, FTPS, WebDAV, Amazon S3 og kompatible, Azure Blob, Windows-delinger, HTTP/HTTPS (læsning) og TFTP.
* Site Manager med gemte forbindelser, SSH-nøgler (OpenSSH, PEM, PuTTY .ppk) og import fra WinSCP, FileZilla og PuTTY.
* Synkronisering og sammenligning af mapper, overførselskø med genoptagelse, hastighedsbegrænsning.
* Drevvælger med alle drevtyper, også netværksdrev.
* Arkiver som mapper (som i Total Commander): zip, 7z, rar, tar.gz/xz/zst, iso, cab – udpak, pak ind og ret, lokalt og på servere; Alt+F5 laver nye arkiver.
* Skærmlås (Ctrl+Alt+L), mens overførsler kører videre – lås op med Windows Hello.
* Master-adgangskode (kun koder eller hele programmet), bærbar tilstand, automatisk backup og gendannelse.
* Til firmaer: central styring med gruppepolitik/Intune (ADMX i mappen `admx`), revisionslog til Windows' hændelseslog og fælles standarder fra netværket.
* Lyst, mørkt og høj kontrast-tema; dansk, tysk og engelsk.

## Sikkerhed i korte træk

* Kvantesikker SSH-nøgleudveksling (ML-KEM: mlkem768x25519-sha256 m.fl.) via OpenSSL 3.5 LTS
* Master-adgangskode med Argon2id (256 MiB) og AES-256-GCM; ellers Windows DPAPI
* TLS via Windows Schannel (1.2/1.3) med kontrol af tilbagekaldte certifikater
* Control Flow Guard, CET-skyggestak, ACG, streng håndtagskontrol, DLL'er kun fra System32 og kun signeret af Microsoft
* Arkiver læses og skrives kun i en isoleret hjælpeproces i en Windows-sandkasse (AppContainer: intet netværk, ingen adgang til dine filer)
* Alle fortolkere af data udefra er fuzz-testet (libFuzzer + ASan/UBSan) – automatisk ved hver ændring
* OneSFTP's egne filer (indstillinger, log, godkendte servere) kan kun læses af brugeren selv
* Automatisk, uafhængig kontrol ved hver ændring: CodeQL-kodeanalyse og OpenSSF Scorecard (se *Security*-fanen)
* Nøgler: OpenSSH, PEM og PuTTY .ppk (v2 og v3 med Argon2) – konverteres i hukommelsen, intet skrives til disk
* Ingen telemetri. Den eneste automatiske netværksadgang er et valgfrit opdateringstjek (se [Code signing policy](CODE_SIGNING_POLICY.md#privacy-policy)).

## Byg selv

1. Installér [MSYS2](https://www.msys2.org/) og åbn **MSYS2 CLANG64**.
2. Gå til mappen med koden og kør `./byg.sh`.

`byg.sh` kontrollerer al libssh2- og OpenSSL-kildekode mod `libssh2.sha256` og `openssl.sha256` og bygger ikke, hvis en eneste fil er ændret. Bagefter kontrolleres, at CFG og CET er med i `OneSFTP.exe`. Samme byg kører automatisk i GitHub Actions (`.github/workflows/byg.yml`).

## Licens

MIT – se [LICENSE](LICENSE). Indbygget tredjepartskode: libssh2 (BSD-3-Clause), OpenSSL (Apache-2.0), libarchive (BSD-2-Clause), zlib (Zlib), bzip2 (bzip2-1.0.6), xz/liblzma (0BSD), zstd (BSD-3-Clause) – licensteksterne ligger i [TREDJEPARTSLICENSER.txt](TREDJEPARTSLICENSER.txt) og i programmet (Hjælp → Licenser).

---

## English

OneSFTP is a two-panel file transfer client for Windows 11 in the style of WinSCP and Total Commander, written in plain C (Win32) and shipped as a single exe file without installation. UI in Danish, German and English.

**Security highlights:** quantum-safe SSH key exchange (ML-KEM hybrids) via OpenSSL 3.5 LTS, Argon2id-protected master password, TLS via Windows Schannel with revocation checks, Control Flow Guard, CET shadow stack, ACG, strict handle checks, DLLs only from System32 and only Microsoft-signed, parsers fuzz-tested automatically on every change, own files readable only by the user, automatic CodeQL analysis and OpenSSF Scorecard on every change, PuTTY .ppk keys (v2/v3) supported directly, no telemetry. The only automatic network access is an optional daily update check – see the [privacy policy](CODE_SIGNING_POLICY.md#privacy-policy).

**Download:** [latest release](https://github.com/knudkp/onesftp/releases/latest) (`OneSFTP.exe` + SHA-256, built by GitHub Actions from this repository; from 1.7.4 also a signed build-provenance attestation – verify with `gh attestation verify OneSFTP.exe --repo knudkp/onesftp`).

**Features:** two panels (local and remote) with WinSCP/Total Commander keys; SFTP, SCP, FTP, FTPES, FTPS, WebDAV, S3-compatible, Azure Blob, SMB, HTTP/HTTPS (read) and TFTP; Site Manager with SSH keys (OpenSSH, PEM, PuTTY .ppk) and import from WinSCP, FileZilla and PuTTY; folder sync and compare, resumable transfer queue, speed limits; drive selector incl. network drives; archives as folders like Total Commander (zip, 7z, rar, tar.gz/xz/zst, iso, cab – extract, pack and edit, locally and on servers, Alt+F5 creates new ones) with all archive code in an AppContainer sandbox; screen lock (Ctrl+Alt+L) while transfers continue, unlocked with Windows Hello; master password, portable mode, automatic backup; for companies: Group Policy/Intune management (ADMX), audit log to the Windows event log and shared defaults from the network.

**Build:** install MSYS2, open *MSYS2 CLANG64*, run `./byg.sh`. All third-party source is verified by SHA-256 before every build. The same build runs in GitHub Actions.

**Code signing:** see the [Code signing policy](CODE_SIGNING_POLICY.md). Free code signing provided by SignPath.io, certificate by SignPath Foundation (once accepted).

**Contributing / security:** see [CONTRIBUTING.md](CONTRIBUTING.md) (incl. test policy) and [SECURITY.md](SECURITY.md) (private vulnerability reporting, response within 14 days). Bidrag og sikkerhedshuller: samme to filer (dansk og engelsk).

**License:** MIT. Bundled: libssh2 (BSD-3-Clause), OpenSSL (Apache-2.0), libarchive (BSD-2-Clause), zlib (Zlib), bzip2 (bzip2-1.0.6), xz/liblzma (0BSD), zstd (BSD-3-Clause) – texts in [TREDJEPARTSLICENSER.txt](TREDJEPARTSLICENSER.txt).

© 2026 Knud Kjølhede Petersen · [Støt udviklingen / Support development](https://paypal.me/knudkp)
