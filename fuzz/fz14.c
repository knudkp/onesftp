/* fz14: importfiler fra andre programmer */
#include "imp14.inc"
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    if (n < 1 || n > 200000) return 0;
    int mode = d[0] % 8;
    char *t = malloc(n + 4);
    memcpy(t, d + 1, n - 1);
    memset(t + n - 1, 0, 5);
    ImpSet set;
    memset(&set, 0, sizeof set);
    switch (mode) {
    case 0: { char out[256]; tc_decrypt(t, out, sizeof out); break; }
    case 1: { int c = 0; fz_parse(t, &set, &c); break; }
    case 2: duck_parse(t, &set); break;
    case 3: ssh_config_parse(t, &set, L"C:\\Users\\knud"); break;
    case 4: { Ini *ini = ini_parse(t, n - 1, 5000, 400); moba_ini(ini, &set); ini_free(ini); break; }
    case 5: { int m = 0; Ini *ini = ini_parse(t, n - 1, 5000, 400); tc_ftp(ini, &set, &m); tc_sftpplug(ini, &set); ini_free(ini); break; }
    case 6: { char out[256]; char *u = t, *h = t + strlen(t) / 2; winscp_decrypt(t, u, h, out, sizeof out); break; }
    case 7: { wchar_t *w = u2w(t), host[256]; int port = 0; split_hostport(w, host, 256, &port); free(w); break; }
    }
    for (int i = 0; i < set.n; i++) {               /* invariants: gyldige værdier i alt, der ville blive gemt */
        Site *s = &set.v[i].s;
        if (!s->host[0] || !s->name[0] || s->port < 1 || s->port > 65535 || s->proto < 0 || s->proto >= P_COUNT) abort();
        for (wchar_t *p = s->name; *p; p++) if (*p < 0x20 || *p == L'[' || *p == L']') abort();
        if (wcslen(s->name) >= 128 || wcslen(s->host) >= 256 || wcslen(s->pass) >= 256) abort();
    }
    set_free(&set);
    free(t);
    return 0;
}
