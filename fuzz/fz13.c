/* fz13: importfil -> ini_parse (med og uden grænser), sektioner, nøgler, navne og servere */
#include "ini13.inc"
static char *w2u_simple(const wchar_t *w)
{
    size_t n = wcslen(w);
    char *u = malloc(n * 4 + 1), *o = u;
    for (size_t i = 0; i < n; i++) {
        unsigned c = (unsigned)w[i];
        if (c < 0x80) *o++ = (char)c;
        else if (c < 0x800) { *o++ = (char)(0xC0 | (c >> 6)); *o++ = (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { *o++ = (char)(0xE0 | (c >> 12)); *o++ = (char)(0x80 | ((c >> 6) & 0x3F)); *o++ = (char)(0x80 | (c & 0x3F)); }
        else { *o++ = (char)(0xF0 | ((c >> 18) & 7)); *o++ = (char)(0x80 | ((c >> 12) & 0x3F)); *o++ = (char)(0x80 | ((c >> 6) & 0x3F)); *o++ = (char)(0x80 | (c & 0x3F)); }
    }
    *o = 0;
    return u;
}
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    if (n > 300000) return 0;
    char *raw = malloc(n + 4);
    memcpy(raw, d, n);
    memset(raw + n, 0, 4);
    for (int lim = 0; lim < 2; lim++) {
        if (!lim && n > 30000) continue;
        Ini *ini = ini_parse(raw, n, lim ? 2000 : 0, lim ? 300 : 0);
        wchar_t **secs;
        int ns = ini_sections(ini, &secs);
        for (int i = 0; i < ns; i++) {
            if (!wcsncasecmp(secs[i], L_SITEPFX, 5)) xp_name_ok(secs[i] + 5);
            xp_name_ok(secs[i]);
            wchar_t **k;
            int nk = ini_keys(ini, secs[i], &k);
            for (int j = 0; j < nk; j++) {
                const wchar_t *v = ini_get(ini, secs[i], k[j]);
                if (v) {
                    char *u = w2u_simple(v), h[512], ty[64], fp[256];
                    if (xp_hostline_ok(u, h, ty, fp) && (!strlen(h) || !strlen(ty) || !strlen(fp))) abort();
                    free(u);
                }
                free(k[j]);
            }
            free(k);
            free(secs[i]);
        }
        free(secs);
        ini_set(ini, L"OneSFTP", L"Format", L"1");
        ini_set(ini, L"OneSFTP", L"Format", NULL);
        ini_free(ini);
    }
    /* rå hostlinje direkte */
    char h[512], ty[64], fp[256];
    xp_hostline_ok(raw, h, ty, fp);
    free(raw);
    return 0;
}
