/*
 * OneSFTP - ekstra.c : lyde, Windows-beskeder, farve efter filtype og accentfarve
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Lyde: små, indbyggede lyde (laves i hukommelsen – ingen filer følger med). De registreres
 * også i Windows' Lyde-panel under "OneSFTP", så man kan vælge andre lyde dér. Er der valgt
 * en lyd i Windows, bruges den; er der valgt "(Ingen)", er der stille. I bærbar tilstand
 * røres Windows' register ikke.
 */
#define LOG_CAT LC_PROGRAM
#include "onesftp.h"
#include "ui.h"
#include <mmsystem.h>
#include <math.h>
#include <shlobj.h>

/* ---------------- lyde ---------------- */
static const wchar_t *const SND_KEY[5] = {L"OneSFTP_Faerdig", L"OneSFTP_Fejl", L"OneSFTP_Forbundet", L"OneSFTP_Afbrudt", L"OneSFTP_Menuklik"};
static const wchar_t *const SND_LABEL[5] = {L"OneSFTP: Overførsel færdig", L"OneSFTP: Fejl", L"OneSFTP: Forbundet",
                                            L"OneSFTP: Forbindelse afbrudt", L"OneSFTP: Menuklik"};
static unsigned char *g_wav[5];
static DWORD g_wavLen[5];

/* toner: (frekvens, ms) – 0 Hz = pause */
typedef struct { int hz, ms; } Tone;
static const Tone T0[] = {{880, 90}, {0, 15}, {1319, 150}, {0, 0}};          /* færdig: stigende */
static const Tone T1[] = {{440, 140}, {0, 20}, {330, 200}, {0, 0}};          /* fejl: faldende, dyb */
static const Tone T2[] = {{1047, 80}, {0, 0}};                                /* forbundet: kort blip */
static const Tone T3[] = {{659, 80}, {0, 10}, {494, 110}, {0, 0}};           /* afbrudt */
static const Tone T4[] = {{1800, 14}, {0, 0}};                                /* menuklik: tik */
static const Tone *const TONES[5] = {T0, T1, T2, T3, T4};
static const double VOL[5] = {0.22, 0.24, 0.18, 0.18, 0.10};

static void make_wav(int ev)
{
    const int rate = 22050;
    int ms = 0;
    for (const Tone *t = TONES[ev]; t->ms; t++) ms += t->ms;
    int n = rate * ms / 1000;
    DWORD dl = (DWORD)n * 2, len = 44 + dl;
    unsigned char *b = calloc(1, len);
    if (!b) return;
    memcpy(b, "RIFF", 4);
    *(DWORD *)(b + 4) = len - 8;
    memcpy(b + 8, "WAVEfmt ", 8);
    *(DWORD *)(b + 16) = 16;
    *(WORD *)(b + 20) = 1;                         /* PCM */
    *(WORD *)(b + 22) = 1;                         /* mono */
    *(DWORD *)(b + 24) = (DWORD)rate;
    *(DWORD *)(b + 28) = (DWORD)rate * 2;
    *(WORD *)(b + 32) = 2;
    *(WORD *)(b + 34) = 16;
    memcpy(b + 36, "data", 4);
    *(DWORD *)(b + 40) = dl;
    short *s = (short *)(b + 44);
    int pos = 0;
    for (const Tone *t = TONES[ev]; t->ms; t++) {
        int tn = rate * t->ms / 1000;
        for (int i = 0; i < tn && pos < n; i++, pos++) {
            if (!t->hz) { s[pos] = 0; continue; }
            double x = (double)i / rate;
            double env = fmin(1.0, i / (rate * 0.004)) * exp(-3.0 * i / (double)tn);   /* blødt anslag, aftagende */
            double v = sin(2 * M_PI * t->hz * x) + 0.25 * sin(4 * M_PI * t->hz * x);
            s[pos] = (short)(32767 * VOL[ev] * (g_set.sndVol / 60.0) * env * v / 1.25);
        }
    }
    g_wav[ev] = b;
    g_wavLen[ev] = len;
}

static void sound_dir(wchar_t *out, int cap)
{
    wchar_t *la = NULL;
    out[0] = 0;
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, NULL, &la)) && la) {
        _snwprintf(out, cap, L"%s\\OneSFTP\\lyde", la);
        out[cap - 1] = 0;
        CoTaskMemFree(la);
    }
}

/* lyden i Windows' Lyde-panel: 1 = fil fundet (path), 0 = "(Ingen)" valgt, -1 = ikke registreret */
static int win_choice(int ev, wchar_t *path, int cap)
{
    wchar_t k[200];
    _snwprintf(k, 200, L"AppEvents\\Schemes\\Apps\\OneSFTP\\%s\\.Current", SND_KEY[ev]);
    DWORD sz = (DWORD)(cap * (int)sizeof(wchar_t)), type = 0;
    LONG r = RegGetValueW(HKEY_CURRENT_USER, k, NULL, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, &type, path, &sz);
    if (r == ERROR_FILE_NOT_FOUND) return -1;
    if (r != ERROR_SUCCESS || !path[0]) return 0;
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES ? 1 : -1;
}

/* registrér lydene i Windows' Lyde-panel (ændrer ikke noget, brugeren selv har valgt) */
void sound_register(void)
{
    if (portable_active()) return;
    wchar_t dir[MAX_PATH];
    sound_dir(dir, MAX_PATH);
    if (!dir[0]) return;
    wchar_t parent[MAX_PATH];
    wcpy(parent, dir, MAX_PATH);
    wchar_t *sl = wcsrchr(parent, L'\\');
    if (sl) { *sl = 0; CreateDirectoryW(parent, NULL); }
    CreateDirectoryW(dir, NULL);
    HKEY h;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"AppEvents\\Schemes\\Apps\\OneSFTP", 0, NULL, 0, KEY_WRITE, NULL, &h, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(h, NULL, 0, REG_SZ, (const BYTE *)L"OneSFTP", 16);
        RegCloseKey(h);
    }
    for (int ev = 0; ev < 5; ev++) {
        if (!g_wav[ev]) make_wav(ev);
        wchar_t f[MAX_PATH], k[220];
        _snwprintf(f, MAX_PATH, L"%s\\%s.wav", dir, SND_KEY[ev]);
        f[MAX_PATH - 1] = 0;
        if (g_wav[ev] && GetFileAttributesW(f) == INVALID_FILE_ATTRIBUTES) {
            HANDLE fh = CreateFileW(f, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
            DWORD w;
            if (fh != INVALID_HANDLE_VALUE) { WriteFile(fh, g_wav[ev], g_wavLen[ev], &w, NULL); CloseHandle(fh); }
        }
        _snwprintf(k, 220, L"AppEvents\\EventLabels\\%s", SND_KEY[ev]);
        if (RegCreateKeyExW(HKEY_CURRENT_USER, k, 0, NULL, 0, KEY_WRITE, NULL, &h, NULL) == ERROR_SUCCESS) {
            const wchar_t *lb = TR(SND_LABEL[ev]);
            RegSetValueExW(h, NULL, 0, REG_SZ, (const BYTE *)lb, (DWORD)((wcslen(lb) + 1) * sizeof(wchar_t)));
            RegCloseKey(h);
        }
        const wchar_t *sub[2] = {L".Default", L".Current"};
        for (int s = 0; s < 2; s++) {
            _snwprintf(k, 220, L"AppEvents\\Schemes\\Apps\\OneSFTP\\%s\\%s", SND_KEY[ev], sub[s]);
            DWORD disp = 0;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, k, 0, NULL, 0, KEY_WRITE | KEY_QUERY_VALUE, NULL, &h, &disp) == ERROR_SUCCESS) {
                if (disp == REG_CREATED_NEW_KEY || s == 0)      /* .Current: kun første gang */
                    RegSetValueExW(h, NULL, 0, REG_SZ, (const BYTE *)f, (DWORD)((wcslen(f) + 1) * sizeof(wchar_t)));
                RegCloseKey(h);
            }
        }
    }
}

static int g_wavVol = -1;
/* lydstyrken er ændret: lav lydene igen */
static void wav_check_volume(void)
{
    if (g_wavVol == g_set.sndVol) return;
    for (int i = 0; i < 5; i++) { free(g_wav[i]); g_wav[i] = NULL; }
    g_wavVol = g_set.sndVol;
}

/* spil lyd nr. ev, hvis den er slået til (force = "Afspil"-knappen) */
void sound_play(int ev, int force)
{
    if (ev < 0 || ev >= 5 || (!force && !g_set.snd[ev]) || g_testmode) return;
    wchar_t p[MAX_PATH];
    int c = portable_active() ? -1 : win_choice(ev, p, MAX_PATH);
    if (c == 0) return;                                  /* "(Ingen)" valgt i Windows */
    if (c == 1) { PlaySoundW(p, NULL, SND_FILENAME | SND_ASYNC | SND_NODEFAULT); return; }
    PlaySoundW(NULL, NULL, 0);                           /* stop en igangværende lyd, før bufferen kan skiftes */
    wav_check_volume();
    if (!g_wav[ev]) make_wav(ev);
    if (g_wav[ev]) PlaySoundW((LPCWSTR)g_wav[ev], NULL, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

/* ---------------- Windows-besked (notifikation) ---------------- */
static NOTIFYICONDATAW g_nid;
static int g_nidOn;

void notify_show(HWND owner, const wchar_t *title, const wchar_t *text)
{
    if (!g_set.notify || g_testmode) return;
    if (g_nidOn) Shell_NotifyIconW(NIM_DELETE, &g_nid);
    memset(&g_nid, 0, sizeof g_nid);
    g_nid.cbSize = sizeof g_nid;
    g_nid.hWnd = owner;
    g_nid.uID = 0x5F7;
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_INFO | NIF_MESSAGE;
    g_nid.uCallbackMessage = WM_APP + 90;            /* klik på beskeden: OneSFTP frem */
    g_nid.hIcon = (HICON)LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                     GetSystemMetrics(SM_CYSMICON), 0);
    wcpy(g_nid.szTip, L"OneSFTP", 128);
    wcpy(g_nid.szInfoTitle, title, 64);
    wcpy(g_nid.szInfo, text, 256);
    g_nid.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON | NIIF_NOSOUND;
    g_nid.hBalloonIcon = g_nid.hIcon;
    g_nidOn = Shell_NotifyIconW(NIM_ADD, &g_nid) != 0;
    if (g_nidOn) SetTimer(owner, 0x5F7, 15000, NULL);    /* ikonet fjernes igen bagefter */
}

void notify_clear(void)
{
    if (g_nidOn) Shell_NotifyIconW(NIM_DELETE, &g_nid);
    if (g_nid.hIcon) DestroyIcon(g_nid.hIcon);
    memset(&g_nid, 0, sizeof g_nid);
    g_nidOn = 0;
}

/* ---------------- farve efter filtype ---------------- */
static const wchar_t *const TYPE_NAME[6] = {L"Programmer og scripts", L"Arkiver", L"Billeder", L"Lyd og video", L"Dokumenter",
                                            L"Kode og web"};
static const wchar_t *const TYPE_EXT[6] = {
    L"exe msi msix appx bat cmd com scr ps1 psm1 vbs vbe js jse wsf wsh hta lnk reg cpl jar",
    L"zip 7z rar tar gz tgz bz2 tbz tbz2 xz txz zst tzst lzma iso cab cpio lzh lha",
    L"jpg jpeg png gif bmp webp svg ico tif tiff heic heif raw psd avif",
    L"mp3 wav flac ogg opus m4a aac wma mp4 mkv avi mov wmv webm m4v mpg mpeg",
    L"pdf doc docx xls xlsx ppt pptx odt ods odp rtf txt md csv epub",
    L"c h cpp hpp cs py php html htm css json xml yml yaml ini conf cfg sql sh go rs java ts"};
static const COLORREF TYPE_COL[6] = {RGB(196, 32, 32), RGB(128, 64, 176), RGB(30, 132, 60), RGB(196, 104, 0), RGB(0, 90, 180),
                                     RGB(0, 124, 124)};

const wchar_t *typecol_name(int g) { return g >= 0 && g < 6 ? TYPE_NAME[g] : L""; }
const wchar_t *typecol_default_ext(int g) { return g >= 0 && g < 6 ? TYPE_EXT[g] : L""; }
COLORREF typecol_default(int g) { return g >= 0 && g < 6 ? TYPE_COL[g] : 0; }
COLORREF typecol_get(int g) { return g_set.typeCol[g] & 0xFF000000u ? TYPE_COL[g] : (COLORREF)g_set.typeCol[g]; }

static COLORREF lighten(COLORREF c, double t)
{
    return RGB((int)(GetRValue(c) + (255 - GetRValue(c)) * t), (int)(GetGValue(c) + (255 - GetGValue(c)) * t),
               (int)(GetBValue(c) + (255 - GetBValue(c)) * t));
}

/* farven til en fil (1 = har en farve). Mapper og høj kontrast farves ikke. */
int typecol_for(const char *name, COLORREF *out)
{
    if (!g_set.typeColors || g_th.hc) return 0;
    const char *dot = strrchr(name, '.');
    if (!dot || !dot[1] || dot == name) return 0;
    wchar_t ext[32];
    int n = 0;
    for (const char *q = dot + 1; *q && n < 31; q++) {
        if ((unsigned char)*q >= 0x80) return 0;
        ext[n++] = (wchar_t)tolower((unsigned char)*q);
    }
    ext[n] = 0;
    for (int g = 0; g < 6; g++) {
        const wchar_t *list = g_set.typeExt[g][0] ? g_set.typeExt[g] : TYPE_EXT[g];
        for (const wchar_t *p = list; *p;) {
            while (*p == L' ' || *p == L',' || *p == L'.' || *p == L';') p++;
            const wchar_t *s = p;
            while (*p && *p != L' ' && *p != L',' && *p != L';') p++;
            if ((int)(p - s) == n && !_wcsnicmp(s, ext, (size_t)n)) {
                COLORREF c = typecol_get(g);
                *out = g_th.dark ? lighten(c, 0.45) : c;
                return 1;
            }
        }
    }
    return 0;
}

/* ---------------- accentfarve ---------------- */
/* Windows' egen accentfarve (Indstillinger → Personlige indstillinger → Farver) */
COLORREF accent_windows(void)
{
    DWORD v = 0, sz = sizeof v;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS)
        return (COLORREF)(v & 0xFFFFFFu);                /* 0xAABBGGRR = COLORREF */
    return RGB(0, 120, 212);                             /* Windows' standardblå */
}

/* 1 = der er en accentfarve (fra Windows eller valgt selv) */
int accent_get(COLORREF *c)
{
    if (g_set.accentMode == 2) { *c = (COLORREF)(g_set.accentCol & 0xFFFFFFu); return 1; }
    if (g_set.accentMode == 1) { *c = accent_windows(); return 1; }
    return 0;
}

/* lille farveprøve til Indstillinger (STM_SETIMAGE) */
HBITMAP swatch_bitmap(COLORREF c, int w, int h)
{
    HDC sd = GetDC(NULL), dc = CreateCompatibleDC(sd);
    HBITMAP b = CreateCompatibleBitmap(sd, w, h), ob = SelectObject(dc, b);
    HBRUSH br = CreateSolidBrush(c);
    RECT r = {0, 0, w, h};
    FillRect(dc, &r, br);
    FrameRect(dc, &r, (HBRUSH)GetStockObject(GRAY_BRUSH));
    DeleteObject(br);
    SelectObject(dc, ob);
    DeleteDC(dc);
    ReleaseDC(NULL, sd);
    return b;
}

/* ================= Billeder i hurtigvisning =================
   Afkodes med Windows' egne codecs (WIC). Codec'et vælges ud fra filens første bytes –
   kun Windows' indbyggede PNG/JPEG/GIF/BMP – så tredjeparts-codecs aldrig indlæses.
   Billeder over 100 megapixel afvises (beskyttelse mod "dekomprimeringsbomber"),
   og der skaleres ned til højst 2048 punkter, før billedet lægges i hukommelsen. */
#define COBJMACROS
#include <wincodec.h>

static const GUID G_FACT = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
static const GUID G_IFACT = {0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};
static const GUID G_PNG = {0x389ea17b, 0x5078, 0x4cde, {0xb6, 0xef, 0x25, 0xc1, 0x51, 0x75, 0xc7, 0x51}};
static const GUID G_JPG = {0x9456a480, 0xe88b, 0x43ea, {0x9e, 0x73, 0x0b, 0x2d, 0x9b, 0x71, 0xb1, 0xca}};
static const GUID G_GIF = {0x381dda3c, 0x9ce9, 0x4834, {0xa2, 0x3e, 0x1f, 0x98, 0xf8, 0xfc, 0x52, 0xbe}};
static const GUID G_BMP = {0x6b462062, 0x7cbf, 0x400d, {0x9f, 0xdb, 0x81, 0x3d, 0xd1, 0x0f, 0x27, 0x78}};
static const GUID G_IDEC = {0x9edde9e7, 0x8dee, 0x47ea, {0x99, 0xdf, 0xe6, 0xfa, 0xf2, 0xed, 0x44, 0xbf}};
static const GUID G_BGRA = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10}};  /* 32bppPBGRA */

int img_kind(const unsigned char *b, size_t n)
{
    if (n >= 8 && !memcmp(b, "\x89PNG\r\n\x1a\n", 8)) return 1;
    if (n >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return 2;
    if (n >= 6 && (!memcmp(b, "GIF87a", 6) || !memcmp(b, "GIF89a", 6))) return 3;
    if (n >= 14 && b[0] == 'B' && b[1] == 'M') return 4;
    return 0;
}

HBITMAP img_decode(const void *buf, size_t n, int *w, int *h)
{
    int kind = img_kind(buf, n);
    if (!kind || n > 0x7FFFFFFF) return NULL;
    const GUID *cls = kind == 1 ? &G_PNG : kind == 2 ? &G_JPG : kind == 3 ? &G_GIF : &G_BMP;
    IWICImagingFactory *f = NULL;
    IWICBitmapDecoder *d = NULL;
    IWICStream *st = NULL;
    IWICBitmapFrameDecode *fr = NULL;
    IWICBitmapScaler *sc = NULL;
    IWICFormatConverter *cv = NULL;
    HBITMAP bmp = NULL;
    UINT W = 0, H = 0;
    if (FAILED(CoCreateInstance(&G_FACT, NULL, CLSCTX_INPROC_SERVER, &G_IFACT, (void **)&f))) goto out;
    if (FAILED(CoCreateInstance(cls, NULL, CLSCTX_INPROC_SERVER, &G_IDEC, (void **)&d))) goto out;
    if (FAILED(IWICImagingFactory_CreateStream(f, &st))) goto out;
    if (FAILED(IWICStream_InitializeFromMemory(st, (BYTE *)buf, (DWORD)n))) goto out;
    if (FAILED(IWICBitmapDecoder_Initialize(d, (IStream *)st, WICDecodeMetadataCacheOnDemand))) goto out;
    if (FAILED(IWICBitmapDecoder_GetFrame(d, 0, &fr))) goto out;
    if (FAILED(IWICBitmapFrameDecode_GetSize(fr, &W, &H)) || !W || !H || (unsigned long long)W * H > 100000000ull) goto out;
    *w = (int)W;
    *h = (int)H;
    UINT tw = W, th = H;
    if (tw > 2048 || th > 2048) {
        double k = 2048.0 / (tw > th ? tw : th);
        tw = (UINT)(tw * k) ? (UINT)(tw * k) : 1;
        th = (UINT)(th * k) ? (UINT)(th * k) : 1;
    }
    if (FAILED(IWICImagingFactory_CreateBitmapScaler(f, &sc))) goto out;
    if (FAILED(IWICBitmapScaler_Initialize(sc, (IWICBitmapSource *)fr, tw, th, WICBitmapInterpolationModeFant))) goto out;
    if (FAILED(IWICImagingFactory_CreateFormatConverter(f, &cv))) goto out;
    if (FAILED(IWICFormatConverter_Initialize(cv, (IWICBitmapSource *)sc, &G_BGRA, WICBitmapDitherTypeNone, NULL, 0.0,
                                              WICBitmapPaletteTypeCustom))) goto out;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = (LONG)tw;
    bi.bmiHeader.biHeight = -(LONG)th;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    bmp = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp) goto out;
    if (FAILED(IWICFormatConverter_CopyPixels(cv, NULL, tw * 4, tw * 4 * th, bits))) { DeleteObject(bmp); bmp = NULL; }
out:
    if (cv) IWICFormatConverter_Release(cv);
    if (sc) IWICBitmapScaler_Release(sc);
    if (fr) IWICBitmapFrameDecode_Release(fr);
    if (st) IWICStream_Release(st);
    if (d) IWICBitmapDecoder_Release(d);
    if (f) IWICImagingFactory_Release(f);
    return bmp;
}

/* billedvindue: viser et HBITMAP. Fra start skaleret ned, så det passer (aldrig forstørret over 100 %).
   Ctrl+hjul zoomer ind/ud omkring musen (højst 1600 %, ud til "passer i vinduet"); er billedet større
   end vinduet, flyttes det med musen (træk), hjulet (op/ned) og Shift+hjul (til siden).
   Dobbeltklik skifter mellem "passer" og 100 %. Baggrunden er panelets farve fra temaet (img_setbg). */
typedef struct ImgView {
    double z;                /* 0 = passer i vinduet, ellers faktor (1.0 = 100 %) */
    double cx, cy;           /* punktet i billedet (0..1), der står midt i vinduet */
    int drag;
    POINT last;
} ImgView;
#define IMG_ZMAX 16.0

static ImgView *img_view(HWND h) { return (ImgView *)GetWindowLongPtrW(h, 2 * sizeof(LONG_PTR)); }

/* placering: skalering k og øverste venstre hjørne (x, y) i vinduet; holder cx/cy inden for billedet */
static double img_layout(HWND h, const BITMAP *bm, const RECT *r, int *x, int *y, int *dw, int *dh)
{
    ImgView *v = img_view(h);
    double k = 1.0;
    if (bm->bmWidth > r->right - 8 || bm->bmHeight > r->bottom - 8) {
        double kx = (double)(r->right - 8) / bm->bmWidth, ky = (double)(r->bottom - 8) / bm->bmHeight;
        k = kx < ky ? kx : ky;
        if (k <= 0) k = 0.01;
    }
    if (v && v->z > 0) k = v->z;
    *dw = (int)(bm->bmWidth * k);
    *dh = (int)(bm->bmHeight * k);
    if (*dw < 1) *dw = 1;
    if (*dh < 1) *dh = 1;
    double cx = v ? v->cx : 0.5, cy = v ? v->cy : 0.5;
    if (*dw <= r->right) { *x = (r->right - *dw) / 2; cx = 0.5; }
    else {
        double lo = r->right / 2.0 / *dw, hi = 1.0 - lo;          /* billedets kant må ikke komme ind i vinduet */
        if (cx < lo) cx = lo;
        if (cx > hi) cx = hi;
        *x = (int)floor(r->right / 2.0 - cx * *dw);
    }
    if (*dh <= r->bottom) { *y = (r->bottom - *dh) / 2; cy = 0.5; }
    else {
        double lo = r->bottom / 2.0 / *dh, hi = 1.0 - lo;
        if (cy < lo) cy = lo;
        if (cy > hi) cy = hi;
        *y = (int)floor(r->bottom / 2.0 - cy * *dh);
    }
    if (v) { v->cx = cx; v->cy = cy; }
    return k;
}

/* faktoren, når billedet "passer" */
static double img_fitk(const BITMAP *bm, const RECT *r)
{
    if (bm->bmWidth <= r->right - 8 && bm->bmHeight <= r->bottom - 8) return 1.0;
    double kx = (double)(r->right - 8) / bm->bmWidth, ky = (double)(r->bottom - 8) / bm->bmHeight, k = kx < ky ? kx : ky;
    return k > 0 ? k : 0.01;
}

/* ny faktor nk (0 = passer), med punktet pt (klient) stående stille */
static void img_zoom_to(HWND h, double nk, POINT pt)
{
    ImgView *v = img_view(h);
    HBITMAP b = (HBITMAP)GetWindowLongPtrW(h, 0);
    if (!v || !b) return;
    BITMAP bm;
    RECT r;
    GetObjectW(b, sizeof bm, &bm);
    GetClientRect(h, &r);
    if (r.right < 1 || r.bottom < 1) return;
    int x, y, dw, dh;
    img_layout(h, &bm, &r, &x, &y, &dw, &dh);
    double u = (double)(pt.x - x) / dw, w = (double)(pt.y - y) / dh;
    if (u < 0) u = 0;
    if (u > 1) u = 1;
    if (w < 0) w = 0;
    if (w > 1) w = 1;
    double fit = img_fitk(&bm, &r);
    if (nk > IMG_ZMAX) nk = IMG_ZMAX;
    if (nk && nk <= fit * 1.0001) nk = 0;                       /* længere ud end "passer" giver ingen mening */
    v->z = nk;
    double k = nk ? nk : fit, ndw = bm.bmWidth * k, ndh = bm.bmHeight * k;
    v->cx = (r.right / 2.0 - (pt.x - u * ndw)) / ndw;
    v->cy = (r.bottom / 2.0 - (pt.y - w * ndh)) / ndh;
    InvalidateRect(h, NULL, FALSE);
}

static LRESULT CALLBACK img_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CREATE: {
        ImgView *v = calloc(1, sizeof *v);
        if (v) { v->cx = v->cy = 0.5; }
        SetWindowLongPtrW(h, 2 * sizeof(LONG_PTR), (LONG_PTR)v);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        HBRUSH bg = CreateSolidBrush((COLORREF)GetWindowLongPtrW(h, sizeof(LONG_PTR)));
        HBITMAP b = (HBITMAP)GetWindowLongPtrW(h, 0);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP buf = CreateCompatibleBitmap(dc, r.right ? r.right : 1, r.bottom ? r.bottom : 1);
        HGDIOBJ ob = SelectObject(mem, buf);
        FillRect(mem, &r, bg);
        if (b && r.right > 0 && r.bottom > 0) {
            BITMAP bm;
            GetObjectW(b, sizeof bm, &bm);
            int x, y, dw, dh;
            double k = img_layout(h, &bm, &r, &x, &y, &dw, &dh);
            /* kun den synlige del tegnes – også ved stor zoom */
            int vx0 = x > 0 ? x : 0, vy0 = y > 0 ? y : 0;
            int vx1 = x + dw < r.right ? x + dw : r.right, vy1 = y + dh < r.bottom ? y + dh : r.bottom;
            int sx0 = (int)floor((vx0 - x) / k), sy0 = (int)floor((vy0 - y) / k);
            int sx1 = (int)ceil((vx1 - x) / k), sy1 = (int)ceil((vy1 - y) / k);
            if (sx0 < 0) sx0 = 0;
            if (sy0 < 0) sy0 = 0;
            if (sx1 > bm.bmWidth) sx1 = bm.bmWidth;
            if (sy1 > bm.bmHeight) sy1 = bm.bmHeight;
            if (sx1 > sx0 && sy1 > sy0) {
                int dx0 = x + (int)floor(sx0 * k), dy0 = y + (int)floor(sy0 * k);
                int dx1 = sx1 == bm.bmWidth ? x + dw : x + (int)ceil(sx1 * k), dy1 = sy1 == bm.bmHeight ? y + dh : y + (int)ceil(sy1 * k);
                HDC src = CreateCompatibleDC(dc);
                HGDIOBJ os = SelectObject(src, b);
                BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};      /* gennemsigtighed (PNG) */
                SetStretchBltMode(mem, HALFTONE);
                SetBrushOrgEx(mem, 0, 0, NULL);
                GdiAlphaBlend(mem, dx0, dy0, dx1 - dx0 > 0 ? dx1 - dx0 : 1, dy1 - dy0 > 0 ? dy1 - dy0 : 1, src, sx0, sy0,
                              sx1 - sx0, sy1 - sy0, bf);
                SelectObject(src, os);
                DeleteDC(src);
            }
        }
        BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(buf);
        DeleteDC(mem);
        DeleteObject(bg);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        ImgView *v = img_view(h);
        HBITMAP b = (HBITMAP)GetWindowLongPtrW(h, 0);
        if (!v || !b) return 0;
        int delta = GET_WHEEL_DELTA_WPARAM(w);
        POINT pt = {(short)LOWORD(l), (short)HIWORD(l)};          /* skærm-koordinater */
        ScreenToClient(h, &pt);
        BITMAP bm;
        RECT r;
        GetObjectW(b, sizeof bm, &bm);
        GetClientRect(h, &r);
        if (GET_KEYSTATE_WPARAM(w) & MK_CONTROL) {
            double cur = v->z > 0 ? v->z : img_fitk(&bm, &r);
            img_zoom_to(h, cur * pow(1.25, delta / 120.0), pt);
        } else if (v->z > 0) {                                     /* rul i et stort billede */
            int x, y, dw, dh;
            img_layout(h, &bm, &r, &x, &y, &dw, &dh);
            double step = delta / 120.0 * 60.0;
            if (GET_KEYSTATE_WPARAM(w) & MK_SHIFT) v->cx -= step / dw;
            else v->cy -= step / dh;
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    }
    case WM_MOUSEHWHEEL: {
        ImgView *v = img_view(h);
        HBITMAP b = (HBITMAP)GetWindowLongPtrW(h, 0);
        if (!v || !b || v->z <= 0) return 0;
        BITMAP bm;
        RECT r;
        int x, y, dw, dh;
        GetObjectW(b, sizeof bm, &bm);
        GetClientRect(h, &r);
        img_layout(h, &bm, &r, &x, &y, &dw, &dh);
        v->cx += GET_WHEEL_DELTA_WPARAM(w) / 120.0 * 60.0 / dw;
        InvalidateRect(h, NULL, FALSE);
        return 0;
    }
    case WM_LBUTTONDBLCLK: {                                       /* passer ↔ 100 % */
        ImgView *v = img_view(h);
        if (!v) return 0;
        POINT pt = {(short)LOWORD(l), (short)HIWORD(l)};
        img_zoom_to(h, v->z > 0 ? 0 : 1.0, pt);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        ImgView *v = img_view(h);
        if (!v || v->z <= 0) return 0;
        v->drag = 1;
        v->last.x = (short)LOWORD(l);
        v->last.y = (short)HIWORD(l);
        SetCapture(h);
        return 0;
    }
    case WM_MOUSEMOVE: {
        ImgView *v = img_view(h);
        HBITMAP b = (HBITMAP)GetWindowLongPtrW(h, 0);
        if (!v || !v->drag || !b) return 0;
        POINT pt = {(short)LOWORD(l), (short)HIWORD(l)};
        BITMAP bm;
        RECT r;
        int x, y, dw, dh;
        GetObjectW(b, sizeof bm, &bm);
        GetClientRect(h, &r);
        img_layout(h, &bm, &r, &x, &y, &dw, &dh);
        v->cx -= (double)(pt.x - v->last.x) / dw;
        v->cy -= (double)(pt.y - v->last.y) / dh;
        v->last = pt;
        InvalidateRect(h, NULL, FALSE);
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED: {
        ImgView *v = img_view(h);
        if (v && v->drag) { v->drag = 0; if (m == WM_LBUTTONUP) ReleaseCapture(); }
        return 0;
    }
    case WM_SETCURSOR: {
        ImgView *v = img_view(h);
        if (LOWORD(l) == HTCLIENT && v && v->z > 0) { SetCursor(LoadCursorW(NULL, IDC_SIZEALL)); return TRUE; }
        break;
    }
    case WM_SIZE: InvalidateRect(h, NULL, FALSE); return 0;
    case WM_DESTROY: {
        HBITMAP b = (HBITMAP)SetWindowLongPtrW(h, 0, 0);
        if (b) DeleteObject(b);
        free((ImgView *)SetWindowLongPtrW(h, 2 * sizeof(LONG_PTR), 0));
        return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

HWND img_window(HWND parent, int id)
{
    static int reg;
    if (!reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = img_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = L"OneSFTPImage";
        wc.style = CS_DBLCLKS;
        wc.cbWndExtra = 3 * sizeof(LONG_PTR);
        RegisterClassW(&wc);
        reg = 1;
    }
    return CreateWindowExW(WS_EX_CLIENTEDGE, L"OneSFTPImage", L"", WS_CHILD, 0, 0, 10, 10, parent, (HMENU)(INT_PTR)id,
                           GetModuleHandleW(NULL), NULL);
}

/* nyt billede (NULL = intet); det gamle frigives, og zoom starter forfra ("passer") */
void img_set(HWND h, HBITMAP b, COLORREF bg)
{
    HBITMAP old = (HBITMAP)SetWindowLongPtrW(h, 0, (LONG_PTR)b);
    SetWindowLongPtrW(h, sizeof(LONG_PTR), (LONG_PTR)bg);
    if (old && old != b) DeleteObject(old);
    ImgView *v = img_view(h);
    if (v && old != b) { v->z = 0; v->cx = v->cy = 0.5; }
    InvalidateRect(h, NULL, FALSE);
}

/* kun ny baggrundsfarve (temaet er skiftet) */
void img_setbg(HWND h, COLORREF bg)
{
    SetWindowLongPtrW(h, sizeof(LONG_PTR), (LONG_PTR)bg);
    InvalidateRect(h, NULL, FALSE);
}
