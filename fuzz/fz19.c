/* fz19: ikonlinjen – knapperne fra settings.ini og importerede filer (tb_parse, tb_format, tb_effective_ext i ikonlinje.c).
   En eksportfil kan komme fra en fremmed, så linjerne er fjendtlige.
   Input: 1 byte "cap" (bufferstørrelse til tb_format), resten er linjen som UTF-16LE (stopper ved 0).
   Kontrollerer – med en enkel, uafhængig model:
   - der læses og skrives aldrig uden for bufferne (AddressSanitizer), heller ikke med små buffere
   - en godkendt knap har kun gyldige tegn (ingen styre- eller retningstegn) i alle felter
   - lokale stier: altid fulde ("X:\" eller "\\server\deling"), aldrig \\?\ eller \\.\, aldrig ".." eller ":" efter drevet,
     aldrig punktum/mellemrum sidst i et led
   - filnavne på en server er aldrig stier; kommandoer er altid tal 1-65535
   - skriv → læs giver præcis den samme knap (og den samme linje)
   - endelsen, Windows bruger, findes også bag punktum og mellemrum til sidst ("a.exe. " = exe) */
#include "ikon19.inc"

static int bad(unsigned c)
{
    return c < 0x20 || c == 0x7F || (c >= 0x80 && c <= 0x9F) || (c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E) ||
           (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF || (c >= 0xFFF9 && c <= 0xFFFB);
}

static void must_clean(const wchar_t *s)
{
    for (; *s; s++) if (bad((unsigned)*s)) abort();
}

static void must_local(const wchar_t *p)
{
    size_t n = wcslen(p);
    if (n < 3 || n >= TB_PATH) abort();
    int drive = ((p[0] | 32) >= 'a' && (p[0] | 32) <= 'z') && p[1] == ':' && p[2] == '\\';
    int unc = p[0] == '\\' && p[1] == '\\';
    if (!drive && !unc) abort();
    if (unc && (p[2] == '?' || p[2] == '.' || p[2] == '\\')) abort();
    for (size_t i = drive ? 2 : 0; i < n; i++)
        if (p[i] == ':' || p[i] == '/' || p[i] == '*' || p[i] == '?' || p[i] == '"' || p[i] == '<' || p[i] == '>' || p[i] == '|') abort();
    /* led for led */
    size_t i = drive ? 3 : 2;
    while (i <= n) {
        size_t j = i;
        while (j < n && p[j] != '\\') j++;
        size_t l = j - i;
        if (l == 2 && p[i] == '.' && p[i + 1] == '.') abort();
        if (l == 1 && p[i] == '.') abort();
        if (l && (p[j - 1] == '.' || p[j - 1] == ' ')) abort();
        i = j + 1;
    }
}

static void same(const TbItem *a, const TbItem *b)
{
    if (a->kind != b->kind || wcscmp(a->label, b->label) || wcscmp(a->a, b->a) || wcscmp(a->b, b->b) || wcscmp(a->c, b->c)) abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    if (n < 1) return 0;
    const unsigned first = d[0];
    size_t cap = first % 64 + 1;             /* lille buffer til tb_format: 1..64 */
    if (first >= 192) cap = TB_LINE;
    d++;
    n--;
    size_t m = n / 2;
    if (m > 3000) m = 3000;
    wchar_t *line = malloc((m + 1) * sizeof(wchar_t));
    if (!line) return 0;
    size_t k = 0;
    for (; k < m; k++) {
        wchar_t c = (wchar_t)(d[2 * k] | (d[2 * k + 1] << 8));
        if (!c) break;
        line[k] = c;
    }
    line[k] = 0;

    /* endelsen */
    wchar_t ext[16];
    if (tb_effective_ext(line, ext, 16)) {
        size_t el = wcslen(ext);
        if (!el || el >= 16) abort();
        for (size_t i = 0; i < el; i++) if (ext[i] >= 'A' && ext[i] <= 'Z') abort();
    }
    {                                        /* model: "<navn>.exe" efterfulgt af punktum/mellemrum er stadig .exe */
        wchar_t t[64], e2[16];
        size_t tl = k < 20 ? k : 20;
        for (size_t i = 0; i < tl; i++) t[i] = (line[i] == '.' || line[i] == ' ' || line[i] == '\\' || line[i] == '/') ? 'x' : line[i];
        wcscpy(t + tl, L"a.ExE");
        size_t extra = first % 5;
        for (size_t i = 0; i < extra; i++) t[tl + 5 + i] = (i & 1) ? ' ' : '.';
        t[tl + 5 + extra] = 0;
        if (!tb_effective_ext(t, e2, 16) || wcscmp(e2, L"exe")) abort();
    }

    TbItem *it = calloc(1, sizeof *it), *back = calloc(1, sizeof *back);
    wchar_t *out = malloc(TB_LINE * sizeof(wchar_t)), *small = malloc(cap * sizeof(wchar_t));
    if (!it || !back || !out || !small) abort();
    if (tb_parse(line, it) == 0) {
        must_clean(it->label);
        must_clean(it->a);
        must_clean(it->b);
        must_clean(it->c);
        if (wcslen(it->label) >= TB_LABEL) abort();
        switch (it->kind) {
        case 'C': {
            long v = 0;
            for (const wchar_t *q = it->a; *q; q++) { if (*q < '0' || *q > '9') abort(); v = v * 10 + (*q - '0'); }
            if (v < 1 || v > 65535 || it->b[0] || it->c[0]) abort();
            break;
        }
        case 'F': case 'D':
            must_local(it->a);
            if (it->b[0] || it->c[0]) abort();
            break;
        case 'S':
            if (!it->a[0] || wcschr(it->a, '[') || wcschr(it->a, ']') || it->b[0] || it->c[0]) abort();
            break;
        case 'R':
            if (!it->a[0] || !it->b[0]) abort();
            if (it->c[0] && (wcschr(it->c, '/') || wcschr(it->c, '\\') || !wcscmp(it->c, L"..") || !wcscmp(it->c, L"."))) abort();
            break;
        default: abort();
        }
        /* skriv → læs */
        if (tb_format(it, out, TB_LINE) == 0) {
            if (tb_parse(out, back) != 0) abort();
            same(it, back);
            if (wcscmp(out, line) && tb_parse(line, back) == 0) {
                /* en anden stavemåde af den samme knap er kun tilladt for tomme felter til sidst */
                size_t ol = wcslen(out);
                if (wcsncmp(out, line, ol)) abort();
                for (const wchar_t *q = line + ol; *q; q++) if (*q != '\t') abort();
            }
        }
        /* lille buffer: aldrig skrevet uden for, og "for lang" er ærligt */
        if (tb_format(it, small, cap) == 0) {
            if (wcslen(small) >= cap) abort();
            if (tb_parse(small, back) != 0) abort();
            same(it, back);
        }
    }
    free(it);
    free(back);
    free(out);
    free(small);
    free(line);
    return 0;
}
