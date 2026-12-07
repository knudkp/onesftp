#include "upd.inc"
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    if (n > 8192) return 0;
    char *s = malloc(n + 1); memcpy(s, d, n); s[n] = 0;
    UpdResult r; memset(&r, 0, sizeof r);
    if (upd_parse(s, &r)) { int cur[3] = {1, 2, 2}; upd_newer(r.v, cur); }
    int v[3]; upd_parse_version(s, v);
    free(s);
    return 0;
}
