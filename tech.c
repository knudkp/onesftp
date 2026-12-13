/*
 * OneSFTP - tech.c : "Teknik og sikkerhed" – det tekniske overblik
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Teksten er den samme fil, som ligger i zip-pakken ("TEKNIK OG SIKKERHED.txt" og den tyske og
 * engelske udgave); den bygges ind i exe-filen som ressource, så der kun er ét sted at rette den.
 */
#include "ui.h"

void tech_show(HWND owner)
{
    char *t = lang_resource(IDR_TECH, IDR_TECH_DE, IDR_TECH_EN, NULL);
    if (!t) { msg_info(owner, L"Teknik og sikkerhed", L"Teksten mangler i programfilen."); return; }
    const char *s = t;
    wchar_t *w = u2w(s);
    dlg_text(owner, L"OneSFTP – teknik og sikkerhed", w, 0);
    free(w);
    free(t);
}

/* licenserne for de indbyggede biblioteker (libssh2, OpenSSL, libarchive, zlib, bzip2, xz, zstd) */
void licenses_show(HWND owner)
{
    char *t = lang_resource(IDR_LICENSES, IDR_LICENSES, IDR_LICENSES, NULL);
    if (!t) { msg_info(owner, L"Licenser", L"Teksten mangler i programfilen."); return; }
    wchar_t *w = u2w(t);
    dlg_text(owner, L"OneSFTP – licenser for indbyggede biblioteker", w, 0);
    free(w);
    free(t);
}
