#include "keyconv.c"
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    if (n > 70000) return 0;
    char *s = malloc(n + 1); memcpy(s, d, n); s[n] = 0;
    char *pv, *pb, e[600]; size_t pl, ul;
    for (int k = 0; k < 2; k++)
        if (!key_prepare_mem(s, n, k ? "Kode-1234" : "", &pv, &pl, &pb, &ul, e, sizeof e)) { free(pv); free(pb); }
    free(s);
    return 0;
}
