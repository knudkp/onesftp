# OneSFTP

**Sikker filoverførsel til Windows 11 – én exe-fil, ingen installation.**
*Secure file transfer for Windows 11 – one exe file, no installation.* (English below)

SFTP · SCP · FTP · FTPES · FTPS · WebDAV · Amazon S3 (+ R2, B2, Wasabi, DigitalOcean Spaces, MinIO) · Azure Blob · Windows-deling (SMB) · HTTP/HTTPS (læsning) · TFTP

OneSFTP er en filoverførselsklient med to paneler i stil med WinSCP og Total Commander – samme tastatur, samme arbejdsgang. Skrevet i ren C (Win32), uden .NET, Java, Python, telemetri eller reklamer. Brugerfladen findes på dansk, tysk og engelsk.

[Code signing policy](CODE_SIGNING_POLICY.md) · [Teknik og sikkerhed](TEKNIK%20OG%20SIKKERHED.txt) · [Technical and security](TECHNICAL%20AND%20SECURITY.txt) · [Technik und Sicherheit](TECHNIK%20UND%20SICHERHEIT.txt) · [Læs mig](L%C3%86S%20MIG.txt)

## Hent / Download

* Færdig udgave: [knuds.net/knudepunktet](https://knuds.net/knudepunktet) (onesftp.zip)
* Hvert byg herfra ligger også under *Actions* → seneste kørsel → *Artifacts* (OneSFTP.exe + SHA-256).
* Om OneSFTP viser exe-filens SHA-256, så du kan sammenligne.

## Sikkerhed i korte træk

* Kvantesikker SSH-nøgleudveksling (ML-KEM: mlkem768x25519-sha256 m.fl.) via OpenSSL 3.5 LTS
* Master-adgangskode med Argon2id (256 MiB) og AES-256-GCM; ellers Windows DPAPI
* TLS via Windows Schannel (1.2/1.3) med kontrol af tilbagekaldte certifikater
* Control Flow Guard, CET-skyggestak, ACG, streng håndtagskontrol, DLL'er kun fra System32 og kun signeret af Microsoft
* Alle fortolkere af data udefra er fuzz-testet (libFuzzer + ASan/UBSan)
* Automatisk, uafhængig kontrol ved hver ændring: CodeQL-kodeanalyse og OpenSSF Scorecard (se *Security*-fanen)
* Nøgler: OpenSSH, PEM og PuTTY .ppk (v2 og v3 med Argon2) – konverteres i hukommelsen, intet skrives til disk
* Ingen telemetri. Den eneste automatiske netværksadgang er et valgfrit opdateringstjek (se [Code signing policy](CODE_SIGNING_POLICY.md#privacy-policy)).

## Byg selv

1. Installér [MSYS2](https://www.msys2.org/) og åbn **MSYS2 CLANG64**.
2. Gå til mappen med koden og kør `./byg.sh`.

`byg.sh` kontrollerer al libssh2- og OpenSSL-kildekode mod `libssh2.sha256` og `openssl.sha256` og bygger ikke, hvis en eneste fil er ændret. Bagefter kontrolleres, at CFG og CET er med i `OneSFTP.exe`. Samme byg kører automatisk i GitHub Actions (`.github/workflows/byg.yml`).

## Licens

MIT – se [LICENSE](LICENSE). Indbygget tredjepartskode: libssh2 (BSD-3-Clause), OpenSSL (Apache-2.0).

---

## English

OneSFTP is a two-panel file transfer client for Windows 11 in the style of WinSCP and Total Commander, written in plain C (Win32) and shipped as a single exe file without installation. UI in Danish, German and English.

**Security highlights:** quantum-safe SSH key exchange (ML-KEM hybrids) via OpenSSL 3.5 LTS, Argon2id-protected master password, TLS via Windows Schannel with revocation checks, Control Flow Guard, CET shadow stack, ACG, strict handle checks, DLLs only from System32 and only Microsoft-signed, fuzz-tested parsers, automatic CodeQL analysis and OpenSSF Scorecard on every change, PuTTY .ppk keys (v2/v3) supported directly, no telemetry. The only automatic network access is an optional daily update check – see the [privacy policy](CODE_SIGNING_POLICY.md#privacy-policy).

**Build:** install MSYS2, open *MSYS2 CLANG64*, run `./byg.sh`. All third-party source is verified by SHA-256 before every build. The same build runs in GitHub Actions.

**Code signing:** see the [Code signing policy](CODE_SIGNING_POLICY.md). Free code signing provided by SignPath.io, certificate by SignPath Foundation (once accepted).

**License:** MIT. Bundled: libssh2 (BSD-3-Clause), OpenSSL (Apache-2.0).

© 2026 Knud Kjølhede Petersen · [Støt udviklingen / Support development](https://paypal.me/knudkp)
