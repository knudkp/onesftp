/*
 * OneSFTP - glossary.c : ordbog – fagord forklaret på almindeligt dansk (Indstillinger → System → Ordbog)
 * (c) 2026 Knud Kjølhede Petersen
 * Teksterne oversættes som alle andre via filerne i mappen sprog.
 */
#include "onesftp.h"
#include "lang.h"

static const struct { const wchar_t *term, *text; } G[] = {
    {L"ACG (Arbitrary Code Guard)",
     L"En Windows-beskyttelse, der forhindrer, at der opstår ny kørbar kode i programmets hukommelse. Gør det meget sværere for et angreb at køre sin egen kode inde i OneSFTP."},
    {L"Argon2id",
     L"En moderne metode til at lave en krypteringsnøgle ud fra en adgangskode. Den bruger bevidst meget hukommelse og tid, så det er ekstremt dyrt at gætte koden – også med grafikkort. OneSFTP bruger den til master-adgangskoden og til eksportfiler."},
    {L"Azure Blob Storage",
     L"Microsofts lager til filer i skyen. Man logger ind med lagerkontoens navn og en kontonøgle."},
    {L"Backup",
     L"En kopi af dine indstillinger og forbindelser. OneSFTP tager automatisk en, når noget ændres, og gemmer de 10 seneste. Adgangskoder i backuppen er krypteret som i originalen."},
    {L"CET (Control-flow Enforcement Technology)",
     L"En beskyttelse i nyere processorer (Intel/AMD), der holder styr på, hvor et program skal hoppe tilbage til. Stopper en hel klasse af angreb (ROP), hvis pc'en og Windows understøtter det."},
    {L"Certifikat",
     L"Serverens digitale id-kort ved TLS (FTPS, https). Det er udstedt af en betroet udsteder og bekræfter, at du taler med den rigtige server."},
    {L"CFG (Control Flow Guard)",
     L"En Windows-beskyttelse, der kontrollerer, at programmet kun hopper til gyldige steder i sin egen kode. Gør mange typer angreb ubrugelige."},
    {L"DPAPI",
     L"Windows' egen kryptering, der er bundet til din Windows-bruger. Gemte adgangskoder krypteres med den, så kun du – logget ind på din pc – kan bruge dem."},
    {L"Fingeraftryk (værtsnøgle)",
     L"En kort, unik \"kontrolsum\" af serverens nøgle. Første gang du forbinder, godkender du den; ændrer den sig senere, advarer OneSFTP, fordi nogen kan udgive sig for at være serveren."},
    {L"FTP",
     L"En gammel protokol til filoverførsel. Uden TLS sendes brugernavn, adgangskode og filer UKRYPTERET og kan læses af andre på netværket. Brug hellere SFTP eller FTP med TLS."},
    {L"FTPES (FTP med eksplicit TLS)",
     L"Almindelig FTP på port 21, hvor forbindelsen skiftes over til kryptering (TLS), før du logger ind. Det sikre valg, hvis serveren ikke har SFTP."},
    {L"FTPS (implicit TLS)",
     L"FTP, hvor hele forbindelsen er krypteret fra start, normalt på port 990."},
    {L"Gruppepolitik (GPO) / Intune",
     L"Værktøjer, som en IT-afdeling bruger til at styre indstillinger på mange pc'er på én gang. OneSFTP kan styres sådan; låste indstillinger vises gråt med \"Låst af din organisation\"."},
    {L"Hændelseslog / SIEM",
     L"Windows' fælles log over hændelser. Med revisionsloggen slået til skriver OneSFTP logins, overførsler og sikkerhedshændelser dertil, så firmaets overvågning (SIEM) kan samle dem op."},
    {L"Livstegn (keepalive)",
     L"En lille besked, der sendes, når der ikke sker noget, så serveren eller en router ikke lukker forbindelsen."},
    {L"Mark of the Web",
     L"Et mærke, Windows sætter på filer hentet fra internettet. Så advarer Windows (SmartScreen), hvis du senere prøver at køre en hentet fil."},
    {L"Master-adgangskode",
     L"En kode, du selv vælger, som beskytter dine gemte koder – eller hele programmet. Glemmer du den, kan dataene ikke gendannes; så skal OneSFTP nulstilles."},
    {L"ML-KEM (kvantesikker)",
     L"En ny, standardiseret metode til at aftale krypteringsnøgler, som også holder mod fremtidige kvantecomputere. OneSFTP bruger den først ved SSH/SFTP, når serveren kan."},
    {L"Passiv FTP",
     L"Den måde, FTP normalt åbner dataforbindelser på i dag: din pc forbinder til serveren. OneSFTP sender altid kun data til serverens egen adresse."},
    {L"PPK (PuTTY-nøgle)",
     L"Det filformat, PuTTY og WinSCP gemmer SSH-nøgler i. OneSFTP kan bruge dem direkte (version 2 og 3)."},
    {L"S3",
     L"Amazons lager til filer i skyen – og mange andre udbydere, der bruger samme sprog (fx Wasabi, Backblaze, MinIO). Man logger ind med en Access Key og en Secret Key."},
    {L"SCP",
     L"En ældre, enkel måde at kopiere filer over SSH. SFTP kan mere og bør foretrækkes."},
    {L"SFTP",
     L"Filoverførsel over SSH. Alt er krypteret – login, kommandoer og filer. Det anbefalede valg til webhoteller og servere."},
    {L"SSH-nøgle",
     L"Et nøglepar, der bruges i stedet for (eller sammen med) en adgangskode. Den offentlige del ligger på serveren; den private bliver hos dig og bør være beskyttet med en adgangssætning."},
    {L"TFTP",
     L"En meget enkel protokol uden login og uden kryptering. Bruges typisk til at hente og sende konfiguration til routere og switche på det lokale netværk."},
    {L"Tilbagekaldt certifikat",
     L"Et certifikat, udstederen har erklæret ugyldigt før tid (fx fordi nøglen er stjålet). OneSFTP afviser altid tilbagekaldte certifikater; med streng kontrol afvises også certifikater, hvis status ikke kan tjekkes."},
    {L"TLS",
     L"Krypteringen bag https og FTPS. TLS 1.2 og 1.3 er sikre; ældre versioner er altid slået fra i OneSFTP."},
    {L"WebDAV",
     L"Filoverførsel over http/https – fx til Nextcloud, SharePoint-lignende tjenester og NAS'er. Brug https, så forbindelsen er krypteret."},
};

int glossary_count(void) { return (int)(sizeof G / sizeof G[0]); }
const wchar_t *glossary_term(int i) { return i >= 0 && i < glossary_count() ? TR(G[i].term) : L""; }
const wchar_t *glossary_text(int i) { return i >= 0 && i < glossary_count() ? TR(G[i].text) : L""; }
