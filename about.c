/*
 * OneSFTP - about.c : "Om OneSFTP" med banner, nøgletal, links og opdateringsknap
 * (c) 2026 Knud Kjølhede Petersen
 */
#include "ui.h"
#include <bcrypt.h>
#include <libssh2.h>
#include <openssl/crypto.h>
#include <math.h>

static HWND g_about;
static HFONT g_fTitle, g_fSub, g_fBold, g_fLink, g_fMono;
static wchar_t g_sha[80];

HWND about_hwnd(void) { return g_about; }

/* opdateringstjekket melder tilbage hertil, når det er startet fra Om-vinduet */
void about_update_text(const wchar_t *t)
{
    if (g_about) SetDlgItemTextW(g_about, IDC_A_UPD, t);
}

/* SHA-256 af programfilen – så man kan sammenligne med den, der står på knuds.net */
static void exe_sha256(wchar_t *out, int cap)
{
    wchar_t path[MAX_PATH];
    out[0] = 0;
    if (!GetModuleFileNameW(NULL, path, MAX_PATH)) return;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    BCRYPT_ALG_HANDLE alg;
    BCRYPT_HASH_HANDLE hh;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0)) { CloseHandle(f); return; }
    if (!BCryptCreateHash(alg, &hh, NULL, 0, NULL, 0, 0)) {
        BYTE buf[65536], h[32];
        DWORD got;
        while (ReadFile(f, buf, sizeof buf, &got, NULL) && got) BCryptHashData(hh, buf, got, 0);
        if (!BCryptFinishHash(hh, h, 32, 0))
            for (int i = 0; i < 32 && i * 2 + 2 < cap; i++) _snwprintf(out + i * 2, 3, L"%02x", h[i]);
        BCryptDestroyHash(hh);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
}

static void build_date(wchar_t *out, int cap)
{
    static const char *const en[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    static const wchar_t *const da[] = {L"januar", L"februar", L"marts", L"april", L"maj", L"juni", L"juli", L"august",
                                        L"september", L"oktober", L"november", L"december"};
    const char *d = __DATE__;                        /* "Dec  6 2026" */
    int m = 0;
    for (int i = 0; i < 12; i++) if (!strncmp(d, en[i], 3)) m = i;
    _snwprintf(out, cap, TR(L"%d. %s %hs"), atoi(d + 4), TR(da[m]), d + 7);
}

static COLORREF mix(COLORREF a, COLORREF b, int t, int n)
{
    return RGB(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t / n, GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t / n,
               GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t / n);
}

/* ---------------- animeret 3D-logo ----------------
   Ikonet sidder på forsiden af en lille "flise" med tykkelse, der drejer roligt frem og tilbage i 3D
   (perspektiv, lys og skygge, glans der glider hen over). Tegnes i software med 2x2 kantudjævning
   ind i et billede i hukommelsen, så intet flimrer. Står stille, hvis Windows' "Vis animationer" er slået
   fra, og i høj kontrast. */
typedef struct { double x, y, z; } V3;
static BYTE *g_tex;                                 /* ikonet som premultipliceret BGRA */
static int g_texN;
static HDC g_bdc;                                   /* billede af hele banneret */
static HBITMAP g_bbm;
static BYTE *g_bits;
static int g_bw, g_bh;
static double g_t0;

static int anim_on(void)
{
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    return on && !g_th.hc;
}

/* ikonet ind i en BGRA-tekstur: tegnet på sort og på hvid giver farve og gennemsigtighed */
static void make_texture(int n)
{
    if (g_tex && g_texN == n) return;
    free(g_tex);
    g_tex = calloc((size_t)n * n, 4);
    g_texN = n;
    HICON ic = (HICON)LoadImageW(g_hInst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, n, n, 0);
    if (!ic || !g_tex) return;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = n;
    bi.bmiHeader.biHeight = -n;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    HDC sc = GetDC(NULL), dc = CreateCompatibleDC(sc);
    BYTE *pb[2] = {NULL, NULL};
    HBITMAP bm[2];
    for (int k = 0; k < 2; k++) {
        void *bits;
        bm[k] = CreateDIBSection(sc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        pb[k] = bits;
        HGDIOBJ o = SelectObject(dc, bm[k]);
        RECT r = {0, 0, n, n};
        FillRect(dc, &r, (HBRUSH)GetStockObject(k ? WHITE_BRUSH : BLACK_BRUSH));
        DrawIconEx(dc, 0, 0, ic, n, n, 0, NULL, DI_NORMAL);
        GdiFlush();
        SelectObject(dc, o);
    }
    for (int i = 0; i < n * n; i++) {
        BYTE *b = pb[0] + i * 4, *w = pb[1] + i * 4, *o = g_tex + i * 4;
        int a = 255 - ((w[1] - b[1]) + (w[2] - b[2]) + (w[0] - b[0])) / 3;
        if (a < 0) a = 0;
        if (a > 255) a = 255;
        o[0] = b[0]; o[1] = b[1]; o[2] = b[2]; o[3] = (BYTE)a;          /* på sort = allerede premultipliceret */
    }
    DeleteObject(bm[0]);
    DeleteObject(bm[1]);
    DeleteDC(dc);
    ReleaseDC(NULL, sc);
    DestroyIcon(ic);
}

/* projektiv afbildning fra enhedskvadratet til en firkant – og dens inverse */
static void homography(const double q[4][2], double H[9])
{
    double x0 = q[0][0], y0 = q[0][1], x1 = q[1][0], y1 = q[1][1], x2 = q[2][0], y2 = q[2][1], x3 = q[3][0], y3 = q[3][1];
    double dx1 = x1 - x2, dx2 = x3 - x2, dx3 = x0 - x1 + x2 - x3, dy1 = y1 - y2, dy2 = y3 - y2, dy3 = y0 - y1 + y2 - y3;
    double den = dx1 * dy2 - dx2 * dy1, g = 0, hh = 0;
    if (fabs(den) > 1e-12) { g = (dx3 * dy2 - dx2 * dy3) / den; hh = (dx1 * dy3 - dx3 * dy1) / den; }
    double M[9] = {x1 - x0 + g * x1, x3 - x0 + hh * x3, x0, y1 - y0 + g * y1, y3 - y0 + hh * y3, y0, g, hh, 1};
    double det = M[0] * (M[4] * M[8] - M[5] * M[7]) - M[1] * (M[3] * M[8] - M[5] * M[6]) + M[2] * (M[3] * M[7] - M[4] * M[6]);
    if (fabs(det) < 1e-12) { memset(H, 0, 9 * sizeof(double)); return; }
    H[0] = (M[4] * M[8] - M[5] * M[7]) / det; H[1] = (M[2] * M[7] - M[1] * M[8]) / det; H[2] = (M[1] * M[5] - M[2] * M[4]) / det;
    H[3] = (M[5] * M[6] - M[3] * M[8]) / det; H[4] = (M[0] * M[8] - M[2] * M[6]) / det; H[5] = (M[2] * M[3] - M[0] * M[5]) / det;
    H[6] = (M[3] * M[7] - M[4] * M[6]) / det; H[7] = (M[1] * M[6] - M[0] * M[7]) / det; H[8] = (M[0] * M[4] - M[1] * M[3]) / det;
}

static void tex_sample(double u, double v, double *c)          /* bilineær, premultipliceret */
{
    int n = g_texN;
    double x = u * (n - 1), y = v * (n - 1);
    int x0 = (int)x, y0 = (int)y;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x0 > n - 2) x0 = n - 2;
    if (y0 > n - 2) y0 = n - 2;
    double fx = x - x0, fy = y - y0;
    for (int k = 0; k < 4; k++) {
        double a = g_tex[((size_t)y0 * n + x0) * 4 + k], b = g_tex[((size_t)y0 * n + x0 + 1) * 4 + k];
        double cc = g_tex[((size_t)(y0 + 1) * n + x0) * 4 + k], d = g_tex[((size_t)(y0 + 1) * n + x0 + 1) * 4 + k];
        c[k] = (a * (1 - fx) + b * fx) * (1 - fy) + (cc * (1 - fx) + d * fx) * fy;
    }
}

static void draw_logo(int cx, int cy, int size, double t, int dark)
{
    if (!g_bits || !g_tex) return;
    double A = size * 0.5, D = size * 0.16, dist = size * 3.6;
    double yaw = 0.55 * sin(t * 0.85), pitch = -0.16 + 0.07 * sin(t * 0.55 + 1.0), bob = 2.5 * sin(t * 1.3) * size / 64.0;
    if (t < 0) { yaw = 0.35; pitch = -0.14; bob = 0; }          /* stillbillede: let drejet */
    V3 v[8];
    for (int i = 0; i < 8; i++) {
        V3 p = {(i & 1) ? A : -A, (i & 2) ? A : -A, (i & 4) ? D : -D};      /* z < 0 = forsiden mod kameraet */
        double x = p.x * cos(yaw) + p.z * sin(yaw), z = -p.x * sin(yaw) + p.z * cos(yaw);
        double y = p.y * cos(pitch) - z * sin(pitch);
        z = p.y * sin(pitch) + z * cos(pitch);
        v[i] = (V3){x, y, z};
    }
    /* flader: fire hjørner i rækkefølgen (0,0) (1,0) (1,1) (0,1) set udefra; tex = forsiden */
    static const int F[6][4] = {{2, 3, 1, 0}, {7, 6, 4, 5}, {6, 2, 0, 4}, {3, 7, 5, 1}, {6, 7, 3, 2}, {0, 1, 5, 4}};
    double L[3] = {-0.45, 0.55, -0.70};
    double ll = sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
    for (int k = 0; k < 3; k++) L[k] /= ll;
    double Hs[6][9], shade[6];
    int vis[6], nv = 0;
    double minx = 1e9, maxx = -1e9, miny = 1e9, maxy = -1e9;
    for (int f = 0; f < 6; f++) {
        V3 a = v[F[f][0]], b = v[F[f][1]], c = v[F[f][3]];
        double ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z, wx = c.x - a.x, wy = c.y - a.y, wz = c.z - a.z;
        double nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx, nl = sqrt(nx * nx + ny * ny + nz * nz);
        if (nl < 1e-9) continue;
        nx /= nl; ny /= nl; nz /= nl;
        double cxv = a.x, cyv = a.y, czv = a.z + dist;                    /* fra kameraet til fladen */
        if (nx * cxv + ny * cyv + nz * czv >= 0) continue;              /* vender væk */
        double q[4][2];
        for (int k = 0; k < 4; k++) {
            V3 p = v[F[f][k]];
            double s = dist / (p.z + dist);
            q[k][0] = cx + p.x * s;
            q[k][1] = cy - p.y * s + bob;
            if (q[k][0] < minx) minx = q[k][0];
            if (q[k][0] > maxx) maxx = q[k][0];
            if (q[k][1] < miny) miny = q[k][1];
            if (q[k][1] > maxy) maxy = q[k][1];
        }
        homography(q, Hs[nv]);
        double lam = nx * L[0] + ny * L[1] + nz * L[2];
        shade[nv] = 0.45 + 0.55 * (lam > 0 ? lam : 0);
        vis[nv++] = f;
    }
    /* blød skygge under flisen */
    double sx = cx, sy = cy + A * 1.22, rx = A * (1.05 - 0.04 * bob / (size / 64.0 + 1e-9)), ry = A * 0.2;
    for (int y = (int)(sy - ry); y <= (int)(sy + ry); y++) {
        if (y < 0 || y >= g_bh) continue;
        for (int x = (int)(sx - rx); x <= (int)(sx + rx); x++) {
            if (x < 0 || x >= g_bw) continue;
            double dx = (x - sx) / rx, dy = (y - sy) / ry, r2 = dx * dx + dy * dy;
            if (r2 >= 1) continue;
            double a = 0.38 * (1 - r2) * (1 - r2);
            BYTE *px = g_bits + ((size_t)y * g_bw + x) * 4;
            for (int k = 0; k < 3; k++) px[k] = (BYTE)(px[k] * (1 - a));
        }
    }
    COLORREF side = dark ? RGB(40, 120, 200) : RGB(30, 95, 175);
    double glint = 0.5 - yaw * 1.1 + 0.15 * sin(t * 0.4);
    for (int y = (int)miny - 1; y <= (int)maxy + 1; y++) {
        if (y < 0 || y >= g_bh) continue;
        for (int x = (int)minx - 1; x <= (int)maxx + 1; x++) {
            if (x < 0 || x >= g_bw) continue;
            double acc[4] = {0, 0, 0, 0};
            for (int s = 0; s < 4; s++) {                               /* 2x2 delprøver */
                double px = x + 0.25 + 0.5 * (s & 1), py = y + 0.25 + 0.5 * (s >> 1);
                for (int k = 0; k < nv; k++) {
                    const double *H = Hs[k];
                    double w = H[6] * px + H[7] * py + H[8];
                    if (fabs(w) < 1e-12) continue;
                    double u = (H[0] * px + H[1] * py + H[2]) / w, vv = (H[3] * px + H[4] * py + H[5]) / w;
                    if (u < 0 || u > 1 || vv < 0 || vv > 1) continue;
                    double col[3];
                    if (vis[k] == 0) {                                  /* forsiden: lys flise med ikonet */
                        double g = 1.0 - 0.13 * vv, edge = fmin(fmin(u, 1 - u), fmin(vv, 1 - vv));
                        double base[3] = {255 * g, 250 * g, 244 * g};   /* BGR */
                        if (edge < 0.035) for (int c = 0; c < 3; c++) base[c] *= 0.82;
                        double tc[4];
                        double iu = (u - 0.1) / 0.8, iv = (vv - 0.1) / 0.8;
                        if (iu >= 0 && iu <= 1 && iv >= 0 && iv <= 1) tex_sample(iu, iv, tc);
                        else tc[0] = tc[1] = tc[2] = tc[3] = 0;
                        double ta = tc[3] / 255.0;
                        for (int c = 0; c < 3; c++) col[c] = tc[c] + base[c] * (1 - ta);
                        double d = (u + vv) * 0.5 - glint, sp = 0.5 * exp(-d * d / 0.004);
                        for (int c = 0; c < 3; c++) col[c] = col[c] * shade[k] * 1.08 + (255 - col[c]) * sp;
                    } else {
                        double hl = (vis[k] == 4) ? 1.15 : 1.0;          /* toppen lidt lysere */
                        col[0] = GetBValue(side) * shade[k] * hl;
                        col[1] = GetGValue(side) * shade[k] * hl;
                        col[2] = GetRValue(side) * shade[k] * hl;
                    }
                    for (int c = 0; c < 3; c++) acc[c] += col[c] > 255 ? 255 : col[c];
                    acc[3] += 1;
                    break;
                }
            }
            if (acc[3] <= 0) continue;
            double a = acc[3] / 4.0;
            BYTE *p = g_bits + ((size_t)y * g_bw + x) * 4;
            for (int c = 0; c < 3; c++) p[c] = (BYTE)(acc[c] / 4.0 + p[c] * (1 - a) + 0.5);
        }
    }
}

static void draw_banner_ex(DRAWITEMSTRUCT *di, int iconDip, HFONT fTitle, HFONT fSub)
{
    RECT r0 = di->rcItem;
    int w = r0.right - r0.left, hgt = r0.bottom - r0.top;
    if (w <= 0 || hgt <= 0) return;
    if (!g_bdc || g_bw != w || g_bh != hgt) {                       /* billedet i hukommelsen */
        if (g_bdc) { DeleteDC(g_bdc); DeleteObject(g_bbm); }
        BITMAPINFO bi;
        memset(&bi, 0, sizeof bi);
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -hgt;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void *bits = NULL;
        g_bdc = CreateCompatibleDC(di->hDC);
        g_bbm = CreateDIBSection(di->hDC, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        g_bits = bits;
        g_bw = w;
        g_bh = hgt;
        SelectObject(g_bdc, g_bbm);
    }
    HDC dc = g_bdc;
    int anim = anim_on();
    double t = anim ? (double)GetTickCount64() / 1000.0 - g_t0 : -1;
    COLORREF c1, c2, fg = RGB(255, 255, 255), fg2 = RGB(215, 232, 250);
    if (g_th.hc) { c1 = c2 = GetSysColor(COLOR_HIGHLIGHT); fg = fg2 = GetSysColor(COLOR_HIGHLIGHTTEXT); }
    else if (g_th.dark) { c1 = RGB(16, 42, 82); c2 = RGB(10, 92, 110); }
    else { c1 = RGB(20, 70, 160); c2 = RGB(0, 140, 160); }
    const int N = 64;                                /* blød overgang fra venstre mod højre */
    for (int i = 0; i < N; i++) {
        RECT s = {w * i / N, 0, w * (i + 1) / N, hgt};
        HBRUSH b = CreateSolidBrush(mix(c1, c2, i, N - 1));
        FillRect(dc, &s, b);
        DeleteObject(b);
    }
    UINT dpi = GetDpiForWindow(di->hwndItem);
    if (!dpi) dpi = 96;
    if (!g_th.hc) {                                  /* "data-bølger", der løber, med små pakker på vej */
        double ph = t > 0 ? t : 0;
        HPEN pen = CreatePen(PS_SOLID, 1, mix(c2, RGB(255, 255, 255), 1, 6));
        HBRUSH pk = CreateSolidBrush(mix(c2, RGB(255, 255, 255), 3, 5));
        HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, pk);
        int prad = MulDiv(2, (int)dpi, 96);
        for (int k = 0; k < 3; k++) {
            int base = hgt * (55 + k * 12) / 100;
            double sp = 1.4 + 0.5 * k;
            MoveToEx(dc, w / 2, base, NULL);
            for (int x = w / 2; x <= w; x += 4) LineTo(dc, x, base + (int)(6.0 * sin((x + k * 37) / 23.0 - ph * sp)));
            for (int q = 0; q < 2; q++) {            /* pakker fra venstre mod højre */
                double span = w / 2.0, pos = fmod(ph * (40 + 12 * k) + q * span / 2 + k * 53, span);
                int x = (int)(w / 2 + pos), y = base + (int)(6.0 * sin((x + k * 37) / 23.0 - ph * sp));
                SelectObject(dc, GetStockObject(NULL_PEN));
                Ellipse(dc, x - prad, y - prad, x + prad + 1, y + prad + 1);
                SelectObject(dc, pen);
            }
        }
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(pen);
        DeleteObject(pk);
    }
    int isz = MulDiv(iconDip, (int)dpi, 96), pad = MulDiv(18, (int)dpi, 96);
    if (g_th.hc) {                                   /* høj kontrast: fladt ikon som før */
        HICON ic = (HICON)LoadImageW(g_hInst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, isz, isz, 0);
        if (ic) { DrawIconEx(dc, pad, (hgt - isz) / 2, ic, isz, isz, 0, NULL, DI_NORMAL); DestroyIcon(ic); }
    } else {
        make_texture(isz >= 96 ? 256 : 128);
        GdiFlush();
        draw_logo(pad + isz / 2, hgt / 2 - isz / 12, isz * 15 / 16, t, g_th.dark);
    }
    SetBkMode(dc, TRANSPARENT);
    int tx = pad * 2 + isz;
    RECT tr = {tx, hgt / 2 - MulDiv(30, (int)dpi, 96), w - pad, hgt};
    HGDIOBJ of = SelectObject(dc, fTitle);
    SetTextColor(dc, fg);
    DrawTextW(dc, L"OneSFTP", -1, &tr, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    SIZE ts;
    GetTextExtentPoint32W(dc, L"OneSFTP", 7, &ts);
    tr.top += ts.cy;
    SelectObject(dc, fSub);
    SetTextColor(dc, fg2);
    wchar_t sub[160], bd[40];
    build_date(bd, 40);
    _snwprintf(sub, 160, TR(L"Version %s  ·  64-bit  ·  bygget %s"), APP_VER, bd);
    DrawTextW(dc, sub, -1, &tr, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    GetTextExtentPoint32W(dc, sub, (int)wcslen(sub), &ts);
    tr.top += ts.cy + 2;
    DrawTextW(dc, TR(L"Sikker filoverførsel til Windows 11 – én fil, ingen installation"), -1, &tr,
              DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, of);
    BitBlt(di->hDC, r0.left, r0.top, w, hgt, dc, 0, 0, SRCCOPY);
}

static void draw_banner(DRAWITEMSTRUCT *di) { draw_banner_ex(di, 64, g_fTitle, g_fSub); }

/* ---- samme animerede banner på Velkommen-siden i Indstillinger: ikonet 50 % større ---- */
static HFONT g_wTitle, g_wSub, g_wHead;
#define WELCOME_TIMER 78

void welcome_setup(HWND pane, int bannerId, int headId)
{
    UINT dpi = GetDpiForWindow(pane);
    if (!dpi) dpi = 96;
    if (!g_wTitle) g_wTitle = CreateFontW(-MulDiv(34, (int)dpi, 72), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    if (!g_wSub) g_wSub = CreateFontW(-MulDiv(10, (int)dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    if (!g_wHead) g_wHead = CreateFontW(-MulDiv(13, (int)dpi, 72), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    SendDlgItemMessageW(pane, headId, WM_SETFONT, (WPARAM)g_wHead, FALSE);
    (void)bannerId;
    if (!g_about) g_t0 = (double)GetTickCount64() / 1000.0;
    SetTimer(pane, WELCOME_TIMER, 33, NULL);
}

void welcome_draw(DRAWITEMSTRUCT *di) { draw_banner_ex(di, 96, g_wTitle, g_wSub); }

/* kaldes fra rudens WM_TIMER: tegn kun igen, når banneret faktisk ses */
int welcome_tick(HWND pane, UINT_PTR id, int bannerId)
{
    if (id != WELCOME_TIMER) return 0;
    HWND b = GetDlgItem(pane, bannerId);
    if (b && IsWindowVisible(b) && !IsIconic(GetAncestor(pane, GA_ROOTOWNER)) && anim_on()) InvalidateRect(b, NULL, FALSE);
    return 1;
}

void welcome_free(void)
{
    if (!g_about && g_bdc) { DeleteDC(g_bdc); DeleteObject(g_bbm); g_bdc = NULL; g_bbm = NULL; g_bits = NULL; }
    if (g_wTitle) DeleteObject(g_wTitle);
    if (g_wSub) DeleteObject(g_wSub);
    if (g_wHead) DeleteObject(g_wHead);
    g_wTitle = g_wSub = g_wHead = NULL;
}

static void about_info(wchar_t *out, int cap)
{
    wchar_t ad[MAX_PATH];
    app_dir(ad, MAX_PATH);
    _snwprintf(out, cap,
               L"OneSFTP %s\r\nlibssh2 %hs (commit %hs, OpenSSL %hs)\r\nSHA-256 af OneSFTP.exe: %s\r\nDatamappe: %s%s\r\n",
               APP_VER, libssh2_version(0), SSH2_COMMIT, OpenSSL_version(OPENSSL_VERSION_STRING), g_sha, ad,
               portable_active() ? L" (bærbar)" : L"");
}

static INT_PTR CALLBACK about_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_INITDIALOG: {
        g_about = h;
        set_icon(h);
        UINT dpi = GetDpiForWindow(h);
        if (!dpi) dpi = 96;
        g_fTitle = CreateFontW(-MulDiv(26, (int)dpi, 72), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        g_fSub = CreateFontW(-MulDiv(9, (int)dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        g_fBold = CreateFontW(-MulDiv(9, (int)dpi, 72), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        g_fLink = CreateFontW(-MulDiv(9, (int)dpi, 72), 0, 0, 0, FW_NORMAL, 0, TRUE, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        g_fMono = CreateFontW(-MulDiv(9, (int)dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
        SendDlgItemMessageW(h, IDC_A_WEB, WM_SETFONT, (WPARAM)g_fLink, FALSE);
        SendDlgItemMessageW(h, IDC_A_DONATE, WM_SETFONT, (WPARAM)g_fLink, FALSE);
        SendDlgItemMessageW(h, IDC_A_SHA, WM_SETFONT, (WPARAM)g_fMono, FALSE);
        static const int bold[] = {IDC_A_L1, IDC_A_L2, IDC_A_L3, IDC_A_L4, IDC_A_L5};
        for (size_t i = 0; i < sizeof bold / sizeof bold[0]; i++) SendDlgItemMessageW(h, bold[i], WM_SETFONT, (WPARAM)g_fBold, FALSE);
        exe_sha256(g_sha, 80);
        wchar_t t[600], ad[MAX_PATH];
        _snwprintf(t, 600, L"libssh2 %hs (commit %hs) med OpenSSL %hs – kvantesikker nøgleudveksling (ML-KEM). "
                           L"TLS via Windows Schannel (1.2/1.3). Gemte koder: Windows DPAPI eller AES-256-GCM med Argon2id.",
                   libssh2_version(0), SSH2_COMMIT, OpenSSL_version(OPENSSL_VERSION_STRING));
        SetDlgItemTextW(h, IDC_A_SEC, t);
        _snwprintf(t, 600, L"%.32s\r\n%.32s", g_sha, g_sha[0] ? g_sha + 32 : L"");
        SetDlgItemTextW(h, IDC_A_SHA, g_sha[0] ? t : L"(kunne ikke beregnes)");
        app_dir(ad, MAX_PATH);
        if (portable_active()) {                     /* bærbar tilstand: sig det */
            wchar_t pa[MAX_PATH + 40];
            _snwprintf(pa, MAX_PATH + 40, TR(L"%s (bærbar tilstand)"), ad);
            pa[MAX_PATH + 39] = 0;
            SetDlgItemTextW(h, IDC_A_DATA, pa);
        } else SetDlgItemTextW(h, IDC_A_DATA, ad);
        SetDlgItemTextW(h, IDC_A_UPD, g_set.updateCheck ? L"Søger automatisk én gang i døgnet." : L"Automatisk søgning er slået fra.");
        center_on(h, GetParent(h));
        SetFocus(GetDlgItem(h, IDC_A_CHECK));
        g_t0 = (double)GetTickCount64() / 1000.0;
        SetTimer(h, 77, 33, NULL);
        return FALSE;
    }
    case WM_DRAWITEM:
        if (w == IDC_A_BANNER) { draw_banner((DRAWITEMSTRUCT *)l); return TRUE; }
        break;
    case WM_TIMER:                                     /* logoet drejer: ca. 30 billeder i sekundet */
        if (w == 77 && IsWindowVisible(h) && !IsIconic(GetAncestor(h, GA_ROOTOWNER)) && anim_on())
            InvalidateRect(GetDlgItem(h, IDC_A_BANNER), NULL, FALSE);
        break;
    case WM_CTLCOLORSTATIC: {                          /* links: blå (lys i mørkt tema) og understreget via teksten */
        HWND c = (HWND)l;
        int id = GetDlgCtrlID(c);
        if (id == IDC_A_WEB || id == IDC_A_DONATE) {
            HDC dc = (HDC)w;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, g_th.hc ? GetSysColor(COLOR_HOTLIGHT) : g_th.dark ? RGB(110, 180, 255) : RGB(0, 90, 200));
            return (INT_PTR)theme_brush(TH_OWN() ? g_th.bg : GetSysColor(COLOR_BTNFACE));
        }
        break;
    }
    case WM_SETCURSOR: {
        int id = GetDlgCtrlID((HWND)w);
        if (id == IDC_A_WEB || id == IDC_A_DONATE) { SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_HAND)); SetWindowLongPtrW(h, DWLP_MSGRESULT, TRUE); return TRUE; }
        break;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_A_WEB:
            if (HIWORD(w) == STN_CLICKED) ShellExecuteW(h, L"open", L"https://knuds.net/knudepunktet/", NULL, NULL, SW_SHOWNORMAL);
            break;
        case IDC_A_DONATE:
            if (HIWORD(w) == STN_CLICKED) ShellExecuteW(h, L"open", L"https://paypal.me/knudkp", NULL, NULL, SW_SHOWNORMAL);
            break;
        case IDC_A_CHECK:
            SetDlgItemTextW(h, IDC_A_UPD, L"Søger efter opdateringer på knuds.net ...");
            update_check(2);
            break;
        case IDC_A_TECH: tech_show(h); break;
        case IDC_A_COPY: {
            wchar_t t[1200];
            about_info(t, 1200);
            if (OpenClipboard(h)) {
                EmptyClipboard();
                size_t b = (wcslen(t) + 1) * sizeof(wchar_t);
                HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, b);
                if (g) { memcpy(GlobalLock(g), t, b); GlobalUnlock(g); SetClipboardData(CF_UNICODETEXT, g); }
                CloseClipboard();
            }
            SetDlgItemTextW(h, IDC_A_UPD, L"Versions- og sikkerhedsoplysninger er kopieret.");
            break;
        }
        case IDOK:
        case IDCANCEL: EndDialog(h, 0); break;
        }
        return TRUE;
    case WM_DESTROY:
        KillTimer(h, 77);
        if (g_bdc) { DeleteDC(g_bdc); DeleteObject(g_bbm); g_bdc = NULL; g_bbm = NULL; g_bits = NULL; }
        g_about = NULL;
        DeleteObject(g_fTitle);
        DeleteObject(g_fSub);
        DeleteObject(g_fBold);
        DeleteObject(g_fLink);
        DeleteObject(g_fMono);
        break;
    }
    return FALSE;
}

void dlg_about(HWND owner)
{
    dlgbox(IDD_ABOUT, owner, about_proc, 0);
}
