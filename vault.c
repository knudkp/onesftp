/*
 * OneSFTP - vault.c : master-adgangskode
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Nøgle = Argon2id(master-adgangskode, tilfældigt salt, 256 MiB, 3 runder, 4 spor) – RFC 9106.
 *   Ældre data (PBKDF2-HMAC-SHA256, 1.000.000 runder) kan stadig låses op og opgraderes
 *   automatisk til Argon2id første gang, koden indtastes.
 * Hver gemt kode = AES-256-GCM(nøgle) og derefter Windows DPAPI.
 * Bærbar tilstand: kun AES-256-GCM(nøgle), så data kan bruges på alle pc'er (kræver master-adgangskoden).
 * Nøglen ligger kun i hukommelsen (krypteret med CryptProtectMemory), mens boksen er åben.
 */
#define LOG_CAT LC_SECURITY
#include "onesftp.h"
#include <shlobj.h>
#include <bcrypt.h>
#include <openssl/kdf.h>
#include <openssl/core_names.h>
#include <openssl/params.h>
#include <openssl/thread.h>
#include <openssl/crypto.h>

#define VAULT_ITER 1000000

static BYTE g_key[32];
static int g_haveKey = 0;

static void vini(wchar_t *out)
{
    wchar_t d[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(out, MAX_PATH, L"%s\\settings.ini", d);
}

static int rd(const wchar_t *k, BYTE *out, int cap)
{
    wchar_t ini[MAX_PATH], w[256];
    vini(ini);
    GetPrivateProfileStringW(L"Vault", k, L"", w, 256, ini);
    if (!w[0]) return 0;
    char b[300];
    w2ub(w, b, sizeof b);
    return b64dec(b, out, cap);
}

static void wr(const wchar_t *k, const BYTE *v, int n)
{
    wchar_t ini[MAX_PATH];
    vini(ini);
    if (!v) { WritePrivateProfileStringW(L"Vault", k, NULL, ini); return; }
    char b[300];
    b64enc(v, n, b, 0);
    wchar_t *w = u2w(b);
    WritePrivateProfileStringW(L"Vault", k, w, ini);
    free(w);
}

static int derive(const wchar_t *pw, const BYTE *salt, int sl, ULONGLONG iter, BYTE key[32])
{
    BCRYPT_ALG_HANDLE h;
    if (BCryptOpenAlgorithmProvider(&h, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG)) return -1;
    char *u = w2u(pw);
    NTSTATUS st = BCryptDeriveKeyPBKDF2(h, (PUCHAR)u, (ULONG)strlen(u), (PUCHAR)salt, (ULONG)sl, iter, key, 32, 0);
    SecureZeroMemory(u, strlen(u));
    free(u);
    BCryptCloseAlgorithmProvider(h, 0);
    return st ? -1 : 0;
}

/* ---------------- Argon2id (RFC 9106) via OpenSSL ----------------
   Hukommelsestung: hvert gæt koster 256 MiB RAM, så grafikkort og specialchips
   ikke kan prøve milliarder af koder i sekundet, som de kan med PBKDF2. */
static int argon2x(const char *alg, const BYTE *pw, size_t pl, const BYTE *salt, size_t sl, const BYTE *secret, size_t secl,
                   const BYTE *ad, size_t adl, uint32_t t, uint32_t m, uint32_t lanes, BYTE *out, size_t outl)
{
    static int maxthr = -1;
    if (maxthr < 0) maxthr = OSSL_set_max_threads(NULL, 4) == 1 ? 4 : 1;
    uint32_t thr = (uint32_t)maxthr < lanes ? (uint32_t)maxthr : lanes;
    for (;;) {
        EVP_KDF *k = EVP_KDF_fetch(NULL, alg, NULL);
        if (!k) return -1;
        EVP_KDF_CTX *c = EVP_KDF_CTX_new(k);
        EVP_KDF_free(k);
        if (!c) return -1;
        OSSL_PARAM p[10], *q = p;
        *q++ = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_PASSWORD, (void *)pw, pl);
        *q++ = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT, (void *)salt, sl);
        if (secl) *q++ = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SECRET, (void *)secret, secl);
        if (adl) *q++ = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_ARGON2_AD, (void *)ad, adl);
        *q++ = OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ITER, &t);
        *q++ = OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_MEMCOST, &m);
        *q++ = OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_LANES, &lanes);
        *q++ = OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_THREADS, &thr);
        *q = OSSL_PARAM_construct_end();
        int ok = EVP_KDF_derive(c, out, outl, p) == 1;
        EVP_KDF_CTX_free(c);
        if (ok) return 0;
        if (thr <= 1) { OPENSSL_cleanse(out, outl); return -1; }
        thr = 1;                                              /* ingen tråde til rådighed: regn i én tråd */
    }
}

static int argon2id(const BYTE *pw, size_t pl, const BYTE *salt, size_t sl, const BYTE *secret, size_t secl,
                    const BYTE *ad, size_t adl, uint32_t t, uint32_t m, uint32_t lanes, BYTE *out, size_t outl)
{
    return argon2x("ARGON2ID", pw, pl, salt, sl, secret, secl, ad, adl, t, m, lanes, out, outl);
}

/* til PuTTY-nøgler (ppk.c): variant 0 = Argon2d, 1 = Argon2i, 2 = Argon2id */
int ppk_argon2(int variant, const unsigned char *pw, size_t pl, const unsigned char *salt, size_t sl,
               unsigned t, unsigned m, unsigned p, unsigned char *out, size_t outl)
{
    static const char *const names[] = {"ARGON2D", "ARGON2I", "ARGON2ID"};
    if (variant < 0 || variant > 2) return -1;
    return argon2x(names[variant], pw, pl, salt, sl, NULL, 0, NULL, 0, t, m, p, out, outl);
}

void kdf_default(Kdf *k)
{
    k->argon = 1;
    k->iter = KDF_A2_TIME;
    k->memKiB = KDF_A2_MEM;
    k->lanes = KDF_A2_LANES;
}

/* grænser: beskytter mod en ændret fil, der beder om 100 GB RAM, eller om næsten ingen beskyttelse */
int kdf_valid(const Kdf *k)
{
    if (k->argon)
        return k->iter >= 1 && k->iter <= KDF_A2_TIME_MAX && k->lanes >= 1 && k->lanes <= KDF_A2_LANES_MAX &&
               k->memKiB >= KDF_A2_MEM_MIN && k->memKiB <= KDF_A2_MEM_MAX && k->memKiB >= 8 * k->lanes;
    return k->iter >= XP_ITER_MIN && k->iter <= XP_ITER_MAX;
}

int kdf_derive(const wchar_t *pw, const BYTE *salt, int sl, const Kdf *k, BYTE key[32])
{
    if (sl < 16 || !kdf_valid(k)) return -1;
    if (!k->argon) return derive(pw, salt, sl, k->iter, key);
    char *u = w2u(pw);
    size_t ul = strlen(u);
    int r = argon2id((const BYTE *)u, ul, salt, (size_t)sl, NULL, 0, NULL, 0, k->iter, k->memKiB, k->lanes, key, 32);
    SecureZeroMemory(u, ul);
    free(u);
    return r;
}

void kdf_desc(const Kdf *k, char *out, int n)
{
    if (k->argon) snprintf(out, n, "Argon2id (%u MiB, %u runder, %u spor)", k->memKiB / 1024, k->iter, k->lanes);
    else snprintf(out, n, "PBKDF2-HMAC-SHA256 (%u runder)", k->iter);
}

/* RFC 9106, afsnit 5.3 (Argon2id testvektor). 0 = korrekt */
int kdf_selftest(void)
{
    BYTE pw[32], salt[16], sec[8], ad[12], out[32];
    static const BYTE want[32] = {0x0d, 0x64, 0x0d, 0xf5, 0x8d, 0x78, 0x76, 0x6c, 0x08, 0xc0, 0x37, 0xa3, 0x4a, 0x8b, 0x53, 0xc9,
                                  0xd0, 0x1e, 0xf0, 0x45, 0x2d, 0x75, 0xb6, 0x5e, 0xb5, 0x25, 0x20, 0xe9, 0x6b, 0x01, 0xe6, 0x59};
    memset(pw, 1, sizeof pw);
    memset(salt, 2, sizeof salt);
    memset(sec, 3, sizeof sec);
    memset(ad, 4, sizeof ad);
    if (argon2id(pw, 32, salt, 16, sec, 8, ad, 12, 3, 32, 4, out, 32)) return -1;
    return memcmp(out, want, 32) ? -1 : 0;
}

/* læs boksens KDF fra settings.ini */
static void vault_kdf(Kdf *k)
{
    wchar_t ini[MAX_PATH], a[32];
    vini(ini);
    GetPrivateProfileStringW(L"Vault", L"KDF", L"", a, 32, ini);
    memset(k, 0, sizeof *k);
    if (!_wcsicmp(a, L"argon2id")) {
        k->argon = 1;
        k->iter = GetPrivateProfileIntW(L"Vault", L"Time", 0, ini);
        k->memKiB = GetPrivateProfileIntW(L"Vault", L"Mem", 0, ini);
        k->lanes = GetPrivateProfileIntW(L"Vault", L"Lanes", 0, ini);
    } else if (!a[0]) {
        k->iter = GetPrivateProfileIntW(L"Vault", L"Iter", VAULT_ITER, ini);
    } else k->iter = 0;                                       /* ukendt metode: kan ikke låses op */
}

static void vault_kdf_write(const Kdf *k)
{
    wchar_t ini[MAX_PATH], b[16];
    vini(ini);
    if (k->argon) {
        WritePrivateProfileStringW(L"Vault", L"KDF", L"argon2id", ini);
        _snwprintf(b, 16, L"%u", k->memKiB);
        WritePrivateProfileStringW(L"Vault", L"Mem", b, ini);
        _snwprintf(b, 16, L"%u", k->iter);
        WritePrivateProfileStringW(L"Vault", L"Time", b, ini);
        _snwprintf(b, 16, L"%u", k->lanes);
        WritePrivateProfileStringW(L"Vault", L"Lanes", b, ini);
        WritePrivateProfileStringW(L"Vault", L"Iter", NULL, ini);
    } else {
        WritePrivateProfileStringW(L"Vault", L"KDF", NULL, ini);
        WritePrivateProfileStringW(L"Vault", L"Mem", NULL, ini);
        WritePrivateProfileStringW(L"Vault", L"Time", NULL, ini);
        WritePrivateProfileStringW(L"Vault", L"Lanes", NULL, ini);
        _snwprintf(b, 16, L"%u", k->iter);
        WritePrivateProfileStringW(L"Vault", L"Iter", b, ini);
    }
}

int vault_kdf_is_argon(void)
{
    Kdf k;
    vault_kdf(&k);
    return k.argon;
}

static int hmac(const BYTE key[32], const char *msg, BYTE out[32])
{
    BCRYPT_ALG_HANDLE a;
    BCRYPT_HASH_HANDLE h;
    if (BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG)) return -1;
    if (BCryptCreateHash(a, &h, NULL, 0, (PUCHAR)key, 32, 0)) { BCryptCloseAlgorithmProvider(a, 0); return -1; }
    BCryptHashData(h, (PUCHAR)msg, (ULONG)strlen(msg), 0);
    BCryptFinishHash(h, out, 32, 0);
    BCryptDestroyHash(h);
    BCryptCloseAlgorithmProvider(a, 0);
    return 0;
}

static int gcm(int enc, const BYTE key[32], BYTE *nonce, const BYTE *in, DWORD n, BYTE *out, BYTE *tag)
{
    BCRYPT_ALG_HANDLE a;
    BCRYPT_KEY_HANDLE k;
    if (BCryptOpenAlgorithmProvider(&a, BCRYPT_AES_ALGORITHM, NULL, 0)) return -1;
    BCryptSetProperty(a, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM, sizeof(BCRYPT_CHAIN_MODE_GCM), 0);
    if (BCryptGenerateSymmetricKey(a, &k, NULL, 0, (PUCHAR)key, 32, 0)) { BCryptCloseAlgorithmProvider(a, 0); return -1; }
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO ai;
    BCRYPT_INIT_AUTH_MODE_INFO(ai);
    ai.pbNonce = nonce;
    ai.cbNonce = 12;
    ai.pbTag = tag;
    ai.cbTag = 16;
    ULONG r = 0;
    NTSTATUS st = enc ? BCryptEncrypt(k, (PUCHAR)in, n, &ai, NULL, 0, out, n, &r, 0)
                      : BCryptDecrypt(k, (PUCHAR)in, n, &ai, NULL, 0, out, n, &r, 0);
    BCryptDestroyKey(k);
    BCryptCloseAlgorithmProvider(a, 0);
    return st ? -1 : 0;
}

static void key_get(BYTE out[32])
{
    memcpy(out, g_key, 32);
    CryptUnprotectMemory(out, 32, CRYPTPROTECTMEMORY_SAME_PROCESS);
}

static void key_store(const BYTE k[32])
{
    memcpy(g_key, k, 32);
    CryptProtectMemory(g_key, 32, CRYPTPROTECTMEMORY_SAME_PROCESS);
    g_haveKey = 1;
}

int vault_enabled(void)
{
    BYTE c[40];
    return rd(L"Check", c, sizeof c) == 32;
}

int vault_unlocked(void) { return g_haveKey; }

void vault_lock(void)
{
    if (g_haveKey) applog("Master-adgangskoden er låst (nøglen er slettet fra hukommelsen)");
    SecureZeroMemory(g_key, sizeof g_key);
    g_haveKey = 0;
}

static int vault_rekey(const wchar_t *newpw, int announce, const Kdf *want);

int vault_unlock(const wchar_t *pw)
{
    BYTE salt[32], check[40], key[32], h[32];
    int sl = rd(L"Salt", salt, sizeof salt);
    if (sl < 16 || rd(L"Check", check, sizeof check) != 32) return -1;
    wchar_t ini[MAX_PATH];
    vini(ini);
    Kdf kd;
    vault_kdf(&kd);
    if (!kdf_valid(&kd)) { applog("FEJL: master-adgangskodens nøgleafledning i settings.ini er ugyldig eller ændret"); return -1; }
    if (kdf_derive(pw, salt, sl, &kd, key) || hmac(key, "OneSFTP-vault-check", h)) return -1;
    int diff = 0;
    for (int i = 0; i < 32; i++) diff |= h[i] ^ check[i];
    if (diff) {
        SecureZeroMemory(key, 32);
        wchar_t b[32];
        _snwprintf(b, 32, L"%u", GetPrivateProfileIntW(L"Vault", L"Fails", 0, ini) + 1);
        WritePrivateProfileStringW(L"Vault", L"Fails", b, ini);
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        _snwprintf(b, 32, L"%llu", ((u64)ft.dwHighDateTime << 32) | ft.dwLowDateTime);
        WritePrivateProfileStringW(L"Vault", L"LastFail", b, ini);
        applog("Advarsel: forkert master-adgangskode indtastet");
        return -1;
    }
    WritePrivateProfileStringW(L"Vault", L"Fails", NULL, ini);
    WritePrivateProfileStringW(L"Vault", L"LastFail", NULL, ini);
    key_store(key);
    SecureZeroMemory(key, 32);
    applog("Master-adgangskoden er låst op");
    if (!kd.argon) {                                          /* gammel PBKDF2: opgradér til Argon2id */
        if (vault_rekey(pw, 0, NULL) == 0) applog("Master-adgangskoden er opgraderet fra PBKDF2 til Argon2id");
        else applog("Advarsel: master-adgangskoden kunne ikke opgraderes til Argon2id (beholder PBKDF2)");
    }
    return 0;
}

int vault_encrypt(const BYTE *in, DWORD n, BYTE **out, DWORD *on)
{
    if (!g_haveKey) return -1;
    BYTE key[32];
    key_get(key);
    BYTE *o = malloc(12 + n + 16);
    BCryptGenRandom(NULL, o, 12, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    int r = gcm(1, key, o, in, n, o + 12, o + 12 + n);
    SecureZeroMemory(key, 32);
    if (r) { free(o); return -1; }
    *out = o;
    *on = 12 + n + 16;
    return 0;
}

int vault_decrypt(const BYTE *in, DWORD n, BYTE **out, DWORD *on)
{
    if (!g_haveKey || n < 28) return -1;
    BYTE key[32], nonce[12], tag[16];
    key_get(key);
    DWORD cn = n - 28;
    memcpy(nonce, in, 12);
    memcpy(tag, in + 12 + cn, 16);
    BYTE *o = malloc(cn + 2);
    int r = gcm(0, key, nonce, in + 12, cn, o, tag);
    SecureZeroMemory(key, 32);
    if (r) { free(o); return -1; }
    o[cn] = o[cn + 1] = 0;
    *out = o;
    *on = cn;
    return 0;
}

/* ---------------- eksportfil: adgangskoder krypteret med en kode, brugeren vælger ----------------
   Nøgle = Argon2id(kode, tilfældigt salt) (format 2) – gamle filer (format 1) brugte PBKDF2.
   Hver adgangskode krypteres med AES-256-GCM sammen med forbindelsens navn, så en kode ikke
   kan flyttes til en anden forbindelse. */
int xp_derive(const wchar_t *pw, const BYTE *salt, int sl, const Kdf *k, BYTE key[32])
{
    return kdf_derive(pw, salt, sl, k, key);
}

int xp_check(const BYTE key[32], BYTE out[32])
{
    return hmac(key, "OneSFTP-export-check-v1", out);
}

/* ctx = forbindelsens navn. out = base64(nonce | data | tag). 0 = ok */
int xp_seal(const BYTE key[32], const wchar_t *ctx, const wchar_t *pw, char *out, int cap)
{
    char *c = w2u(ctx), *p = w2u(pw);
    size_t cl = strlen(c), pl = strlen(p), n = cl + 1 + pl;
    BYTE *plain = malloc(n + 1), *o = malloc(12 + n + 16);
    memcpy(plain, c, cl);
    plain[cl] = '\n';
    memcpy(plain + cl + 1, p, pl);
    BCryptGenRandom(NULL, o, 12, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    int r = gcm(1, key, o, plain, (DWORD)n, o + 12, o + 12 + n);
    SecureZeroMemory(plain, n);
    SecureZeroMemory(p, pl);
    free(plain); free(p); free(c);
    if (!r && (int)((12 + n + 16 + 2) / 3 * 4 + 1) <= cap) b64enc(o, (int)(12 + n + 16), out, 0);
    else r = -1;
    free(o);
    return r;
}

/* 0 = ok; -1 = forkert kode/ødelagt; -2 = koden hører til en anden forbindelse */
int xp_open(const BYTE key[32], const wchar_t *ctx, const char *b64, wchar_t *out, int cap)
{
    out[0] = 0;
    size_t bl = strlen(b64);
    if (bl < 40 || bl > 4096) return -1;
    BYTE *in = malloc(bl), *plain;
    int n = b64dec(b64, in, (int)bl);
    if (n < 29) { free(in); return -1; }
    DWORD cn = (DWORD)n - 28;
    BYTE nonce[12], tag[16];
    memcpy(nonce, in, 12);
    memcpy(tag, in + 12 + cn, 16);
    plain = malloc(cn + 1);
    int r = gcm(0, key, nonce, in + 12, cn, plain, tag);
    free(in);
    if (r) { free(plain); return -1; }
    plain[cn] = 0;
    char *c = w2u(ctx);
    size_t cl = strlen(c);
    if (cn < cl + 1 || memcmp(plain, c, cl) || plain[cl] != '\n' || memchr(plain, 0, cn)) r = -2;
    else u2wb((char *)plain + cl + 1, out, cap);
    free(c);
    SecureZeroMemory(plain, cn);
    free(plain);
    return r;
}

void xp_random(BYTE *b, int n)
{
    BCryptGenRandom(NULL, b, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
}

/* ---------------- niveauer og fuld kryptering ---------------- */
int vault_level(void)
{
    if (!vault_enabled()) return VL_OFF;
    wchar_t ini[MAX_PATH];
    vini(ini);
    int l = GetPrivateProfileIntW(L"Vault", L"Level", VL_PASSWORDS, ini);
    return l == VL_FULL ? VL_FULL : VL_PASSWORDS;
}

int vault_full(void) { return g_haveKey && vault_level() == VL_FULL; }

int vault_fail_count(void)
{
    wchar_t ini[MAX_PATH];
    vini(ini);
    return (int)GetPrivateProfileIntW(L"Vault", L"Fails", 0, ini);
}

int vault_delay_ms(void)
{
    wchar_t ini[MAX_PATH], b[32];
    vini(ini);
    UINT fails = GetPrivateProfileIntW(L"Vault", L"Fails", 0, ini);
    if (!fails) return 0;
    GetPrivateProfileStringW(L"Vault", L"LastFail", L"0", b, 32, ini);
    u64 last = _wcstoui64(b, NULL, 10);
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    u64 now = ((u64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    u64 wait = 1000ULL << (fails > 7 ? 6 : fails - 1);     /* 1, 2, 4 ... 64 sek. */
    if (wait > 60000) wait = 60000;
    u64 el = now > last ? (now - last) / 10000 : 0;
    return el >= wait ? 0 : (int)(wait - el);
}

int dpapi_crypt(const BYTE *in, DWORD n, BYTE **out, DWORD *on, int protect)
{
    DATA_BLOB i, o;
    i.cbData = n;
    i.pbData = (BYTE *)in;
    BOOL ok = protect ? CryptProtectData(&i, L"OneSFTP", NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &o)
                      : CryptUnprotectData(&i, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &o);
    if (!ok) return -1;
    *out = malloc(o.cbData + 2);
    memcpy(*out, o.pbData, o.cbData);
    *on = o.cbData;
    SecureZeroMemory(o.pbData, o.cbData);
    LocalFree(o.pbData);
    return 0;
}

/* Hele filer: master-nøgle (AES-GCM) + DPAPI. 'M' = med master, 'D' = kun DPAPI */
int secure_wrap(const BYTE *in, DWORD n, char **b64)
{
    BYTE *v = NULL, *d = NULL;
    DWORD vn = 0, dn = 0;
    char mark = 'D';
    const BYTE *src = in;
    DWORD sn = n;
    if (g_haveKey) {
        if (vault_encrypt(in, n, &v, &vn)) return -1;
        src = v;
        sn = vn;
        mark = 'M';
        if (portable_active()) {               /* bærbar: kun master-nøglen, så filen kan læses på alle pc'er */
            *b64 = malloc(vn * 2 + 8);
            (*b64)[0] = 'P';
            b64enc(v, (int)vn, *b64 + 1, 0);
            SecureZeroMemory(v, vn);
            free(v);
            return 0;
        }
    }
    int r = dpapi_crypt(src, sn, &d, &dn, 1);
    if (v) { SecureZeroMemory(v, vn); free(v); }
    if (r) return -1;
    *b64 = malloc(dn * 2 + 8);
    (*b64)[0] = mark;
    b64enc(d, (int)dn, *b64 + 1, 0);
    free(d);
    return 0;
}

int secure_unwrap(const char *b64, BYTE **out, DWORD *on)
{
    char mark = b64[0];
    size_t l = strlen(b64);
    BYTE *raw = malloc(l + 4);
    int rl = b64dec(b64 + 1, raw, (int)l);
    if (mark == 'P') {                         /* kun master-nøglen (bærbar tilstand) */
        int r = rl > 0 ? vault_decrypt(raw, (DWORD)rl, out, on) : -1;
        free(raw);
        return r;
    }
    BYTE *d = NULL;
    DWORD dn = 0;
    int r = dpapi_crypt(raw, (DWORD)rl, &d, &dn, 0);
    free(raw);
    if (r) return -1;
    if (mark == 'M') {
        r = vault_decrypt(d, dn, out, on);
        SecureZeroMemory(d, dn);
        free(d);
        return r;
    }
    *out = d;
    *on = dn;
    return 0;
}

/* ---- øjebliksbillede af al beskyttet data, så nøgle/niveau kan skiftes sikkert ---- */
typedef struct Snap {
    Ini *sites;
    wchar_t **pw;
    int npw;
    char *kh;
    size_t khn;
    char *log[2];
    size_t logn[2];
    int ok;
} Snap;

static void fpath(const wchar_t *name, wchar_t *out)
{
    wchar_t d[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(out, MAX_PATH, L"%s\\%s", d, name);
}

static char *log_read_plain(const wchar_t *path, size_t *n)
{
    size_t len;
    char *raw = sfile_read(path, &len, NULL);
    *n = 0;
    if (!raw) return NULL;
    size_t cap = len + 64, o = 0;
    char *out = malloc(cap);
    for (char *tk_line1 = NULL, *line = strtok_r(raw, "\n", &tk_line1); line; line = strtok_r(NULL, "\n", &tk_line1)) {
        size_t ll = strlen(line);
        if (ll && line[ll - 1] == '\r') line[--ll] = 0;
        if (!strncmp(line, "\xEF\xBB\xBF", 3)) { line += 3; ll -= 3; }
        char *plain = NULL;
        if (line[0] == '#') {
            BYTE *b = malloc(ll + 4), *p = NULL;
            int bl = b64dec(line + 1, b, (int)ll);
            DWORD pn = 0;
            if (!vault_decrypt(b, (DWORD)bl, &p, &pn)) plain = (char *)p;
            free(b);
            if (!plain) plain = xstrdup("[krypteret linje – kan ikke læses]");
        } else plain = xstrdup(line);
        size_t pl = strlen(plain);
        if (o + pl + 3 > cap) { cap = (o + pl) * 2 + 64; out = realloc(out, cap); }
        memcpy(out + o, plain, pl);
        o += pl;
        out[o++] = '\r';
        out[o++] = '\n';
        free(plain);
    }
    out[o] = 0;
    free(raw);
    *n = o;
    return out;
}

char *xlog_read_all(void)
{
    wchar_t p[MAX_PATH];
    xlog_path(p, MAX_PATH);
    size_t n;
    char *r = log_read_plain(p, &n);
    return r ? r : xstrdup("");
}

static int log_write(const wchar_t *path, const char *text)
{
    if (!text) return 0;
    int full = vault_full();
    size_t cap = strlen(text) * 2 + 4096, o = 3;
    char *out = malloc(cap);
    memcpy(out, "\xEF\xBB\xBF", 3);
    char *copy = xstrdup(text);
    for (char *tk_line2 = NULL, *line = strtok_r(copy, "\r\n", &tk_line2); line; line = strtok_r(NULL, "\r\n", &tk_line2)) {
        char *w = line;
        char *enc = NULL;
        if (full) {
            BYTE *v;
            DWORD vn;
            if (vault_encrypt((BYTE *)line, (DWORD)strlen(line) + 1, &v, &vn)) continue;
            enc = malloc(vn * 2 + 8);
            enc[0] = '#';
            b64enc(v, (int)vn, enc + 1, 0);
            free(v);
            w = enc;
        }
        size_t wl = strlen(w);
        if (o + wl + 3 > cap) { cap = (o + wl) * 2; out = realloc(out, cap); }
        memcpy(out + o, w, wl);
        o += wl;
        out[o++] = '\r';
        out[o++] = '\n';
        free(enc);
    }
    free(copy);
    int r = sfile_write(path, out, o, 0);
    free(out);
    return r;
}

static Snap snap_take(void)
{
    Snap s;
    memset(&s, 0, sizeof s);
    int st;
    s.sites = sites_ini_load(&st);
    if (st < 0) return s;                      /* kan ikke læses – rør intet */
    s.pw = sites_take_passwords(s.sites, &s.npw);
    wchar_t p[MAX_PATH];
    fpath(L"known_hosts.txt", p);
    s.kh = sfile_read(p, &s.khn, NULL);
    if (!s.kh && GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) return s;
    xlog_path(p, MAX_PATH);
    s.log[0] = log_read_plain(p, &s.logn[0]);
    wcscat(p, L".1");
    s.log[1] = log_read_plain(p, &s.logn[1]);
    s.ok = 1;
    return s;
}

static int snap_put(Snap *s)
{
    int r = 0;
    if (s->ok) {
        sites_put_passwords(s->sites, s->pw, s->npw);
        r |= sites_ini_save(s->sites);
        wchar_t p[MAX_PATH];
        fpath(L"known_hosts.txt", p);
        if (s->kh) r |= sfile_write(p, s->kh, s->khn, vault_full());
        xlog_path(p, MAX_PATH);
        if (s->log[0]) r |= log_write(p, s->log[0]);
        wcscat(p, L".1");
        if (s->log[1]) r |= log_write(p, s->log[1]);
    } else r = -1;
    if (s->pw) { for (int i = 0; i < s->npw; i++) { if (s->pw[i]) { SecureZeroMemory(s->pw[i], 256 * sizeof(wchar_t)); free(s->pw[i]); } } free(s->pw); }
    ini_free(s->sites);
    if (s->kh) { SecureZeroMemory(s->kh, s->khn); free(s->kh); }
    for (int i = 0; i < 2; i++) if (s->log[i]) { SecureZeroMemory(s->log[i], s->logn[i]); free(s->log[i]); }
    return r;
}

static void snap_drop(Snap *s)
{
    s->ok = 0;
    snap_put(s);
}

/* ny nøgle (nyt salt, Argon2id) og alt krypteres om med den */
static int vault_rekey(const wchar_t *newpw, int announce, const Kdf *want)
{
    if (vault_enabled() && !g_haveKey) return -1;
    Snap sn = snap_take();                                  /* læs med nuværende nøgle */
    if (!sn.ok) { snap_drop(&sn); return -1; }
    BYTE salt[16], key[32], h[32];
    Kdf kd;
    if (want) kd = *want;
    else kdf_default(&kd);
    BCryptGenRandom(NULL, salt, 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (kdf_derive(newpw, salt, 16, &kd, key) || hmac(key, "OneSFTP-vault-check", h)) { snap_drop(&sn); return -1; }
    wchar_t ini[MAX_PATH];
    vini(ini);
    int first = !vault_enabled();
    wr(L"Salt", salt, 16);
    vault_kdf_write(&kd);
    wr(L"Check", h, 32);
    if (first) WritePrivateProfileStringW(L"Vault", L"Level", L"1", ini);
    key_store(key);
    SecureZeroMemory(key, 32);
    int r = snap_put(&sn);                                  /* skriv med ny nøgle */
    if (announce) {
        char d[80];
        kdf_desc(&kd, d, sizeof d);
        applog("Master-adgangskode sat (%s)", d);
    }
    return r;
}

int vault_set(const wchar_t *newpw)
{
    return vault_rekey(newpw, 1, NULL);
}

/* kun til selvtesten: lav en boks som i OneSFTP 1.6 (PBKDF2), så opgraderingen kan afprøves */
int vault_set_legacy_for_test(const wchar_t *newpw)
{
    Kdf k = {0, VAULT_ITER, 0, 0};
    return vault_rekey(newpw, 0, &k);
}

int vault_set_level(int level)
{
    if (level == VL_OFF) return vault_remove();
    if (!vault_enabled() || !g_haveKey) return -1;
    Snap sn = snap_take();
    if (!sn.ok) { snap_drop(&sn); return -1; }
    wchar_t ini[MAX_PATH];
    vini(ini);
    WritePrivateProfileStringW(L"Vault", L"Level", level == VL_FULL ? L"2" : L"1", ini);
    applog("Beskyttelsesniveau: %s", level == VL_FULL ? "hele programmet" : "kun gemte koder");
    return snap_put(&sn);
}

int vault_remove(void)
{
    if (!vault_enabled()) return 0;
    if (!g_haveKey) return -1;
    Snap sn = snap_take();
    if (!sn.ok) { snap_drop(&sn); return -1; }
    wr(L"Salt", NULL, 0);
    wr(L"Check", NULL, 0);
    wchar_t ini[MAX_PATH];
    vini(ini);
    WritePrivateProfileStringW(L"Vault", L"Iter", NULL, ini);
    WritePrivateProfileStringW(L"Vault", L"KDF", NULL, ini);
    WritePrivateProfileStringW(L"Vault", L"Mem", NULL, ini);
    WritePrivateProfileStringW(L"Vault", L"Time", NULL, ini);
    WritePrivateProfileStringW(L"Vault", L"Lanes", NULL, ini);
    WritePrivateProfileStringW(L"Vault", L"Level", NULL, ini);
    vault_lock();
    int r = snap_put(&sn);                                  /* nu kun DPAPI og ukrypterede filer */
    applog("Master-adgangskode fjernet");
    return r;
}

/* overskriv en fil med nuller og slet den */
static void wipe_file(const wchar_t *p)
{
    SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL);
    HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER sz;
        if (GetFileSizeEx(h, &sz) && sz.QuadPart < 64 * 1024 * 1024) {
            BYTE z[4096] = {0};
            DWORD w;
            for (LONGLONG k = 0; k < sz.QuadPart; k += sizeof z) WriteFile(h, z, sizeof z, &w, NULL);
            FlushFileBuffers(h);
        }
        CloseHandle(h);
    }
    DeleteFileW(p);
}

/* Glemt kode: slet ALT, så programmet starter som nyinstalleret */
void vault_reset_all(void)
{
    vault_lock();
    const wchar_t *files[] = {L"sites.ini", L"known_hosts.txt", L"settings.ini", L"overførsler.log", L"overførsler.log.1"};
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        wchar_t p[MAX_PATH];
        fpath(files[i], p);
        wipe_file(p);                                   /* overskriv før sletning */
    }
    backup_clear();                                     /* også backupperne */
}

/* ---------------- bærbar tilstand: flyt alle data ---------------- */
/* alle filer (ikke undermapper) i en mappe: kopiér til en anden mappe, eller overskriv og slet */
static int dir_files(const wchar_t *dir, const wchar_t *copyTo)
{
    wchar_t pat[MAX_PATH];
    _snwprintf(pat, MAX_PATH, L"%s\\*", dir);
    pat[MAX_PATH - 1] = 0;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW(pat, &fd);
    if (f == INVALID_HANDLE_VALUE) return 0;
    int err = 0;
    do {
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        wchar_t s[MAX_PATH], d[MAX_PATH];
        _snwprintf(s, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
        s[MAX_PATH - 1] = 0;
        if (copyTo) {
            _snwprintf(d, MAX_PATH, L"%s\\%s", copyTo, fd.cFileName);
            d[MAX_PATH - 1] = 0;
            if (!CopyFileW(s, d, FALSE)) err = 1;
            else SetFileAttributesW(d, FILE_ATTRIBUTE_NORMAL);
        } else wipe_file(s);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    return err ? -1 : 0;
}

int portable_target_has_data(int on)
{
    wchar_t d[MAX_PATH], p[MAX_PATH];
    if (on) portable_dir(d, MAX_PATH);
    else appdata_dir(d, MAX_PATH);
    _snwprintf(p, MAX_PATH, L"%s\\sites.ini", d);
    if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) return 1;
    _snwprintf(p, MAX_PATH, L"%s\\settings.ini", d);
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

/* on=1: flyt fra %APPDATA%\OneSFTP til OneSFTP-data ved siden af programmet. on=0: tilbage igen.
   Alle beskyttede data læses med den nuværende nøgle og skrives igen med den nye mådes beskyttelse
   (bærbar + master-adgangskode: kun AES-256-GCM, så de kan bruges på andre pc'er).
   wipeOld=1: de gamle filer overskrives og slettes bagefter. Fra bærbar tilbage slettes OneSFTP-data
   altid – ellers ville programmet stadig starte bærbart. */
static int data_move_ex(int mode, const wchar_t *dir, int wipe, char *err, int errn);
int portable_switch(int on, int wipeOld, char *err, int errn)
{
    if (!!on == !!portable_active()) { err[0] = 0; return 0; }
    return data_move_ex(on ? 1 : 0, NULL, on ? wipeOld : 1, err, errn);
}

int data_move(int mode, const wchar_t *dir, char *err, int errn) { return data_move_ex(mode, dir, 1, err, errn); }

/* flyt alle data: 0 = AppData, 1 = bærbar (ved siden af programmet), 2 = en mappe brugeren vælger.
   Data læses med den nuværende beskyttelse og skrives med den nye (bærbar bruger kun master-nøglen).
   De gamle filer overskrives og slettes bagefter, så der ikke ligger kopier af koder tilbage. */
static int data_move_ex(int mode, const wchar_t *dir, int wipe, char *err, int errn)
{
    err[0] = 0;
    if (policy_locked(L"DataDir")) { scpy(err, "Datamappen er fastsat af din organisation.", (size_t)errn); return -1; }
    if (vault_enabled() && !g_haveKey) {
        scpy(err, "Lås master-adgangskoden op først – ellers kan dine gemte koder ikke flyttes.", (size_t)errn);
        return -1;
    }
    wchar_t from[MAX_PATH], to[MAX_PATH];
    app_dir(from, MAX_PATH);
    if (mode == 1) portable_dir(to, MAX_PATH);
    else if (mode == 2) {
        if (!dir || wcslen(dir) < 3 || wcslen(dir) > MAX_PATH - 40) { scpy(err, "Vælg en mappe.", (size_t)errn); return -1; }
        wchar_t full[MAX_PATH];
        if (!GetFullPathNameW(dir, MAX_PATH, full, NULL)) { scpy(err, "Mappen er ugyldig.", (size_t)errn); return -1; }
        size_t l = wcslen(full);
        while (l > 3 && full[l - 1] == L'\\') full[--l] = 0;
        wcpy(to, full, MAX_PATH);
        wchar_t pd[MAX_PATH];
        portable_dir(pd, MAX_PATH);
        if (!_wcsicmp(to, pd)) mode = 1;                    /* den bærbare mappe: brug bærbar tilstand */
    } else appdata_dir(to, MAX_PATH);
    if (!to[0] || !_wcsicmp(from, to)) { scpy(err, mode == 2 ? "Dine data ligger allerede i den mappe." : "Mappen kunne ikke findes.", (size_t)errn); return -1; }
    {                                                      /* ikke inde i den nuværende datamappe (fx backup) */
        size_t fl = wcslen(from);
        if (!_wcsnicmp(to, from, fl) && to[fl] == L'\\') { scpy(err, "Vælg en mappe uden for den nuværende datamappe.", (size_t)errn); return -1; }
    }
    if (mode == 2) {
        WIN32_FIND_DATAW fd;
        wchar_t pat[MAX_PATH];
        _snwprintf(pat, MAX_PATH, L"%s\\settings.ini", to);
        HANDLE f = FindFirstFileW(pat, &fd);
        if (f != INVALID_HANDLE_VALUE) {
            FindClose(f);
            scpy(err, "Der ligger allerede OneSFTP-data i mappen. Vælg en tom mappe (eller slet de gamle filer først).", (size_t)errn);
            return -1;
        }
        SHCreateDirectoryExW(NULL, to, NULL);
    }
    int created = CreateDirectoryW(to, NULL);
    if (!created && GetLastError() != ERROR_ALREADY_EXISTS) {
        snprintf(err, (size_t)errn, "Mappen kan ikke oprettes: %ls. Har du lov til at skrive dér (fx ikke under Programmer)?", to);
        return -1;
    }
    {
        DWORD a = GetFileAttributesW(to);
        if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_REPARSE_POINT)) {
            scpy(err, "Mappen må ikke være en genvej (junction/symbolsk link).", (size_t)errn);
            return -1;
        }
    }
    wchar_t t[MAX_PATH];
    _snwprintf(t, MAX_PATH, L"%s\\skrivetest.tmp", to);
    HANDLE h = CreateFileW(t, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        snprintf(err, (size_t)errn, "Der kan ikke skrives i mappen: %ls (skrivebeskyttet drev?).", to);
        if (created) RemoveDirectoryW(to);
        return -1;
    }
    CloseHandle(h);
    Snap s = snap_take();                                  /* læs alt med den nuværende beskyttelse */
    if (!s.ok) {
        snap_drop(&s);
        scpy(err, "Dine data kunne ikke læses, så intet er flyttet.", (size_t)errn);
        if (created) RemoveDirectoryW(to);
        return -1;
    }
    if (dir_files(from, to)) {
        snap_drop(&s);
        dir_files(to, NULL);
        if (created) RemoveDirectoryW(to);
        scpy(err, "Filerne kunne ikke kopieres (er drevet fuldt?). Intet er ændret.", (size_t)errn);
        return -1;
    }
    app_dir_override(to);
    int r = snap_put(&s);                                  /* skriv med den nye beskyttelse i den nye mappe */
    int st = -1;
    Ini *chk = r ? NULL : sites_ini_load(&st);
    ini_free(chk);
    if (r || st < 0) {
        dir_files(to, NULL);
        if (created) RemoveDirectoryW(to);
        app_dir_override(NULL);
        scpy(err, "Dine data kunne ikke skrives i den nye mappe. Intet er ændret.", (size_t)errn);
        return -1;
    }
    if (custom_dir_set(mode == 2 ? to : NULL)) {           /* pegepinden til den nye mappe */
        dir_files(to, NULL);
        if (created) RemoveDirectoryW(to);
        app_dir_override(NULL);
        scpy(err, "Den nye placering kunne ikke gemmes. Intet er ændret.", (size_t)errn);
        return -1;
    }
    log_reopen();                                          /* programmets log fortsætter i den nye mappe */
    {                                                      /* backupper flytter med */
        wchar_t ob[MAX_PATH], nb[MAX_PATH];
        _snwprintf(ob, MAX_PATH, L"%s\\backup", from);
        _snwprintf(nb, MAX_PATH, L"%s\\backup", to);
        if (GetFileAttributesW(ob) != INVALID_FILE_ATTRIBUTES && !MoveFileExW(ob, nb, MOVEFILE_COPY_ALLOWED)) {
            wchar_t pat[MAX_PATH];                         /* kan de ikke flyttes, slettes de (de indeholder koder) */
            _snwprintf(pat, MAX_PATH, L"%s\\*", ob);
            WIN32_FIND_DATAW fd;
            HANDLE f = FindFirstFileW(pat, &fd);
            if (f != INVALID_HANDLE_VALUE) {
                do {
                    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
                    wchar_t sub[MAX_PATH];
                    _snwprintf(sub, MAX_PATH, L"%s\\%s", ob, fd.cFileName);
                    dir_files(sub, NULL);
                    RemoveDirectoryW(sub);
                } while (FindNextFileW(f, &fd));
                FindClose(f);
            }
            RemoveDirectoryW(ob);
        }
    }
    int warn = 0;
    if (wipe) dir_files(from, NULL);
    if (wipe && !RemoveDirectoryW(from) && mode != 1) {            /* fx andre filer i mappen: omdøb, så den ikke bruges */
        wchar_t pd[MAX_PATH];
        portable_dir(pd, MAX_PATH);
        if (!_wcsicmp(from, pd)) {
            wchar_t ren[MAX_PATH];
            _snwprintf(ren, MAX_PATH, L"%s (ikke i brug)", from);
            if (!MoveFileW(from, ren)) warn = 1;
        }
    }
    if (warn) {
        app_dir_override(to);                              /* resten af denne kørsel bruger den nye mappe */
        snprintf(err, (size_t)errn, "Data er flyttet, men mappen %ls kunne ikke fjernes. Slet eller omdøb den selv – "
                 "ellers starter OneSFTP bærbart næste gang.", from);
    } else app_dir_override(NULL);
    static const char *const MN[] = {"AppData", "bærbar (ved siden af programmet)", "egen mappe"};
    applog("Datamappe skiftet til %s: data flyttet fra %ls til %ls%s", MN[mode], from, to, wipe ? " (de gamle filer er overskrevet og slettet)" : "");
    return warn ? 1 : 0;
}

/* ================= Låsekode til skærmlåsen =================
   Bruges kun, hvis Windows Hello og master-adgangskoden ikke er valgt eller ikke findes.
   Gemmes som Argon2id (256 MiB) med tilfældigt salt i settings.ini – selve koden gemmes aldrig. */
int lockcode_present(void)
{
    BYTE b[64];
    return rd(L"LockHash", b, sizeof b) == 32 && rd(L"LockSalt", b, sizeof b) == 16;
}

static void lockcode_kdf(Kdf *k)
{
    wchar_t ini[MAX_PATH], a[64];
    vini(ini);
    GetPrivateProfileStringW(L"Vault", L"LockKdf", L"", a, 64, ini);
    unsigned m = 0, t = 0, l = 0;
    kdf_default(k);
    if (swscanf(a, L"argon2id:%u:%u:%u", &m, &t, &l) == 3) {
        k->memKiB = m;
        k->iter = t;
        k->lanes = l;
    }
}

int lockcode_set(const wchar_t *code)
{
    if (!code || wcslen(code) < 6) return -1;
    BYTE salt[16], h[32];
    Kdf k;
    kdf_default(&k);
    BCryptGenRandom(NULL, salt, 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (kdf_derive(code, salt, 16, &k, h)) return -1;
    wchar_t ini[MAX_PATH], a[64];
    vini(ini);
    _snwprintf(a, 64, L"argon2id:%u:%u:%u", k.memKiB, k.iter, k.lanes);
    WritePrivateProfileStringW(L"Vault", L"LockKdf", a, ini);
    wr(L"LockSalt", salt, 16);
    wr(L"LockHash", h, 32);
    SecureZeroMemory(h, 32);
    applogx(LC_SECURITY, LOG_INFO, "Skærmlås: låsekoden er ændret");
    return 0;
}

/* 0 = rigtig kode */
int lockcode_check(const wchar_t *code)
{
    BYTE salt[32], want[64], h[32];
    if (rd(L"LockSalt", salt, sizeof salt) != 16 || rd(L"LockHash", want, sizeof want) != 32) return -1;
    Kdf k;
    lockcode_kdf(&k);
    if (!kdf_valid(&k) || kdf_derive(code, salt, 16, &k, h)) return -1;
    int diff = 0;
    for (int i = 0; i < 32; i++) diff |= h[i] ^ want[i];
    SecureZeroMemory(h, 32);
    return diff ? -1 : 0;
}

void lockcode_clear(void)
{
    wr(L"LockSalt", NULL, 0);
    wr(L"LockHash", NULL, 0);
    wr(L"LockKdf", NULL, 0);
}
