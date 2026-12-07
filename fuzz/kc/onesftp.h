/* Shim: lader keyconv.c (ordret kopi) køre native under libFuzzer/ASan */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <wchar.h>
typedef void *BCRYPT_ALG_HANDLE, *BCRYPT_KEY_HANDLE, *HANDLE;
typedef unsigned char *PUCHAR;
typedef unsigned long ULONG, DWORD;
typedef long NTSTATUS;
typedef struct { long long QuadPart; } LARGE_INTEGER;
#define BCRYPT_AES_ALGORITHM L"AES"
#define BCRYPT_CHAINING_MODE L"ChainingMode"
#define BCRYPT_CHAIN_MODE_ECB L"ChainingModeECB"
#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 2
#define SecureZeroMemory(p, n) memset((p), 0, (n))
#define _strdup strdup
static NTSTATUS BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE *a, const wchar_t *x, void *y, ULONG f) { *a = (void *)1; return 0; }
static NTSTATUS BCryptSetProperty(void *h, const wchar_t *p, PUCHAR v, ULONG l, ULONG f) { return 0; }
static NTSTATUS BCryptGenerateSymmetricKey(void *a, BCRYPT_KEY_HANDLE *k, void *o, ULONG ol, PUCHAR s, ULONG sl, ULONG f) { *k = (void *)1; return 0; }
/* nøglestrøm = 0: "dekryptering" er identitet, så fuzzeren kan nå den dekrypterede RSA-fortolkning */
static NTSTATUS BCryptEncrypt(void *k, PUCHAR in, ULONG il, void *pad, PUCHAR iv, ULONG ivl, PUCHAR out, ULONG ol, ULONG *got, ULONG f) { memset(out, 0, ol); *got = ol; return 0; }
static NTSTATUS BCryptDestroyKey(void *k) { return 0; }
static NTSTATUS BCryptCloseAlgorithmProvider(void *a, ULONG f) { return 0; }
static NTSTATUS BCryptGenRandom(void *a, PUCHAR b, ULONG l, ULONG f) { memset(b, 0x5A, l); return 0; }
#define INVALID_HANDLE_VALUE ((HANDLE)-1)
#define GENERIC_READ 0
#define FILE_SHARE_READ 0
#define OPEN_EXISTING 0
#define FILE_ATTRIBUTE_NORMAL 0
static HANDLE CreateFileW(const wchar_t *p, ...) { return INVALID_HANDLE_VALUE; }
static int GetFileSizeEx(HANDLE h, LARGE_INTEGER *s) { return 0; }
static int ReadFile(HANDLE h, void *b, DWORD n, DWORD *g, void *o) { return 0; }
static int CloseHandle(HANDLE h) { return 1; }
int ssh2_bcrypt_pbkdf(const char *pass, size_t passlen, const unsigned char *salt, size_t saltlen,
                      unsigned char *key, size_t keylen, unsigned int rounds)
{ if (!passlen || !saltlen || !keylen) return -1; memset(key, 0x11, keylen); return 0; }
#include "../b64.inc"
int key_prepare_mem(const char *txt, size_t n, const char *pass, char **priv, size_t *pl, char **pub, size_t *ul,
                    char *err, int errn);
/* PuTTY-nøgler (ppk.c, linkes med: ../../ppk.c -lcrypto). Argon2 er en hurtig stub her. */
int ppk_to_openssh(const char *txt, const char *pass, char **out, size_t *outlen, char *err, int errn);
int ppk_argon2(int variant, const unsigned char *pw, size_t pl, const unsigned char *salt, size_t sl,
               unsigned t, unsigned m, unsigned p, unsigned char *out, size_t outl)
{ (void)variant; (void)t; (void)m; (void)p; for (size_t i = 0; i < outl; i++) out[i] = (unsigned char)(i * 31 + (pl ? pw[i % pl] : 0) + (sl ? salt[i % sl] : 0)); return 0; }
