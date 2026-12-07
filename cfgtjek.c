/*
 * OneSFTP - cfgtjek.c : kontrollerer en færdig OneSFTP.exe før udgivelse (bruges af byg.sh)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Med Control Flow Guard (CFG) stopper Windows programmet med det samme (0xC0000409),
 * hvis den kalder en funktion i exe-filen, som ikke står i CFG-tabellen. Windows kalder
 * selv programmets TLS-callbacks ved start og ved hver ny tråd – så de SKAL stå der.
 * Det skete i den første 1.7.0, fordi dele af mingw's C-runtime var bygget uden CFG.
 *
 * Kontrollerer: CFG-flag og -tabel, CET-mærket, DependentLoadFlags og at alle
 * TLS-callbacks og indgangspunktet er gyldige CFG-mål.  Returnerer 0 = alt OK.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static unsigned char *g_d;
static size_t g_n;

typedef struct { uint32_t va, vs, raw, rs; } Sec;
static Sec g_s[96];
static int g_ns;

static int64_t rva2off(uint64_t rva)
{
    for (int i = 0; i < g_ns; i++)
        if (rva >= g_s[i].va && rva < (uint64_t)g_s[i].va + (g_s[i].vs > g_s[i].rs ? g_s[i].vs : g_s[i].rs)) {
            uint64_t o = rva - g_s[i].va;
            if (o >= g_s[i].rs) return -1;
            return (int64_t)(g_s[i].raw + o);
        }
    return -1;
}

static int rd(uint64_t rva, void *out, size_t n)
{
    int64_t o = rva2off(rva);
    if (o < 0 || (size_t)o + n > g_n) return -1;
    memcpy(out, g_d + o, n);
    return 0;
}

static int cmpu32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "brug: cfgtjek OneSFTP.exe\n"); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "FEJL: kan ikke åbne %s\n", argv[1]); return 2; }
    fseek(f, 0, SEEK_END);
    g_n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    g_d = malloc(g_n);
    if (!g_d || fread(g_d, 1, g_n, f) != g_n) { fprintf(stderr, "FEJL: kan ikke læse filen\n"); return 2; }
    fclose(f);
    if (g_n < 0x200 || g_d[0] != 'M' || g_d[1] != 'Z') { fprintf(stderr, "FEJL: ikke en exe-fil\n"); return 2; }
    uint32_t pe;
    memcpy(&pe, g_d + 0x3c, 4);
    if (pe + 24 + 240 > g_n || memcmp(g_d + pe, "PE\0\0", 4)) { fprintf(stderr, "FEJL: ikke en PE-fil\n"); return 2; }
    uint16_t nsec, optsz, magic, dllch;
    memcpy(&nsec, g_d + pe + 6, 2);
    memcpy(&optsz, g_d + pe + 20, 2);
    const unsigned char *opt = g_d + pe + 24;
    memcpy(&magic, opt, 2);
    if (magic != 0x20b) { fprintf(stderr, "FEJL: ikke 64-bit\n"); return 2; }
    uint64_t base;
    uint32_t entry;
    memcpy(&entry, opt + 16, 4);
    memcpy(&base, opt + 24, 8);
    memcpy(&dllch, opt + 70, 2);
    const unsigned char *dd = opt + 112;               /* datakatalog */
    uint32_t tlsrva, lcrva, dbgrva, dbgsz;
    memcpy(&tlsrva, dd + 9 * 8, 4);
    memcpy(&lcrva, dd + 10 * 8, 4);
    memcpy(&dbgrva, dd + 6 * 8, 4);
    memcpy(&dbgsz, dd + 6 * 8 + 4, 4);
    const unsigned char *sh = opt + optsz;
    g_ns = nsec > 96 ? 96 : nsec;
    for (int i = 0; i < g_ns; i++) {
        memcpy(&g_s[i].vs, sh + 40 * i + 8, 4);
        memcpy(&g_s[i].va, sh + 40 * i + 12, 4);
        memcpy(&g_s[i].rs, sh + 40 * i + 16, 4);
        memcpy(&g_s[i].raw, sh + 40 * i + 20, 4);
    }
    int fejl = 0;

    if (!(dllch & 0x4000)) { printf("FEJL: exe-filen er ikke mærket med Control Flow Guard\n"); fejl++; }
    if (!(dllch & 0x0040) || !(dllch & 0x0100) || !(dllch & 0x0020)) { printf("FEJL: ASLR/DEP/høj entropi mangler\n"); fejl++; }

    /* load config: CFG-tabel og DependentLoadFlags */
    unsigned char lc[0x140];
    memset(lc, 0, sizeof lc);
    uint32_t *fids = NULL;
    uint64_t nfid = 0;
    if (!lcrva || rd(lcrva, lc, 0x94)) { printf("FEJL: ingen load config (CFG kan ikke virke)\n"); fejl++; }
    else {
        uint32_t lcsize;
        memcpy(&lcsize, lc, 4);
        if (lcsize > sizeof lc) lcsize = sizeof lc;
        rd(lcrva, lc, lcsize);
        uint16_t dlf;
        uint64_t tab, cnt;
        uint32_t gflags;
        memcpy(&dlf, lc + 78, 2);
        memcpy(&tab, lc + 128, 8);
        memcpy(&cnt, lc + 136, 8);
        memcpy(&gflags, lc + 144, 4);
        uint32_t stride = 4 + ((gflags >> 28) & 0xF);
        if (!(dlf & 0x800)) printf("Bemærk: DependentLoadFlags er ikke 'kun System32'\n");
        if (!(gflags & 0x100) || !tab || !cnt) { printf("FEJL: CFG-tabellen mangler\n"); fejl++; }
        else {
            fids = malloc(cnt * 4);
            nfid = cnt;
            for (uint64_t i = 0; i < cnt; i++)
                if (rd(tab - base + i * stride, &fids[i], 4)) { printf("FEJL: CFG-tabellen kan ikke læses\n"); fejl++; nfid = i; break; }
            qsort(fids, nfid, 4, cmpu32);
            printf("CFG-tabel: %llu funktioner\n", (unsigned long long)nfid);
        }
    }
#define I_CFG(rva) (fids && bsearch(&(uint32_t){(uint32_t)(rva)}, fids, nfid, 4, cmpu32))

    if (fids && !I_CFG(entry)) { printf("FEJL: indgangspunktet står ikke i CFG-tabellen\n"); fejl++; }

    /* TLS-callbacks */
    if (tlsrva && fids) {
        uint64_t cbva;
        if (rd(tlsrva + 24, &cbva, 8) == 0 && cbva) {
            for (int i = 0; i < 64; i++) {
                uint64_t cb;
                if (rd(cbva - base + 8 * i, &cb, 8) || !cb) break;
                int ok = I_CFG(cb - base) ? 1 : 0;
                printf("TLS-callback %d: %s\n", i + 1, ok ? "OK" : "FEJL – står ikke i CFG-tabellen (programmet vil gå ned med 0xC0000409)");
                if (!ok) fejl++;
            }
        }
    }

    /* CET-mærket ligger i debug-kataloget (type 20 = extended DLL characteristics) */
    int cet = 0;
    for (uint32_t o = 0; dbgrva && o + 28 <= dbgsz; o += 28) {
        unsigned char e[28];
        if (rd(dbgrva + o, e, 28)) break;
        uint32_t type, sz, rva;
        memcpy(&type, e + 12, 4);
        memcpy(&sz, e + 16, 4);
        memcpy(&rva, e + 20, 4);
        if (type == 20 && sz >= 4) {
            uint32_t ex = 0;
            rd(rva, &ex, 4);
            if (ex & 1) cet = 1;
        }
    }
    if (!cet) { printf("FEJL: CET-mærket (CETCOMPAT) mangler\n"); fejl++; }

    free(fids);
    free(g_d);
    if (fejl) { printf("RESULTAT: %d FEJL – udgiv IKKE denne exe-fil\n", fejl); return 1; }
    printf("RESULTAT: OK – CFG, CET, ASLR/DEP og alle TLS-callbacks er i orden\n");
    return 0;
}
