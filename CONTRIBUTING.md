# Bidrag til OneSFTP / Contributing to OneSFTP

*English below.*

OneSFTP er en lille, gratis og sikker filoverførselsklient til Windows 11. Målet er **sikkerhed først** og en **enkel, solid brugerflade** – ikke flest mulige funktioner.

## Sådan bidrager du

* **Fejl og ønsker:** opret et [issue](https://github.com/knudkp/onesftp/issues). Skriv, hvilken version du bruger (Hjælp → Om), hvad du gjorde, hvad du forventede, og hvad der skete. Vedhæft gerne loggen (Ctrl+L) – adgangskoder logges aldrig.
* **Sikkerhedshuller:** **ikke** i et issue – se [SECURITY.md](SECURITY.md).
* **Kode:** lav en pull request mod `main`. Beskriv, hvad den ændrer, og hvorfor.

## Krav til kode

* **C (C17) og Win32 API**, ingen nye eksterne biblioteker eller DLL'er. libssh2 og OpenSSL ligger med i repoet og kontrolleres med SHA-256 før hvert byg – de opdateres kun samlet og dokumenteret.
* **Byg uden advarsler** med `byg.sh` (clang, `-Wall -Wextra`). Byggeriet på GitHub skal være grønt.
* **Sikker kode:** ny kode bruger ikke `strcpy`/`strcat`/`sprintf` – brug `scpy`, `sappendf` og `snprintf`. Al data udefra (servere, filer, sprogfiler) behandles som fjendtlig. Adgangskoder må aldrig logges eller skrives ukrypteret til disk.
* **Kryptografi:** brug kun OpenSSL, libssh2 og Windows' egne funktioner (Schannel, BCrypt, DPAPI) – aldrig egen kryptografi.
* **Tekster** skrives på dansk i koden og oversættes i `sprog/en.txt` og `sprog/de.txt` (selvtesten `/langtest` fanger manglende oversættelser).

## Test – regel

**Ny funktionalitet skal have test.** Det gælder i den form, der passer:

* **Selvtest** i programmet (`/vaulttest`, `/cfgtest`, `/logtest`, `/importtest`, `/langtest`, `/portabletest`, `/enterprisetest`). De kører automatisk på GitHub ved hver ændring. Kør selv: `OneSFTP.exe /cfgtest C:\sti\til\log.txt` – afslutningskode 0 = OK.
* **Fuzz-test** for al ny kode, der læser data udefra (`fuzz/` – se `fuzz/LÆS MIG.txt`). De kører også automatisk på GitHub.
* **Protokoltest** mod en rigtig server for nye protokoller eller funktioner i en protokol (`OneSFTP.exe /test <url> <log>`).

En pull request, der tilføjer funktionalitet uden test, bliver ikke flettet ind.

---

## Contributing (English)

OneSFTP is a small, free and secure file transfer client for Windows 11. The goal is **security first** and a **simple, solid user interface** – not the most features.

* **Bugs and requests:** open an [issue](https://github.com/knudkp/onesftp/issues) with the version (Help → About), what you did, what you expected and what happened. The log (Ctrl+L) helps – passwords are never logged.
* **Security issues:** **not** in an issue – see [SECURITY.md](SECURITY.md).
* **Code:** open a pull request against `main` and describe what it changes and why.

**Requirements:** C17 and the Win32 API, no new external libraries or DLLs; build without warnings with `byg.sh` (clang, `-Wall -Wextra`); no `strcpy`/`strcat`/`sprintf` in new code (use `scpy`, `sappendf`, `snprintf`); treat all external data as hostile; never log or store passwords unencrypted; never implement cryptography yourself (use OpenSSL, libssh2, Schannel, BCrypt, DPAPI). User-facing texts are Danish in the code and translated in `sprog/en.txt` and `sprog/de.txt`.

**Test policy:** new functionality must come with tests – a self-test in the program (run automatically on GitHub for every change), a fuzz target for any new code that parses external data (`fuzz/`, also run automatically), and a protocol test against a real server for protocol changes. Pull requests that add functionality without tests are not merged.
