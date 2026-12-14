/*
 * OneSFTP - ui.h : fælles for GUI-filerne
 * (c) 2026 Knud Kjølhede Petersen
 */
#ifndef ONESFTP_UI_H
#define ONESFTP_UI_H
#include "onesftp.h"
#include <wctype.h>

int  dlg_sites(HWND owner, Site *out);
int  dlg_input(HWND owner, const wchar_t *title, const wchar_t *prompt, wchar_t *buf, int cap, int flags);
#define IN_PASSWORD 1
#define IN_SELNAME  2
int  dlg_props(HWND owner, const wchar_t *name, const wchar_t *info, unsigned *mode, int *recursive, int canrec);
int  dlg_settings(HWND owner);
void dlg_text(HWND owner, const wchar_t *title, const wchar_t *text, int islog);
int  dlg_sync(HWND owner, const wchar_t *text, int *del, int *sizeonly);
int  ask_dialog(HWND owner, int kind, const wchar_t *text);
int  confirm(HWND owner, const wchar_t *title, const wchar_t *text);
int  confirm_no(HWND owner, const wchar_t *title, const wchar_t *text);
void msg_error(HWND owner, const wchar_t *title, const char *utf8);
void msg_info(HWND owner, const wchar_t *title, const wchar_t *text);
int  vault_ask_unlock(HWND owner);
int  lock_screen(HWND owner);
/* export.c: eksport/import af indstillinger (settings.ini) */
int  cfg_export(HWND owner);               /* 1 = eksporteret */
int  cfg_import(HWND owner);               /* 1 = noget er importeret og gemt */
int  site_export(HWND owner, const wchar_t *name);
void protect_window(HWND h);
/* importapp.c */
int  dlg_import_apps(HWND owner);
/* about.c / tech.c */
void dlg_about(HWND owner);
HWND about_hwnd(void);
void about_update_text(const wchar_t *t);
void tech_show(HWND owner);
void licenses_show(HWND owner);
/* logwin.c: logvinduet */
void log_window(HWND owner);
HWND log_window_hwnd(void);
int  log_export_file(const wchar_t *path, int csv, int onlyShown);
/* dnd.c: træk og slip */
#define WM_APP_DND       (WM_APP + 42)   /* wParam = kildepanel, lParam = 1: flyt */
#define WM_APP_DNDFILES  (WM_APP + 43)   /* lParam = DndFiles* (frigives af modtageren) */
typedef struct DndCallbacks { HWND hwnd; int (*hit)(POINT screen); } DndCallbacks;
typedef struct DndFiles { int side, n; wchar_t **v; } DndFiles;
int   dnd_init(const DndCallbacks *cb);
void  dnd_done(void);
DWORD dnd_drag(int side, const wchar_t *const *files, int n);
void  dnd_files_free(DndFiles *df);
void center_on(HWND dlg, HWND owner);
void set_icon(HWND dlg);
INT_PTR dlgbox(int id, HWND owner, DLGPROC proc, LPARAM lp);
HWND dlgcreate(int id, HWND owner, DLGPROC proc, LPARAM lp);

/* theme.c */
enum { TH_LIGHT = 0, TH_DARK = 1, TH_HC = 2, TH_USER = 3 };
typedef struct Theme {
    int dark, hc, user;
    int accent;                                  /* accentfarve lagt oven på temaet */
    COLORREF bg, fg, panelBg, panelFg, hidden, mark, pathActBg, pathBg, pathFg, selBg, selFg, selInBg, statusBg, statusFg, line;
} Theme;
extern Theme g_th;
/* egne farver: de 15 farver, brugeren kan ændre (rækkefølgen er den, de gemmes i) */
#define TH_NCOL 15
#define TH_UNSET 0xFF000000u                     /* farven er ikke ændret: brug grundtemaets */
COLORREF *theme_slot(Theme *t, int i);
void theme_base(int which, Theme *out);          /* grundtemaets farver uden at ændre noget */
#define TH_OWN() (g_th.dark || g_th.hc || g_th.user)   /* tegner vi selv farverne? */
int  dlg_colors(HWND owner, void (*apply)(void));
void theme_init(int which);
void theme_window(HWND h);
void theme_dialog(HWND h);
int  theme_dlgmsg(HWND h, UINT m, WPARAM w, LPARAM l, INT_PTR *res);
HBRUSH theme_brush(COLORREF c);
int  theme_menubar(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT *res);
void theme_control(HWND c, int kind);
#define TC_LIST   1
#define TC_EDIT   2
#define TC_BUTTON 3
#define TC_STATUS 4

/* grøn Forbind (theme.c) */
void green_button(HWND b);
void color_button(HWND b, int red);
/* ekstra.c */
void sound_register(void);
void sound_play(int ev, int force);              /* 0 færdig, 1 fejl, 2 forbundet, 3 afbrudt, 4 menuklik */
void notify_show(HWND owner, const wchar_t *title, const wchar_t *text);
void notify_clear(void);
const wchar_t *typecol_name(int g);
const wchar_t *typecol_default_ext(int g);
COLORREF typecol_default(int g);
COLORREF typecol_get(int g);
int  typecol_for(const char *name, COLORREF *out);
int  accent_get(COLORREF *c);
COLORREF accent_windows(void);
void ui_apply_theme(void);
HBITMAP swatch_bitmap(COLORREF c, int w, int h);
int  dlg_settings_at(HWND owner, int page);      /* åbn Indstillinger på en bestemt side (fx Udseende) */
void color_menu(HMENU m, UINT id, int on, int red);
int  ui_remote_count(void);
void ui_disconnect_all(void);
void green_menu(HMENU m, UINT id, int on);
int  green_menu_measure(MEASUREITEMSTRUCT *mi);
int  green_menu_draw(DRAWITEMSTRUCT *di);
int  green_menu_char(HMENU popup, wchar_t ch, LRESULT *res);

/* skærmlås (lockscr.c) */
typedef struct ScrLockHooks {
    void (*after_unlock)(int mainWasEnabled);              /* ui.c ordner fremskridtsvindue, titel og fokus */
    void (*progress)(int *pct, wchar_t *txt, int cap);     /* fremskridt uden filnavne (-1 = intet i gang) */
} ScrLockHooks;
void scrlock_init(const ScrLockHooks *h);
int  scrlock_engage(const wchar_t *why, int interactive);  /* 0 = låst, -1 = ingen måde at låse op på */
int  scrlock_active(void);
int  scrlock_msg(MSG *m);
void scrlock_resize(void);
int  scrlock_choose_code(HWND owner);

#include "lang.h"


/* billeder i hurtigvisning (ekstra.c) */
int img_kind(const unsigned char *b, size_t n);
HBITMAP img_decode(const void *buf, size_t n, int *w, int *h);
HWND img_window(HWND parent, int id);
void img_set(HWND h, HBITMAP b, COLORREF bg);
void img_setbg(HWND h, COLORREF bg);              /* temaet er skiftet */

#endif
