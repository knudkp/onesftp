/* OneSFTP fuzz 16: PuTTY-nøglefiler (ppk.c). Argon2 erstattes af en hurtig stub. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
int ppk_to_openssh(const char *txt, const char *pass, char **out, size_t *outlen, char *err, int errn);
int ppk_argon2(int variant, const unsigned char *pw, size_t pl, const unsigned char *salt, size_t sl,
               unsigned t, unsigned m, unsigned p, unsigned char *out, size_t outl)
{
    (void)variant; (void)t; (void)m; (void)p;
    for (size_t i = 0; i < outl; i++) out[i] = (unsigned char)(i * 31 + (pl ? pw[i % pl] : 0) + (sl ? salt[i % sl] : 0));
    return 0;
}
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    if (n > 70000) return 0;
    char *s = malloc(n + 1);
    memcpy(s, d, n);
    s[n] = 0;
    for (int k = 0; k < 2; k++) {
        char *o = NULL, e[300];
        size_t ol = 0;
        if (!ppk_to_openssh(s, k ? "Kode-1234" : "", &o, &ol, e, sizeof e)) free(o);
    }
    free(s);
    return 0;
}
