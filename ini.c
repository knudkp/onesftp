/*
 * OneSFTP - ini.c : lille INI-lager i hukommelsen, som kan gemmes krypteret
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Bruges til sites.ini, så hele filen (værter, brugere, koder) kan krypteres
 * med master-adgangskoden, når "Hele programmet" er valgt.
 */
#include "onesftp.h"

#define ENC_MAGIC "ONESFTP-ENC1\n"

typedef struct IniKV { wchar_t *k, *v; } IniKV;
typedef struct IniSec { wchar_t *name; IniKV *kv; int n, cap; } IniSec;
struct Ini { IniSec *s; int n, cap; };

/* ---------- sikre filer (evt. krypteret) ---------- */
char *sfile_read(const wchar_t *path, size_t *len, int *wasenc)
{
    if (wasenc) *wasenc = 0;
    *len = 0;
    FILE *f = _wfopen(path, L"rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc(sz + 2);
    sz = (long)fread(b, 1, sz, f);
    fclose(f);
    b[sz] = b[sz + 1] = 0;
    if (sz >= (long)strlen(ENC_MAGIC) && !memcmp(b, ENC_MAGIC, strlen(ENC_MAGIC))) {
        if (wasenc) *wasenc = 1;
        BYTE *plain = NULL;
        DWORD pn = 0;
        if (secure_unwrap(b + strlen(ENC_MAGIC), &plain, &pn)) { free(b); return NULL; }   /* låst / forkert nøgle */
        free(b);
        char *r = malloc(pn + 2);
        memcpy(r, plain, pn);
        r[pn] = r[pn + 1] = 0;
        SecureZeroMemory(plain, pn);
        free(plain);
        *len = pn;
        return r;
    }
    *len = (size_t)sz;
    return b;
}

int sfile_write(const wchar_t *path, const char *data, size_t len, int encrypt)
{
    wchar_t tmp[MAX_PATH + 8];
    _snwprintf(tmp, MAX_PATH + 8, L"%s.ny", path);
    FILE *f = wfopen_own(tmp, L"wb", 1);
    if (!f) return -1;
    int ok = 1;
    if (encrypt) {
        char *b64 = NULL;
        if (secure_wrap((const BYTE *)data, (DWORD)len, &b64)) { fclose(f); DeleteFileW(tmp); return -1; }
        fputs(ENC_MAGIC, f);
        fputs(b64, f);
        free(b64);
    } else ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) || !ok) { DeleteFileW(tmp); return -1; }
    return MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
}

/* ---------- INI ---------- */
static IniSec *sec_find(Ini *ini, const wchar_t *name, int create)
{
    for (int i = 0; i < ini->n; i++) if (!_wcsicmp(ini->s[i].name, name)) return &ini->s[i];
    if (!create) return NULL;
    if (ini->n == ini->cap) { ini->cap = ini->cap ? ini->cap * 2 : 16; ini->s = realloc(ini->s, ini->cap * sizeof(IniSec)); }
    IniSec *s = &ini->s[ini->n++];
    memset(s, 0, sizeof *s);
    s->name = _wcsdup(name);
    return s;
}

Ini *ini_new(void) { return calloc(1, sizeof(Ini)); }

/* Fortolk INI-tekst fra hukommelsen (UTF-8, evt. med BOM, eller UTF-16 LE med BOM).
   maxsec/maxkeys > 0 begrænser antal sektioner og nøgler pr. sektion (bruges til fremmede
   filer ved import, så en ondsindet fil ikke kan få programmet til at hænge). */
Ini *ini_parse(const char *raw, size_t len, int maxsec, int maxkeys)
{
    Ini *ini = ini_new();
    wchar_t *text;
    if (len >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {   /* UTF-16 (gammelt format) */
        size_t wl = (len - 2) / 2;
        text = malloc((wl + 1) * sizeof(wchar_t));
        memcpy(text, raw + 2, wl * 2);
        text[wl] = 0;
    } else {
        const char *u = raw;
        if (len >= 3 && !memcmp(raw, "\xEF\xBB\xBF", 3)) u += 3;
        text = u2w(u);
    }
    if (!text) return ini;
    size_t textlen = wcslen(text);
    IniSec *cur = NULL;
    wchar_t *next = text;
    while (next && *next) {
        wchar_t *line = next;
        wchar_t *eol = wcspbrk(line, L"\r\n");
        if (eol) { *eol = 0; next = eol + 1; while (*next == L'\r' || *next == L'\n') next++; }
        else next = NULL;
        while (*line == L' ' || *line == L'\t') line++;
        if (*line == L'[') {
            wchar_t *e = wcschr(line, L']');
            if (e) {
                *e = 0;
                cur = sec_find(ini, line + 1, 0);
                if (!cur && maxsec > 0 && ini->n >= maxsec) { cur = NULL; break; }
                if (!cur) cur = sec_find(ini, line + 1, 1);
            }
            continue;
        }
        if (!cur || *line == L';' || !*line) continue;
        wchar_t *eq = wcschr(line, L'=');
        if (!eq) continue;
        *eq = 0;
        if (maxkeys > 0 && cur->n >= maxkeys && !ini_get(ini, cur->name, line)) continue;
        ini_set(ini, cur->name, line, eq + 1);
    }
    SecureZeroMemory(text, textlen * sizeof(wchar_t));
    free(text);
    return ini;
}

/* status: 0 ok, 1 fil findes ikke (tom), -1 kunne ikke læses (krypteret og låst) */
Ini *ini_load(const wchar_t *path, int *status)
{
    size_t len;
    int enc;
    if (status) *status = 0;
    char *raw = sfile_read(path, &len, &enc);
    if (!raw) {
        if (status) *status = GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES ? 1 : -1;
        return ini_new();
    }
    Ini *ini = ini_parse(raw, len, 0, 0);
    SecureZeroMemory(raw, len);
    free(raw);
    return ini;
}

int ini_save(Ini *ini, const wchar_t *path, int encrypt)
{
    size_t cap = 4096, len = 0;
    wchar_t *w = malloc(cap * sizeof(wchar_t));
#define ADD(str) do { size_t l_ = wcslen(str); if (len + l_ + 8 > cap) { cap = (cap + l_) * 2; w = realloc(w, cap * sizeof(wchar_t)); } \
                      memcpy(w + len, str, l_ * sizeof(wchar_t)); len += l_; } while (0)
    for (int i = 0; i < ini->n; i++) {
        IniSec *s = &ini->s[i];
        ADD(L"[");
        ADD(s->name);
        ADD(L"]\r\n");
        for (int k = 0; k < s->n; k++) {
            ADD(s->kv[k].k);
            ADD(L"=");
            ADD(s->kv[k].v);
            ADD(L"\r\n");
        }
        ADD(L"\r\n");
    }
#undef ADD
    w[len] = 0;
    char *u = w2u(w);
    SecureZeroMemory(w, len * sizeof(wchar_t));
    free(w);
    size_t ul = strlen(u);
    char *out = malloc(ul + 4);
    memcpy(out, "\xEF\xBB\xBF", 3);
    memcpy(out + 3, u, ul + 1);
    SecureZeroMemory(u, ul);
    free(u);
    int r = sfile_write(path, out, ul + 3, encrypt);
    SecureZeroMemory(out, ul + 3);
    free(out);
    return r;
}

const wchar_t *ini_get(Ini *ini, const wchar_t *sec, const wchar_t *key)
{
    IniSec *s = sec_find(ini, sec, 0);
    if (!s) return NULL;
    for (int k = 0; k < s->n; k++) if (!_wcsicmp(s->kv[k].k, key)) return s->kv[k].v;
    return NULL;
}

void ini_set(Ini *ini, const wchar_t *sec, const wchar_t *key, const wchar_t *val)
{
    IniSec *s = sec_find(ini, sec, val != NULL);
    if (!s) return;
    for (int k = 0; k < s->n; k++)
        if (!_wcsicmp(s->kv[k].k, key)) {
            SecureZeroMemory(s->kv[k].v, wcslen(s->kv[k].v) * sizeof(wchar_t));
            free(s->kv[k].v);
            if (val) { s->kv[k].v = _wcsdup(val); return; }
            free(s->kv[k].k);
            s->kv[k] = s->kv[--s->n];
            return;
        }
    if (!val) return;
    if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 16; s->kv = realloc(s->kv, s->cap * sizeof(IniKV)); }
    s->kv[s->n].k = _wcsdup(key);
    s->kv[s->n].v = _wcsdup(val);
    s->n++;
}

void ini_delsec(Ini *ini, const wchar_t *sec)
{
    for (int i = 0; i < ini->n; i++)
        if (!_wcsicmp(ini->s[i].name, sec)) {
            for (int k = 0; k < ini->s[i].n; k++) {
                SecureZeroMemory(ini->s[i].kv[k].v, wcslen(ini->s[i].kv[k].v) * sizeof(wchar_t));
                free(ini->s[i].kv[k].k);
                free(ini->s[i].kv[k].v);
            }
            free(ini->s[i].kv);
            free(ini->s[i].name);
            memmove(&ini->s[i], &ini->s[i + 1], (ini->n - i - 1) * sizeof(IniSec));
            ini->n--;
            return;
        }
}

/* nøglerne i en sektion (i filens rækkefølge); frigiv med free() på hver og på listen */
int ini_keys(Ini *ini, const wchar_t *sec, wchar_t ***keys)
{
    IniSec *s = sec_find(ini, sec, 0);
    int n = s ? s->n : 0;
    *keys = calloc(n + 1, sizeof(wchar_t *));
    for (int i = 0; i < n; i++) (*keys)[i] = _wcsdup(s->kv[i].k);
    return n;
}

int ini_sections(Ini *ini, wchar_t ***names)
{
    *names = calloc(ini->n + 1, sizeof(wchar_t *));
    for (int i = 0; i < ini->n; i++) (*names)[i] = _wcsdup(ini->s[i].name);
    return ini->n;
}

void ini_free(Ini *ini)
{
    if (!ini) return;
    while (ini->n) ini_delsec(ini, ini->s[0].name);
    free(ini->s);
    free(ini);
}
