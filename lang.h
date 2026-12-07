/*
 * OneSFTP - lang.h : sprog (dansk, tysk, engelsk)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Kildeteksterne i programmet er danske. Oversættelserne ligger i sprog\de.txt og sprog\en.txt
 * (bygget ind i exe-filen) med den danske tekst som nøgle. Teksten oversættes, når den vises:
 * Windows-funktionerne nedenfor (SetWindowTextW, menuer, beskedbokse ...) peger på udgaver, der
 * oversætter først. Loggen skrives derfor altid på dansk.
 */
#ifndef ONESFTP_LANG_H
#define ONESFTP_LANG_H

enum { LG_DA = 0, LG_DE = 1, LG_EN = 2, LG_N = 3 };   /* = menuens rækkefølge: dansk, så alfabetisk */

void lang_init(void);                         /* efter settings_load: gemt valg, ellers Windows' sprog */
int  lang_cur(void);
void lang_set(int l);                         /* skift og gem valget */
void lang_set_auto(void);                     /* følg Windows' sprog igen */
int  lang_is_auto(void);                      /* 1 = følger Windows */
int  lang_windows(void);                      /* det sprog, Windows' sprog giver */
const wchar_t *lang_code(int l);              /* "da", "de", "en" */
const wchar_t *lang_name(int l);              /* "Dansk", "Deutsch", "English" */
const wchar_t *TR(const wchar_t *da);         /* fast tekst; uoversat = den danske */
wchar_t *tr_text(const wchar_t *s);           /* vilkårlig (også sammensat) tekst; NULL = uændret, ellers free() */
void tr_into(const wchar_t *s, wchar_t *out, int cap);
void lang_menu(HMENU m);                      /* oversæt en menu (rekursivt) */
void lang_dialog(HWND dlg);                   /* oversæt en dialogs titel og faste tekster */
HBITMAP lang_flag(int l);                     /* lille flag til menuen */
char *lang_resource(int idDa, int idDe, int idEn, size_t *n);  /* hjælp/teknik på det valgte sprog (UTF-8) */
int  lang_entries(int l);                     /* antal oversættelser */
int  lang_rejected(int l);                    /* oversættelser afvist (forkerte %-felter) */
int  lang_missing(int l, wchar_t ***list);    /* faste tekster i menuer og dialoger uden oversættelse */
void lang_set_raw_text(HWND h, const wchar_t *t);   /* uden oversættelse (fx logtekst, serveroutput) */

/* oversættende udgaver af Windows-funktionerne */
BOOL    lw_SetWindowTextW(HWND h, LPCWSTR t);
BOOL    lw_SetDlgItemTextW(HWND h, int id, LPCWSTR t);
LRESULT lw_SendMessageW(HWND h, UINT m, WPARAM w, LPARAM l);
BOOL    lw_AppendMenuW(HMENU m, UINT f, UINT_PTR id, LPCWSTR t);
int     lw_MessageBoxW(HWND h, LPCWSTR t, LPCWSTR c, UINT f);
HRESULT lw_TaskDialogIndirect(const TASKDIALOGCONFIG *c, int *b, int *r, BOOL *v);
BOOL    lw_GetOpenFileNameW(OPENFILENAMEW *o);
BOOL    lw_GetSaveFileNameW(OPENFILENAMEW *o);
HWND    lw_CreateWindowExW(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD st, int x, int y, int w, int h, HWND p, HMENU m,
                           HINSTANCE i, LPVOID lp);

#ifndef LANG_IMPL
#define SetWindowTextW(h, t)                  lw_SetWindowTextW(h, t)
#define SetDlgItemTextW(h, i, t)              lw_SetDlgItemTextW(h, i, t)
#define SendMessageW(h, m, w, l)              lw_SendMessageW(h, m, w, l)
#define AppendMenuW(m, f, i, t)               lw_AppendMenuW(m, f, i, t)
#define MessageBoxW(h, t, c, f)               lw_MessageBoxW(h, t, c, f)
#define TaskDialogIndirect(c, b, r, v)        lw_TaskDialogIndirect(c, b, r, v)
#define GetOpenFileNameW(o)                   lw_GetOpenFileNameW(o)
#define GetSaveFileNameW(o)                   lw_GetSaveFileNameW(o)
#define CreateWindowExW(a, b, c, d, e, f, g, h, i, j, k, l) lw_CreateWindowExW(a, b, c, d, e, f, g, h, i, j, k, l)
#endif

#endif
