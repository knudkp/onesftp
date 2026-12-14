/* fz18: søg efter filer (Alt+F7) – mønster- og tekstmatch fra jobs.c (wild1, wild_any, match_at, buf_contains).
   Tekstsøgningen læser også filer fra servere (højst 5 MB i hukommelsen), så indholdet er fjendtligt.
   Input: 2 bytes L (little-endian, højst 1024), derefter L bytes "mønster", resten er "navn"/"filindhold".
   Kontrollerer:
   - wild1 og wild_any giver det samme som en enkel, uafhængig model (dynamisk programmering) –
     og bliver ikke langsomme (libFuzzer's -timeout fanger eksponentiel tid)
   - match_at/buf_contains læser aldrig uden for bufferen (AddressSanitizer)
   - teksten findes altid, når den er sat ind i indholdet som UTF-16, UTF-8 eller ANSI */
#include "soeg18.inc"

/* ---- tegntabeller som i fold_init (Windows: CharLowerBuffW og tegnsæt 1252) ---- */
static WCHAR g_foldtab[65536];
static const WCHAR cp1252[32] = {0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160,
                                 0x2039, 0x152, 0x8D, 0x17D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013,
                                 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178};
static void tables(void)
{
    if (g_fold) return;
    for (int i = 0; i < 65536; i++) g_foldtab[i] = (WCHAR)i;
    for (int i = 'A'; i <= 'Z'; i++) g_foldtab[i] = (WCHAR)(i + 32);
    for (int i = 0xC0; i <= 0xDE; i++) if (i != 0xD7) g_foldtab[i] = (WCHAR)(i + 32);
    for (int i = 0x391; i <= 0x3A9; i++) if (i != 0x3A2) g_foldtab[i] = (WCHAR)(i + 32);       /* græsk */
    for (int i = 0x410; i <= 0x42F; i++) g_foldtab[i] = (WCHAR)(i + 32);                         /* kyrillisk */
    g_foldtab[0x160] = 0x161; g_foldtab[0x152] = 0x153; g_foldtab[0x17D] = 0x17E; g_foldtab[0x178] = 0xFF;
    for (int i = 0; i < 256; i++) g_ansi[i] = (WCHAR)i;
    for (int i = 0; i < 32; i++) g_ansi[0x80 + i] = cp1252[i];
    g_fold = g_foldtab;
}

/* ---- uafhængig model af jokertegn-match: '*' = vilkårlig følge, '?' = ét tegn, ellers a-z ens ---- */
static int ref_wild(const char *p, const char *s)
{
    size_t pl = strlen(p), sl = strlen(s);
    unsigned char *dp = calloc((pl + 1) * (sl + 1), 1);         /* dp[i*(sl+1)+j]: p[i..] passer på s[j..] */
    if (!dp) abort();
#define D(i, j) dp[(size_t)(i) * (sl + 1) + (j)]
    D(pl, sl) = 1;
    for (size_t i = pl; i-- > 0;)
        for (size_t j = sl + 1; j-- > 0;) {
            if (p[i] == '*') D(i, j) = D(i + 1, j) || (j < sl && D(i, j + 1));
            else if (j < sl && (p[i] == '?' || tolower((unsigned char)p[i]) == tolower((unsigned char)s[j]))) D(i, j) = D(i + 1, j + 1);
        }
    int r = D(0, 0);
#undef D
    free(dp);
    return r;
}

/* model af wild_any: stykker adskilt af ; eller , (mellemrum foran/bagved tæller ikke);
   et stykke uden * og ? betyder "indeholder"; stykker på 256 tegn eller mere springes over */
static int ref_any(const char *pats, const char *name)
{
    if (!pats[0]) return 1;
    size_t n = strlen(pats), a = 0;
    while (a < n) {
        while (a < n && (pats[a] == ';' || pats[a] == ',' || pats[a] == ' ')) a++;
        size_t b = a;
        while (b < n && pats[b] != ';' && pats[b] != ',') b++;
        size_t e = b;
        while (e > a && pats[e - 1] == ' ') e--;
        if (e > a && e - a < 256) {
            char *one = malloc(e - a + 3);
            int wild = 0;
            for (size_t k = a; k < e; k++) if (pats[k] == '*' || pats[k] == '?') wild = 1;
            if (wild) { memcpy(one, pats + a, e - a); one[e - a] = 0; }
            else { one[0] = '*'; memcpy(one + 1, pats + a, e - a); one[e - a + 1] = '*'; one[e - a + 2] = 0; }
            int r = ref_wild(one, name);
            free(one);
            if (r) return 1;
        }
        a = b;
    }
    return 0;
}

/* ---- kodning af teksten (oprindelige tegn, før de gøres små) ---- */
static size_t enc16(const WCHAR *t, size_t n, unsigned char *o)
{
    for (size_t i = 0; i < n; i++) { o[2 * i] = (unsigned char)t[i]; o[2 * i + 1] = (unsigned char)(t[i] >> 8); }
    return n * 2;
}
static size_t enc8(const WCHAR *t, size_t n, unsigned char *o)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned c = t[i];
        if (c < 0x80) o[k++] = (unsigned char)c;
        else if (c < 0x800) { o[k++] = (unsigned char)(0xC0 | c >> 6); o[k++] = (unsigned char)(0x80 | (c & 0x3F)); }
        else { o[k++] = (unsigned char)(0xE0 | c >> 12); o[k++] = (unsigned char)(0x80 | ((c >> 6) & 0x3F)); o[k++] = (unsigned char)(0x80 | (c & 0x3F)); }
    }
    return k;
}
static size_t encansi(const WCHAR *t, size_t n, unsigned char *o)    /* 0 = kan ikke skrives i tegnsættet */
{
    for (size_t i = 0; i < n; i++) {
        int f = -1;
        for (int b = 1; b < 256 && f < 0; b++) if (g_ansi[b] == t[i]) f = b;
        if (f < 0) return 0;
        o[i] = (unsigned char)f;
    }
    return n;
}

static void must_find(const unsigned char *body, size_t bl, size_t at, const unsigned char *e, size_t el,
                      const WCHAR *pw, size_t pl)
{
    unsigned char *b = malloc(bl + el);                         /* præcis så stor: ASan fanger læsning ud over */
    memcpy(b, body, at);
    memcpy(b + at, e, el);
    memcpy(b + at + el, body + at, bl - at);
    if (!buf_contains(b, bl + el, pw, pl)) __builtin_trap();
    free(b);
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    if (n < 2 || n > 4096) return 0;
    tables();
    size_t L = (size_t)(d[0] | d[1] << 8) % 1025;               /* mønstre over 256 tegn skal også prøves */
    if (L > n - 2) L = n - 2;
    const uint8_t *pat = d + 2, *rest = d + 2 + L;
    size_t rl = n - 2 - L;

    /* 1) navnemønstre */
    char *p = malloc(L + 1), *s = malloc(rl + 1);
    for (size_t i = 0; i < L; i++) p[i] = pat[i] ? (char)pat[i] : 'x';
    p[L] = 0;
    size_t sl = rl < 300 ? rl : 300;
    for (size_t i = 0; i < sl; i++) s[i] = rest[i] ? (char)rest[i] : 'y';
    s[sl] = 0;
    if (wild1(p, s) != ref_wild(p, s)) __builtin_trap();
    if (wild_any(p, s) != ref_any(p, s)) __builtin_trap();
    free(p);
    free(s);

    /* 2) tekst i filindhold: mønsteret er UTF-16-tegn fra de første bytes (højst 32 tegn, aldrig 0) */
    WCHAR orig[32], pw[32];
    size_t pl = 0;
    for (size_t i = 0; i + 1 < L && pl < 32; i += 2) {
        WCHAR c = (WCHAR)(pat[i] | pat[i + 1] << 8);
        if (c) orig[pl++] = c;
    }
    if (!pl) return 0;
    for (size_t i = 0; i < pl; i++) pw[i] = g_fold[orig[i]];
    unsigned char *body = malloc(rl ? rl : 1);
    memcpy(body, rest, rl);
    (void)buf_contains(body, rl, pw, pl);                       /* tilfældigt indhold: må ikke læse uden for */
    for (size_t i = 0; i < rl; i++) (void)match_at(body, rl, i, pw, pl);
    size_t at = rl ? (size_t)rest[0] % (rl + 1) : 0;
    unsigned char e[32 * 3];
    must_find(body, rl, at, e, enc16(orig, pl, e), pw, pl);
    must_find(body, rl, at, e, enc8(orig, pl, e), pw, pl);
    size_t el = encansi(orig, pl, e);
    if (el) must_find(body, rl, at, e, el, pw, pl);
    free(body);
    return 0;
}
