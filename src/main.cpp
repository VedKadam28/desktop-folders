// Desktop Folders: click a folder on the desktop and it grows open in place.
// Copyright (c) 2026 Desktop Folders contributors. MIT License.
//
// One small native program. No timers or polling: it only wakes for clicks, drops and file changes.
#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION 0x0A000006
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <string>
#include <vector>
#include <memory>
#include <algorithm>
#include <cmath>
#include <cstdio>
using namespace Gdiplus;
typedef std::wstring S;

static const wchar_t *APP = L"DesktopFolders";
static const UINT WM_REFRESH = WM_APP + 1;
static HINSTANCE g_inst;
static HWND g_msg; // hidden window: file changes, Explorer restarts
static S g_root, g_ini, g_desktop, g_publicDesktop, g_exe;
static bool g_test = false, g_startup = true;
static UINT g_taskbarCreated;
static HWINEVENTHOOK g_hook;

struct Item {
    S path, name;
    std::shared_ptr<Bitmap> icon;
};
struct DeskFolder {
    S name;
    int x = 0, y = 0;
    int color = 0;
    HWND hwnd = 0;
    float dpi = 1;
    std::vector<Item> items;
    int hover = 0;
    bool dropping = false;
};
static std::vector<std::unique_ptr<DeskFolder>> g_folders;

struct Swatch {
    const wchar_t *name;
    BYTE r, g, b;
};
static const Swatch SW[] = {{L"Frost", 236, 240, 246}, {L"Graphite", 60, 64, 74},  {L"Green", 74, 170, 104},
                            {L"Blue", 72, 132, 222},   {L"Violet", 136, 104, 214}, {L"Coral", 232, 112, 92},
                            {L"Amber", 232, 170, 64}};
static const int NSW = sizeof(SW) / sizeof(SW[0]);

// ---------- small helpers ----------
static S join(const S &a, const S &b) { return a + L"\\" + b; }
static S leaf(const S &p) {
    size_t i = p.find_last_of(L'\\');
    return i == S::npos ? p : p.substr(i + 1);
}
static S parent(const S &p) {
    size_t i = p.find_last_of(L'\\');
    return i == S::npos ? S() : p.substr(0, i);
}
static bool same(const S &a, const S &b) { return lstrcmpiW(a.c_str(), b.c_str()) == 0; }
static S known(REFKNOWNFOLDERID id) {
    PWSTR p = 0;
    S r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, 0, &p)))
        r = p;
    CoTaskMemFree(p);
    return r;
}
static int iniInt(const S &sec, const wchar_t *k, int d) {
    return (int)GetPrivateProfileIntW(sec.c_str(), k, d, g_ini.c_str());
}
static void iniSet(const S &sec, const wchar_t *k, const S &v) {
    WritePrivateProfileStringW(sec.c_str(), k, v.c_str(), g_ini.c_str());
}
static S iniStr(const S &sec, const wchar_t *k) {
    std::vector<wchar_t> b(32000);
    GetPrivateProfileStringW(sec.c_str(), k, L"", b.data(), (DWORD)b.size(), g_ini.c_str());
    return b.data();
}
static float dpiAt(int x, int y) {
    POINT p = {x, y};
    HMONITOR m = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    UINT a = 96, b = 96;
    typedef HRESULT(WINAPI * F)(HMONITOR, int, UINT *, UINT *);
    static F f = (F)(void *)GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor");
    if (f)
        f(m, 0, &a, &b);
    return a / 96.0f;
}
static const wchar_t *face() {
    static const wchar_t *n = 0;
    if (!n) {
        FontFamily f(L"Segoe UI");
        n = f.IsAvailable() ? L"Segoe UI" : L"DejaVu Sans";
    }
    return n;
}
static RECT workArea(int x, int y) {
    POINT p = {x, y};
    MONITORINFO mi = {sizeof mi};
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcWork;
}
static void roundRect(GraphicsPath &p, RectF r, float d) {
    d = std::min(d, std::min(r.Width, r.Height));
    if (d < 1)
        d = 1;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
}
static void quality(Graphics &g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
}
static void savePng(Bitmap &b, const S &path) {
    CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    b.Save(path.c_str(), &png, 0);
}

// A 32-bit premultiplied surface that goes straight to a layered window.
struct Surface {
    HDC dc = 0;
    HBITMAP bmp = 0;
    HGDIOBJ old = 0;
    void *bits = 0;
    int w = 0, h = 0;
    void make(int W, int H) {
        if (W == w && H == h && dc) {
            memset(bits, 0, (size_t)w * h * 4);
            return;
        }
        drop();
        w = W;
        h = H;
        BITMAPINFO bi = {};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB};
        dc = CreateCompatibleDC(0);
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, 0, 0);
        old = SelectObject(dc, bmp);
    }
    void drop() {
        if (dc) {
            SelectObject(dc, old);
            DeleteObject(bmp);
            DeleteDC(dc);
        }
        dc = 0;
        w = h = 0;
    }
    Bitmap *view() { return new Bitmap(w, h, w * 4, PixelFormat32bppPARGB, (BYTE *)bits); }
    void show(HWND hw, int x, int y, BYTE a = 255) {
        POINT d = {x, y}, s = {0, 0};
        SIZE z = {w, h};
        BLENDFUNCTION f = {AC_SRC_OVER, 0, a, AC_SRC_ALPHA};
        GdiFlush();
        UpdateLayeredWindow(hw, 0, &d, &z, dc, &s, 0, &f, ULW_ALPHA);
    }
    ~Surface() { drop(); }
};

// ---------- shell: icons, moving files, shortcuts ----------
static std::shared_ptr<Bitmap> loadIcon(const S &path, int px) {
    std::shared_ptr<Bitmap> out;
    IShellItemImageFactory *f = 0;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), 0, IID_PPV_ARGS(&f)))) {
        HBITMAP h = 0;
        SIZE z = {px, px};
        if (SUCCEEDED(f->GetImage(z, SIIGBF_RESIZETOFIT, &h)) && h) {
            BITMAP b;
            GetObject(h, sizeof b, &b);
            int H = abs((int)b.bmHeight);
            std::vector<BYTE> px4((size_t)b.bmWidth * H * 4);
            BITMAPINFO bi = {};
            bi.bmiHeader = {sizeof(BITMAPINFOHEADER), b.bmWidth, -H, 1, 32, BI_RGB};
            HDC d = GetDC(0);
            GetDIBits(d, h, 0, H, px4.data(), &bi, DIB_RGB_COLORS);
            ReleaseDC(0, d);
            DeleteObject(h);
            bool alpha = false;
            for (size_t i = 3; i < px4.size() && !alpha; i += 4)
                alpha = px4[i] != 0;
            if (!alpha)
                for (size_t i = 3; i < px4.size(); i += 4)
                    px4[i] = 255;
            Bitmap src(b.bmWidth, H, b.bmWidth * 4, PixelFormat32bppPARGB, px4.data());
            out.reset(new Bitmap(b.bmWidth, H, PixelFormat32bppPARGB));
            Graphics g(out.get());
            g.SetCompositingMode(CompositingModeSourceCopy);
            g.DrawImage(&src, Rect(0, 0, b.bmWidth, H), 0, 0, b.bmWidth, H, UnitPixel);
        }
        f->Release();
    }
    if (!out) {
        SHFILEINFOW fi = {};
        SHGetFileInfoW(path.c_str(), 0, &fi, sizeof fi, SHGFI_ICON | SHGFI_LARGEICON);
        if (fi.hIcon) {
            Surface s;
            s.make(32, 32);
            DrawIconEx(s.dc, 0, 0, fi.hIcon, 32, 32, 0, 0, DI_NORMAL);
            GdiFlush();
            BYTE *p = (BYTE *)s.bits;
            bool a = false;
            for (int i = 3; i < 4096 && !a; i += 4)
                a = p[i] != 0;
            if (!a)
                for (int i = 0; i < 4096; i += 4)
                    if (p[i] | p[i + 1] | p[i + 2])
                        p[i + 3] = 255;
            std::unique_ptr<Bitmap> v(s.view());
            out.reset(new Bitmap(32, 32, PixelFormat32bppPARGB));
            Graphics g(out.get());
            g.DrawImage(v.get(), 0, 0, 32, 32);
            DestroyIcon(fi.hIcon);
        }
    }
    return out;
}
// Moves through the shell, so Undo works, name clashes are renamed and Windows asks if it needs permission.
static HRESULT g_lastHr = 0;
static bool moveItems(const std::vector<S> &files, const S &to) {
    IFileOperation *op = 0;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, 0, CLSCTX_ALL, IID_PPV_ARGS(&op))))
        return false;
    op->SetOperationFlags(FOF_ALLOWUNDO | FOF_RENAMEONCOLLISION | FOF_NOCONFIRMMKDIR | FOFX_SHOWELEVATIONPROMPT);
    IShellItem *dst = 0;
    bool ok = false;
    if (SUCCEEDED(SHCreateItemFromParsingName(to.c_str(), 0, IID_PPV_ARGS(&dst)))) {
        for (auto &f : files) {
            IShellItem *it = 0;
            if (SUCCEEDED(SHCreateItemFromParsingName(f.c_str(), 0, IID_PPV_ARGS(&it)))) {
                op->MoveItem(it, dst, 0, 0);
                it->Release();
            }
        }
        BOOL aborted = FALSE;
        HRESULT hr = op->PerformOperations();
        ok = SUCCEEDED(hr);
        g_lastHr = hr;
        if (hr == E_NOTIMPL) { // cut-down systems without the shell's file mover: move one by one, never overwriting
            ok = true;
            for (auto &f : files) {
                S n = leaf(f), out = join(to, n);
                for (int i = 2; PathFileExistsW(out.c_str()); i++)
                    out = join(to, L"(" + std::to_wstring(i) + L") " + n);
                ok = MoveFileExW(f.c_str(), out.c_str(), MOVEFILE_COPY_ALLOWED) && ok;
            }
            dst->Release();
            op->Release();
            return ok;
        }
        op->GetAnyOperationsAborted(&aborted);
        ok = ok && !aborted;
        dst->Release();
    }
    op->Release();
    return ok;
}
static void makeShortcut(const S &target, const S &folder) {
    IShellLinkW *l = 0;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, 0, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l))))
        return;
    l->SetPath(target.c_str());
    l->SetWorkingDirectory(parent(target).c_str());
    IPersistFile *p = 0;
    if (SUCCEEDED(l->QueryInterface(IID_PPV_ARGS(&p)))) {
        S base = leaf(target), out = join(folder, base + L".lnk");
        for (int i = 2; PathFileExistsW(out.c_str()); i++)
            out = join(folder, base + L" (" + std::to_wstring(i) + L").lnk");
        p->Save(out.c_str(), TRUE);
        p->Release();
    }
    l->Release();
}
// Things from the desktop move in. Things from anywhere else get a shortcut, so their originals stay put.
static void addFiles(DeskFolder *f, const std::vector<S> &files) {
    S dir = join(g_root, f->name);
    std::vector<S> mv;
    for (auto &p : files) {
        S up = parent(p);
        if (same(up, dir))
            continue;
        S ext = PathFindExtensionW(p.c_str());
        bool link = same(ext, L".lnk") || same(ext, L".url");
        if (same(up, g_desktop) || same(up, g_publicDesktop) ||
            (up.size() > g_root.size() && same(up.substr(0, g_root.size()), g_root)))
            mv.push_back(p);
        else if (link) {
            S out = join(dir, leaf(p));
            CopyFileW(p.c_str(), out.c_str(), TRUE);
        } else
            makeShortcut(p, dir);
    }
    if (!mv.empty())
        moveItems(mv, dir);
}
static void scan(DeskFolder *f) {
    f->items.clear();
    S dir = join(g_root, f->name);
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW(join(dir, L"*").c_str(), &d);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            S n = d.cFileName;
            if (n == L"." || n == L".." || (d.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN))
                continue;
            Item it;
            it.path = join(dir, n);
            it.name = n;
            S ext = PathFindExtensionW(n.c_str());
            if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                (same(ext, L".lnk") || same(ext, L".url") || same(ext, L".exe")))
                it.name = n.substr(0, n.size() - ext.size());
            f->items.push_back(it);
        } while (FindNextFileW(h, &d));
        FindClose(h);
    }
    S order = iniStr(f->name, L"order");
    auto rank = [&](const Item &i) {
        size_t p = (L"|" + order + L"|").find(L"|" + leaf(i.path) + L"|");
        return p == S::npos ? (size_t)1000000 : p;
    };
    std::sort(f->items.begin(), f->items.end(), [&](const Item &a, const Item &b) {
        size_t x = rank(a), y = rank(b);
        return x != y ? x < y : StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
    });
    int px = (int)(56 * f->dpi + 0.5f);
    for (auto &i : f->items)
        i.icon = loadIcon(i.path, px);
}
static void saveOrder(DeskFolder *f) {
    S o;
    for (auto &i : f->items)
        o += (o.empty() ? L"" : L"|") + leaf(i.path);
    iniSet(f->name, L"order", o);
}

// ---------- the tile on the desktop ----------
static const int TW = 100, TH = 112, TI = 68;
static void paintTile(DeskFolder *f, Bitmap *target) {
    Graphics g(target);
    quality(g);
    float k = f->dpi;
    g.ScaleTransform(k, k);
    const Swatch &c = SW[f->color];
    float grow = f->dropping ? 5.f : f->hover ? 1.5f : 0.f;
    RectF r((TW - TI) / 2.f - grow, 6 - grow / 2, TI + 2 * grow, TI + 2 * grow);
    for (int i = 4; i > 0; i--) {
        GraphicsPath s;
        roundRect(s, RectF(r.X - i, r.Y - i + 2, r.Width + 2 * i, r.Height + 2 * i), 34 + i * 2.f);
        SolidBrush b(Color(9, 0, 0, 0));
        g.FillPath(&b, &s);
    }
    GraphicsPath p;
    roundRect(p, r, 34);
    BYTE a = f->color == 0 ? 120 : 205;
    LinearGradientBrush fill(PointF(0, r.Y - 1), PointF(0, r.GetBottom() + 1),
                             Color((BYTE)std::min(255, a + 28), (BYTE)std::min(255, c.r + 18),
                                   (BYTE)std::min(255, c.g + 18), (BYTE)std::min(255, c.b + 18)),
                             Color(a, c.r, c.g, c.b));
    g.FillPath(&fill, &p);
    Pen rim(Color(90, 255, 255, 255), 1);
    g.DrawPath(&rim, &p);
    float cell = (r.Width - 14) / 3, ic = cell - 3.5f;
    for (int i = 0; i < 9 && i < (int)f->items.size(); i++)
        if (f->items[i].icon) {
            float x = r.X + 7 + (i % 3) * cell + 1.75f, y = r.Y + 7 + (i / 3) * cell + 1.75f;
            g.DrawImage(f->items[i].icon.get(), RectF(x, y, ic, ic));
        }
    FontFamily ff(face());
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    // Label: a soft dark halo first, so white text stays readable on any wallpaper
    Font label(&ff, 12.5f, FontStyleRegular, UnitPixel);
    SolidBrush halo(Color(60, 0, 0, 0)), white(Color(255, 255, 255, 255));
    for (int dy = -1; dy <= 2; dy++)
        for (int dx = -1; dx <= 1; dx++)
            g.DrawString(f->name.c_str(), -1, &label, RectF(2.f + dx, 80.f + dy, TW - 4, 22), &sf, &halo);
    g.DrawString(f->name.c_str(), -1, &label, RectF(2, 80, TW - 4, 22), &sf, &white);
}
static void drawTile(DeskFolder *f) {
    Surface s;
    s.make((int)(TW * f->dpi), (int)(TH * f->dpi));
    {
        std::unique_ptr<Bitmap> v(s.view());
        paintTile(f, v.get());
    }
    s.show(f->hwnd, f->x, f->y);
}
static void savePos(DeskFolder *f) {
    iniSet(f->name, L"x", std::to_wstring(f->x));
    iniSet(f->name, L"y", std::to_wstring(f->y));
    iniSet(f->name, L"color", std::to_wstring(f->color));
}

// ---------- the panel that grows out of a tile ----------
struct Panel {
    HWND hwnd = 0;
    DeskFolder *f = 0;
    float k = 1;
    int x = 0, y = 0, w = 0, h = 0, cols = 4, rows = 1, scroll = 0, hover = -1, press = -1, dropAt = -1;
    POINT pressPt = {};
    bool open = false, busy = false, editing = false, internal = false;
    S edit;
    Surface surf;
    std::unique_ptr<Bitmap> blur, content;
    static const int CW = 96, CH = 98, PAD = 20, HEAD = 56;
    static const int MARGIN = 14;
    int total() { return ((int)f->items.size() + cols - 1) / cols; }
    int visible() { return std::min(4, std::max(1, total())); }
    void layout() {
        cols = std::max(3, std::min(4, (int)f->items.size()));
        rows = visible();
        scroll = std::max(0, std::min(scroll, std::max(0, total() - rows)));
        w = (int)((cols * CW + 2 * PAD) * k);
        h = (int)((rows * CH + HEAD + PAD - 4) * k);
        RECT a = workArea(f->x, f->y);
        int cx = f->x + (int)(TW * f->dpi / 2), cy = f->y + (int)(40 * f->dpi), m = (int)(MARGIN * k);
        x = std::max((int)a.left + m, std::min(cx - w / 2, (int)a.right - w - m));
        y = std::max((int)a.top + m, std::min(cy - h / 2, (int)a.bottom - h - m));
    }
    // What is behind the panel, shrunk and stretched back: a cheap frosted glass
    void grab() {
        int sw = std::max(4, w / 14), sh = std::max(4, h / 14);
        HDC sc = GetDC(0);
        Surface a;
        a.make(sw * 4, sh * 4);
        SetStretchBltMode(a.dc, HALFTONE);
        StretchBlt(a.dc, 0, 0, sw * 4, sh * 4, sc, x, y, w, h, SRCCOPY);
        ReleaseDC(0, sc);
        GdiFlush();
        BYTE *b = (BYTE *)a.bits;
        for (int i = 3; i < a.w * a.h * 4; i += 4)
            b[i] = 255;
        std::unique_ptr<Bitmap> v(a.view());
        Bitmap small(sw, sh, PixelFormat32bppPARGB);
        ImageAttributes wrap;
        wrap.SetWrapMode(WrapModeTileFlipXY);
        {
            Graphics g(&small);
            g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
            g.DrawImage(v.get(), Rect(0, 0, sw, sh), 0, 0, a.w, a.h, UnitPixel, &wrap);
        }
        blur.reset(new Bitmap(w, h, PixelFormat32bppPARGB));
        Graphics g(blur.get());
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.DrawImage(&small, Rect(0, 0, w, h), 0, 0, sw, sh, UnitPixel, &wrap);
    }
    RectF cellRect(int i) {
        int v = i - scroll * cols;
        return RectF((float)(PAD + (v % cols) * CW), (float)(HEAD + (v / cols) * CH), (float)CW, (float)CH);
    }
    bool light() { return f->color == 0; }
    void renderContent() {
        content.reset(new Bitmap(w, h, PixelFormat32bppPARGB));
        Graphics g(content.get());
        quality(g);
        g.ScaleTransform(k, k);
        FontFamily ff(face()), fs(L"Segoe UI Semibold");
        FontFamily *head = fs.IsAvailable() ? &fs : &ff;
        Color ink = light() ? Color(255, 28, 32, 40) : Color(255, 255, 255, 255);
        SolidBrush text(ink), dim(Color(150, ink.GetR(), ink.GetG(), ink.GetB()));
        StringFormat c;
        c.SetAlignment(StringAlignmentCenter);
        c.SetTrimming(StringTrimmingEllipsisCharacter);
        c.SetFormatFlags(StringFormatFlagsNoWrap);
        float W = w / k, H = h / k;
        Font title(head, 19, FontStyleRegular, UnitPixel);
        S t = editing ? edit + L"|" : f->name;
        if (editing) {
            GraphicsPath p;
            roundRect(p, RectF(PAD, 13, W - 2 * PAD, 34), 16);
            SolidBrush b(Color(46, ink.GetR(), ink.GetG(), ink.GetB()));
            g.FillPath(&b, &p);
        }
        g.DrawString(t.c_str(), -1, &title, RectF(PAD, 17, W - 2 * PAD, 28), &c, &text);
        Font lab(&ff, 12, FontStyleRegular, UnitPixel);
        int first = scroll * cols, last = std::min((int)f->items.size(), first + rows * cols);
        if (f->items.empty())
            g.DrawString(L"Drag icons here", -1, &lab, RectF(PAD, HEAD + 34, W - 2 * PAD, 24), &c, &dim);
        for (int i = first; i < last; i++) {
            RectF r = cellRect(i);
            if (i == hover || i == dropAt) {
                GraphicsPath p;
                roundRect(p, RectF(r.X + 4, r.Y + 1, r.Width - 8, r.Height - 6), 22);
                SolidBrush b(Color(i == press ? 70 : 42, ink.GetR(), ink.GetG(), ink.GetB()));
                g.FillPath(&b, &p);
            }
            if (f->items[i].icon) {
                Bitmap *b = f->items[i].icon.get();
                float bw = (float)b->GetWidth(), bh = (float)b->GetHeight(), s = 54 / std::max(bw, bh);
                g.DrawImage(b, RectF(r.X + (CW - bw * s) / 2, r.Y + 8 + (54 - bh * s) / 2, bw * s, bh * s));
            }
            g.DrawString(f->items[i].name.c_str(), -1, &lab, RectF(r.X + 5, r.Y + 68, CW - 10, 18), &c, &text);
        }
        if (total() > rows) {
            float n = (float)total(), tr = rows * CH - 16.f, len = tr * rows / n;
            GraphicsPath p;
            roundRect(p, RectF(W - 10, HEAD + 8 + tr * scroll / n, 4, len), 4);
            g.FillPath(&dim, &p);
        }
    }
    // t: 0 is the tile, 1 is the open panel
    void frame(float t, float fade) {
        int m = (int)(MARGIN * k);
        surf.make(w + 2 * m, h + 2 * m);
        std::unique_ptr<Bitmap> v(surf.view());
        Graphics g(v.get());
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetInterpolationMode(InterpolationModeBilinear);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        float ts = TI * f->dpi, tx = f->x + (TW - TI) / 2.f * f->dpi - x + m, ty = f->y + 6 * f->dpi - y + m;
        auto mix = [&](float a, float b) { return a + (b - a) * t; };
        RectF r(mix(tx, (float)m), mix(ty, (float)m), mix(ts, (float)w), mix(ts, (float)h));
        float d = mix(34 * f->dpi, 52 * k);
        if (t > 0.6f)
            for (int i = 4; i > 0; i--) {
                GraphicsPath s;
                float e = i * 2.4f * k;
                roundRect(s, RectF(r.X - e, r.Y - e + 2 * k, r.Width + 2 * e, r.Height + 2 * e), d + 2 * e);
                SolidBrush b(Color((BYTE)(12 * (t - .6f) / .4f * std::min(1.f, fade)), 0, 0, 0));
                g.FillPath(&b, &s);
            }
        GraphicsPath p;
        roundRect(p, r, d);
        const Swatch &c = SW[f->color];
        BYTE al = (BYTE)(255 * std::min(1.f, fade));
        if (blur) {
            TextureBrush tb(blur.get(), WrapModeTileFlipXY);
            tb.TranslateTransform((float)m, (float)m);
            if (al > 250)
                g.FillPath(&tb, &p);
        }
        SolidBrush tint(Color((BYTE)((light() ? 168 : 196) * std::min(1.f, fade)), c.r, c.g, c.b));
        g.FillPath(&tint, &p);
        Pen rim(Color((BYTE)(80 * std::min(1.f, fade)), 255, 255, 255), k);
        g.DrawPath(&rim, &p);
        float show = std::max(0.f, std::min(1.f, (t - 0.25f) / 0.6f)) * std::min(1.f, fade);
        if (content && show > 0) {
            if (t == 1 && show >= 1)
                g.DrawImage(content.get(), m, m, w, h);
            else {
                ColorMatrix cm = {
                    {{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, show, 0}, {0, 0, 0, 0, 1}}};
                ImageAttributes ia;
                ia.SetColorMatrix(&cm);
                g.DrawImage(content.get(), r, 0, 0, (float)w, (float)h, UnitPixel, &ia);
            }
        }
        surf.show(hwnd, x - m, y - m);
    }
    void animate(bool in) {
        LARGE_INTEGER q, s, n;
        QueryPerformanceFrequency(&q);
        QueryPerformanceCounter(&s);
        const float D = in ? 0.30f : 0.20f;
        for (;;) {
            QueryPerformanceCounter(&n);
            float u = (float)(n.QuadPart - s.QuadPart) / q.QuadPart / D;
            if (u >= 1)
                break;
            float e;
            if (in) {
                float b = 1.15f, z = u - 1;
                e = 1 + (b + 1) * z * z * z + b * z * z;
            } else
                e = (1 - u) * (1 - u) * (1 - u);
            frame(in ? std::min(e, 1.03f) : e, in ? 1.f : std::min(1.f, (1 - u) * 2.5f));
            if (FAILED(DwmFlush()))
                Sleep(8);
        }
        if (in)
            frame(1, 1);
    }
    void repaint() {
        if (open) {
            renderContent();
            frame(1, 1);
        }
    }
    void show(DeskFolder *F) {
        if (busy)
            return;
        if (open)
            hide();
        busy = true;
        f = F;
        k = f->dpi;
        scroll = 0;
        hover = press = dropAt = -1;
        editing = false;
        scan(f);
        layout();
        ShowWindow(f->hwnd, SW_HIDE);
        DwmFlush();
        DwmFlush();
        grab();
        renderContent();
        frame(0, 1);
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetForegroundWindow(hwnd);
        animate(true);
        open = true;
        busy = false;
        hook = SetWindowsHookExW(WH_MOUSE_LL, outside, g_inst, 0);
    }
    void hide() {
        if (!open || busy)
            return;
        busy = true;
        if (hook)
            UnhookWindowsHookEx(hook);
        hook = 0;
        if (editing)
            commit();
        open = false;
        animate(false);
        drawTile(f);
        ShowWindow(f->hwnd, SW_SHOWNOACTIVATE);
        ShowWindow(hwnd, SW_HIDE);
        blur.reset();
        content.reset();
        surf.drop();
        busy = false;
        f = 0;
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1); // hand memory back while idle
    }
    // Only while a folder is open: a click anywhere else closes it
    HHOOK hook = 0;
    static LRESULT CALLBACK outside(int n, WPARAM w, LPARAM l);
    void relayout() {
        if (!open)
            return;
        scan(f);
        int ow = w, oh = h, ox = x, oy = y;
        layout();
        if (w != ow || h != oh || x != ox || y != oy) {
            ShowWindow(hwnd, SW_HIDE);
            DwmFlush();
            grab();
            renderContent();
            frame(1, 1);
            ShowWindow(hwnd, SW_SHOWNA);
        } else
            repaint();
    }
    void commit();
    int hit(POINT c, bool *title = 0) {
        float X = (c.x - MARGIN * k) / k, Y = (c.y - MARGIN * k) / k;
        if (title)
            *title = Y > 8 && Y < HEAD - 6 && X > PAD && X < w / k - PAD;
        if (X < PAD || Y < HEAD || X >= PAD + cols * CW || Y >= HEAD + rows * CH)
            return -1;
        int i = ((int)(Y - HEAD) / CH + scroll) * cols + (int)(X - PAD) / CW;
        return i < (int)f->items.size() ? i : -1;
    }
};
static Panel g_panel;
LRESULT CALLBACK Panel::outside(int n, WPARAM w, LPARAM l) {
    if (n == HC_ACTION && (w == WM_LBUTTONDOWN || w == WM_RBUTTONDOWN) && g_panel.open && !g_panel.internal &&
        !g_panel.busy) {
        POINT p = ((MSLLHOOKSTRUCT *)l)->pt;
        Panel &P = g_panel;
        if (p.x < P.x || p.y < P.y || p.x >= P.x + P.w || p.y >= P.y + P.h)
            PostMessageW(g_msg, WM_APP + 2, 0, 0);
    }
    return CallNextHookEx(0, n, w, l);
}

// ---------- drag and drop ----------
static std::vector<S> dropList(IDataObject *o) {
    std::vector<S> v;
    FORMATETC fe = {CF_HDROP, 0, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM m = {};
    if (SUCCEEDED(o->GetData(&fe, &m))) {
        HDROP h = (HDROP)m.hGlobal;
        UINT n = DragQueryFileW(h, 0xFFFFFFFF, 0, 0);
        for (UINT i = 0; i < n; i++) {
            std::vector<wchar_t> b(DragQueryFileW(h, i, 0, 0) + 1);
            DragQueryFileW(h, i, b.data(), (UINT)b.size());
            v.push_back(b.data());
        }
        ReleaseStgMedium(&m);
    }
    return v;
}
struct Target : IDropTarget {
    LONG n = 1;
    HWND hw;
    DeskFolder *f;
    bool ok = false;
    Target(HWND h, DeskFolder *F) : hw(h), f(F) {}
    STDMETHODIMP QueryInterface(REFIID i, void **p) override {
        if (i == IID_IUnknown || i == IID_IDropTarget) {
            *p = this;
            AddRef();
            return S_OK;
        }
        *p = 0;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++n; }
    STDMETHODIMP_(ULONG) Release() override {
        LONG r = --n;
        if (!r)
            delete this;
        return r;
    }
    virtual ~Target() {}
    DeskFolder *target() { return f ? f : g_panel.f; }
    void glow(bool on) {
        if (f) {
            if (f->dropping != on) {
                f->dropping = on;
                drawTile(f);
            }
        } else if (!on && g_panel.dropAt != -1) {
            g_panel.dropAt = -1;
            g_panel.repaint();
        }
    }
    STDMETHODIMP DragEnter(IDataObject *o, DWORD, POINTL, DWORD *e) override {
        ok = !dropList(o).empty();
        *e = ok ? (*e & DROPEFFECT_MOVE   ? DROPEFFECT_MOVE
                   : *e & DROPEFFECT_LINK ? DROPEFFECT_LINK
                                          : DROPEFFECT_COPY)
                : DROPEFFECT_NONE;
        glow(ok);
        return S_OK;
    }
    STDMETHODIMP DragOver(DWORD, POINTL p, DWORD *e) override {
        *e = ok ? (*e & DROPEFFECT_MOVE   ? DROPEFFECT_MOVE
                   : *e & DROPEFFECT_LINK ? DROPEFFECT_LINK
                                          : DROPEFFECT_COPY)
                : DROPEFFECT_NONE;
        if (!f && g_panel.open && g_panel.internal) {
            POINT c = {p.x, p.y};
            ScreenToClient(hw, &c);
            int h = g_panel.hit(c);
            if (h != g_panel.dropAt) {
                g_panel.dropAt = h;
                g_panel.repaint();
            }
        }
        return S_OK;
    }
    STDMETHODIMP DragLeave() override {
        glow(false);
        return S_OK;
    }
    STDMETHODIMP Drop(IDataObject *o, DWORD, POINTL p, DWORD *e) override;
};
STDMETHODIMP Target::Drop(IDataObject *o, DWORD, POINTL p, DWORD *e) {
    DeskFolder *t = target();
    auto files = dropList(o);
    *e = DROPEFFECT_NONE; // we do the move ourselves, so the source must not delete anything
    if (!f && g_panel.internal && g_panel.press >= 0 && t) { // dragged within the open folder: reorder
        POINT c = {p.x, p.y};
        ScreenToClient(hw, &c);
        int to = g_panel.hit(c), from = g_panel.press;
        if (to < 0)
            to = (int)t->items.size() - 1;
        if (from < (int)t->items.size() && to != from) {
            Item it = t->items[from];
            t->items.erase(t->items.begin() + from);
            t->items.insert(t->items.begin() + to, it);
            saveOrder(t);
        }
        g_panel.dropAt = -1;
        g_panel.repaint();
        return S_OK;
    }
    if (t) {
        addFiles(t, files);
        scan(t);
    }
    glow(false);
    if (f)
        drawTile(f);
    else
        g_panel.relayout();
    return S_OK;
}
struct Source : IDropSource {
    LONG n = 1;
    STDMETHODIMP QueryInterface(REFIID i, void **p) override {
        if (i == IID_IUnknown || i == IID_IDropSource) {
            *p = this;
            AddRef();
            return S_OK;
        }
        *p = 0;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++n; }
    STDMETHODIMP_(ULONG) Release() override {
        LONG r = --n;
        if (!r)
            delete this;
        return r;
    }
    virtual ~Source() {}
    STDMETHODIMP QueryContinueDrag(BOOL esc, DWORD keys) override {
        return esc ? DRAGDROP_S_CANCEL : keys & MK_LBUTTON ? S_OK : DRAGDROP_S_DROP;
    }
    STDMETHODIMP GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
};
static void dragOut(const S &path) {
    PIDLIST_ABSOLUTE id = 0;
    if (FAILED(SHParseDisplayName(path.c_str(), 0, &id, 0, 0)))
        return;
    IShellFolder *sf = 0;
    PCUITEMID_CHILD child = 0;
    IDataObject *o = 0;
    if (SUCCEEDED(SHBindToParent(id, IID_PPV_ARGS(&sf), &child))) {
        if (SUCCEEDED(sf->GetUIObjectOf(0, 1, &child, IID_IDataObject, 0, (void **)&o))) {
            DWORD e = 0;
            Source *s = new Source;
            DoDragDrop(o, s, DROPEFFECT_MOVE | DROPEFFECT_COPY | DROPEFFECT_LINK, &e);
            s->Release();
            o->Release();
        }
        sf->Release();
    }
    CoTaskMemFree(id);
}

// ---------- folders ----------
static LRESULT CALLBACK tileProc(HWND, UINT, WPARAM, LPARAM);
static void toDesktopLayer(HWND h) {
    SetWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}
static void createTile(DeskFolder *f) {
    f->hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"DFTile", f->name.c_str(), WS_POPUP,
                              f->x, f->y, 10, 10, 0, 0, g_inst, f);
    drawTile(f);
    ShowWindow(f->hwnd, SW_SHOWNOACTIVATE);
    toDesktopLayer(f->hwnd);
    Target *d = new Target(f->hwnd, f);
    RegisterDragDrop(f->hwnd, d);
    d->Release();
}
static DeskFolder *loadFolder(const S &name) {
    auto f = std::make_unique<DeskFolder>();
    f->name = name;
    RECT a = workArea(0, 0);
    float k = dpiAt(a.left, a.top);
    int n = (int)g_folders.size();
    f->x = iniInt(name, L"x", a.right - (int)((TW + 24) * k));
    f->y = iniInt(name, L"y", a.top + (int)((24 + (n % 6) * (TH + 10)) * k));
    f->color = std::max(0, std::min(NSW - 1, iniInt(name, L"color", 0)));
    POINT p = {f->x + 40, f->y + 40};
    if (!MonitorFromPoint(p, MONITOR_DEFAULTTONULL)) {
        f->x = a.right - (int)((TW + 24) * k);
        f->y = a.top + (int)(24 * k);
    } // its monitor was unplugged
    f->dpi = dpiAt(f->x, f->y);
    scan(f.get());
    createTile(f.get());
    savePos(f.get());
    g_folders.push_back(std::move(f));
    return g_folders.back().get();
}
static S freeName(S base) {
    S n = base;
    for (int i = 2; PathFileExistsW(join(g_root, n).c_str()); i++)
        n = base + L" " + std::to_wstring(i);
    return n;
}
static bool renameFolder(DeskFolder *f, S n) {
    S clean;
    for (wchar_t c : n)
        if (c >= 32 && !wcschr(L"\\/:*?\"<>|[]", c))
            clean += c;
    while (!clean.empty() && (clean.back() == L' ' || clean.back() == L'.'))
        clean.pop_back();
    while (!clean.empty() && clean[0] == L' ')
        clean.erase(0, 1);
    if (clean.empty() || clean == f->name)
        return false;
    S to = join(g_root, clean);
    if (!same(clean, f->name) && PathFileExistsW(to.c_str())) {
        clean = freeName(clean);
        to = join(g_root, clean);
    }
    if (!MoveFileW(join(g_root, f->name).c_str(), to.c_str()))
        return false;
    S order = iniStr(f->name, L"order");
    WritePrivateProfileStringW(f->name.c_str(), 0, 0, g_ini.c_str());
    f->name = clean;
    savePos(f);
    iniSet(clean, L"order", order);
    scan(f);
    return true;
}
void Panel::commit() {
    editing = false;
    renameFolder(f, edit);
}
static void setStartup(bool on) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, 0, 0, KEY_SET_VALUE,
                        0, &k, 0))
        return;
    S v = L"\"" + g_exe + L"\"";
    if (on)
        RegSetValueExW(k, APP, 0, REG_SZ, (const BYTE *)v.c_str(), (DWORD)((v.size() + 1) * 2));
    else
        RegDeleteValueW(k, APP);
    RegCloseKey(k);
    g_startup = on;
    iniSet(L"*app", L"startup", on ? L"1" : L"0");
}
static void
dissolve(DeskFolder *f) { // everything goes back to the desktop first; the folder is only removed once it is empty
    std::vector<S> v;
    for (auto &i : f->items)
        v.push_back(i.path);
    S dir = join(g_root, f->name);
    if (!v.empty() && !moveItems(v, g_desktop)) {
        scan(f);
        drawTile(f);
        return;
    }
    if (!RemoveDirectoryW(dir.c_str())) {
        scan(f);
        drawTile(f);
        if (!f->items.empty())
            return;
    }
    WritePrivateProfileStringW(f->name.c_str(), 0, 0, g_ini.c_str());
    RevokeDragDrop(f->hwnd);
    DestroyWindow(f->hwnd);
    g_folders.erase(std::remove_if(g_folders.begin(), g_folders.end(), [&](auto &p) { return p.get() == f; }),
                    g_folders.end());
}
static void startEdit() {
    g_panel.editing = true;
    g_panel.edit = g_panel.f->name;
    g_panel.repaint();
}
static void tileMenu(DeskFolder *f) {
    HMENU m = CreatePopupMenu(), c = CreatePopupMenu();
    for (int i = 0; i < NSW; i++)
        AppendMenuW(c, MF_STRING | (i == f->color ? MF_CHECKED : 0), 100 + i, SW[i].name);
    AppendMenuW(m, MF_STRING, 1, L"Open");
    AppendMenuW(m, MF_STRING, 2, L"Rename");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)c, L"Color");
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING, 3, L"New folder");
    AppendMenuW(m, MF_STRING, 4, L"Remove folder (icons go back to the desktop)");
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING | (g_startup ? MF_CHECKED : 0), 5, L"Start with Windows");
    AppendMenuW(m, MF_STRING, 6, L"Quit Desktop Folders");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(g_msg);
    int r = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, g_msg, 0);
    PostMessageW(g_msg, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (r == 1)
        g_panel.show(f);
    else if (r == 2) {
        g_panel.show(f);
        startEdit();
    } else if (r == 4)
        dissolve(f);
    else if (r == 5)
        setStartup(!g_startup);
    else if (r == 6)
        PostQuitMessage(0);
    else if (r == 3) {
        S n = freeName(L"New folder");
        CreateDirectoryW(join(g_root, n).c_str(), 0);
        iniSet(n, L"x", std::to_wstring(f->x));
        RECT a = workArea(f->x, f->y);
        int step = (int)((TH + 10) * f->dpi), y = f->y + step;
        if (y + step > a.bottom) {
            y = f->y;
            iniSet(n, L"x", std::to_wstring(f->x - (int)((TW + 10) * f->dpi)));
        }
        iniSet(n, L"y", std::to_wstring(y));
        DeskFolder *nf = loadFolder(n);
        g_panel.show(nf);
        startEdit();
    } else if (r >= 100) {
        f->color = r - 100;
        savePos(f);
        drawTile(f);
    }
}

// ---------- windows ----------
static LRESULT CALLBACK tileProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE)
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)l)->lpCreateParams);
    DeskFolder *f = (DeskFolder *)GetWindowLongPtrW(h, GWLP_USERDATA);
    static POINT down;
    static int ox, oy;
    static bool moved;
    switch (m) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
        GetCursorPos(&down);
        ox = f->x;
        oy = f->y;
        moved = false;
        SetCapture(h);
        return 0;
    case WM_MOUSEMOVE:
        if (!f->hover) {
            f->hover = 1;
            drawTile(f);
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0};
            TrackMouseEvent(&t);
        }
        if (GetCapture() == h) {
            POINT p;
            GetCursorPos(&p);
            if (!moved && (abs(p.x - down.x) > 5 || abs(p.y - down.y) > 5))
                moved = true;
            if (moved) {
                f->x = ox + p.x - down.x;
                f->y = oy + p.y - down.y;
                SetWindowPos(h, 0, f->x, f->y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        f->hover = 0;
        drawTile(f);
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == h) {
            ReleaseCapture();
            if (moved) {
                float d = dpiAt(f->x + 40, f->y + 40);
                if (d != f->dpi) {
                    f->dpi = d;
                    scan(f);
                }
                savePos(f);
                drawTile(f);
            } else {
                f->hover = 0;
                g_panel.show(f);
            }
        }
        return 0;
    case WM_RBUTTONUP:
        tileMenu(f);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static LRESULT CALLBACK panelProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    Panel &P = g_panel;
    POINT c = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    if (!P.open || !P.f)
        return DefWindowProcW(h, m, w, l);
    switch (m) {
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE && !P.internal && !P.busy)
            P.hide();
        return 0;
    case WM_MOUSEMOVE: {
        if (P.press >= 0 && (w & MK_LBUTTON) && (abs(c.x - P.pressPt.x) > 6 || abs(c.y - P.pressPt.y) > 6)) {
            P.internal = true;
            ReleaseCapture();
            S path = P.f->items[P.press].path;
            dragOut(path);
            P.internal = false;
            P.press = -1;
            P.hover = -1;
            P.dropAt = -1;
            if (P.open) {
                P.relayout();
                if (GetForegroundWindow() != h)
                    P.hide();
            }
            return 0;
        }
        int i = P.hit(c);
        if (i != P.hover) {
            P.hover = i;
            P.repaint();
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0};
            TrackMouseEvent(&t);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (P.hover != -1) {
            P.hover = -1;
            P.repaint();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        bool t;
        int i = P.hit(c, &t);
        if (P.editing && !t) {
            P.commit();
            P.repaint();
        } else if (t && !P.editing)
            startEdit();
        P.press = i;
        P.pressPt = c;
        if (i >= 0)
            P.repaint();
        return 0;
    }
    case WM_LBUTTONUP: {
        int i = P.hit(c);
        if (i >= 0 && i == P.press) {
            S p = P.f->items[i].path;
            P.press = -1;
            P.hide();
            SHELLEXECUTEINFOW e = {sizeof e};
            e.lpFile = p.c_str();
            e.nShow = SW_SHOWNORMAL;
            e.fMask = SEE_MASK_ASYNCOK;
            ShellExecuteExW(&e);
        } else
            P.press = -1;
        return 0;
    }
    case WM_RBUTTONUP: {
        int i = P.hit(c);
        if (i < 0)
            return 0;
        S p = P.f->items[i].path;
        HMENU n = CreatePopupMenu();
        AppendMenuW(n, MF_STRING, 1, L"Open");
        AppendMenuW(n, MF_STRING, 2, L"Move back to the desktop");
        AppendMenuW(n, MF_STRING, 3, L"Show in File Explorer");
        POINT q;
        GetCursorPos(&q);
        P.internal = true;
        int r = TrackPopupMenu(n, TPM_RETURNCMD, q.x, q.y, 0, h, 0);
        DestroyMenu(n);
        if (r == 2) {
            moveItems({p}, g_desktop);
            P.relayout();
        }
        P.internal = false;
        if (r == 1) {
            P.hide();
            ShellExecuteW(0, 0, p.c_str(), 0, 0, SW_SHOWNORMAL);
        }
        if (r == 3) {
            P.hide();
            PIDLIST_ABSOLUTE id = 0;
            if (SUCCEEDED(SHParseDisplayName(p.c_str(), 0, &id, 0, 0))) {
                SHOpenFolderAndSelectItems(id, 0, 0, 0);
                CoTaskMemFree(id);
            }
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int s = std::max(0, std::min(P.scroll - GET_WHEEL_DELTA_WPARAM(w) / 120, std::max(0, P.total() - P.rows)));
        if (s != P.scroll) {
            P.scroll = s;
            P.hover = -1;
            P.repaint();
        }
        return 0;
    }
    case WM_CHAR:
        if (P.editing) {
            if (w == 8) {
                if (!P.edit.empty())
                    P.edit.pop_back();
            } else if (w >= 32 && P.edit.size() < 40)
                P.edit += (wchar_t)w;
            P.repaint();
        }
        return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE) {
            if (P.editing) {
                P.editing = false;
                P.repaint();
            } else
                P.hide();
        } else if (w == VK_RETURN && P.editing) {
            P.commit();
            P.repaint();
        } else if (w == VK_F2)
            startEdit();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
// "Show desktop" (Win+D) lifts the desktop over everything, tiles included. Lift them with it, and put them back after.
static void CALLBACK onForeground(HWINEVENTHOOK, DWORD, HWND fg, LONG, LONG, DWORD, DWORD) {
    static bool lifted = false;
    wchar_t cls[32] = {};
    GetClassNameW(fg, cls, 32);
    bool desk = !lstrcmpW(cls, L"WorkerW") || !lstrcmpW(cls, L"Progman");
    if (fg == g_panel.hwnd)
        return;
    if (desk && !g_folders.empty()) {
        bool above = false;
        for (HWND q = GetTopWindow(0); q; q = GetWindow(q, GW_HWNDNEXT)) {
            if (q == fg) {
                above = true;
                break;
            }
            if (q == g_folders[0]->hwnd)
                break;
        }
        if (above) {
            lifted = true;
            for (auto &f : g_folders)
                SetWindowPos(f->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    } else if (lifted) {
        lifted = false;
        for (auto &f : g_folders) {
            SetWindowPos(f->hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            toDesktopLayer(f->hwnd);
        }
    }
}
static LRESULT CALLBACK msgProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_APP + 3) {
        if (!g_folders.empty() && !g_panel.open)
            g_panel.show(g_folders[0].get());
        return 0;
    } // started again: show that it is running
    if (m == WM_APP + 2) {
        g_panel.hide();
        return 0;
    }
    if (m == WM_REFRESH) {
        KillTimer(h, 1);
        SetTimer(h, 1, 250, 0);
        return 0;
    } // one short, one-off wait to group a burst of file changes
    if (m == WM_TIMER) {
        KillTimer(h, 1);
        for (auto &f : g_folders) {
            if (g_panel.open && g_panel.f == f.get()) {
                if (!g_panel.internal && !g_panel.editing)
                    g_panel.relayout();
            } else {
                scan(f.get());
                drawTile(f.get());
            }
        }
        return 0;
    }
    if (m == g_taskbarCreated || m == WM_DISPLAYCHANGE) {
        for (auto &f : g_folders) {
            RECT v = {GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN), 0, 0};
            (void)v;
            float d = dpiAt(f->x + 40, f->y + 40);
            if (d != f->dpi) {
                f->dpi = d;
                scan(f.get());
            }
            drawTile(f.get());
            toDesktopLayer(f->hwnd);
        }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// ---------- self-test: draws and exercises everything in a scratch folder, and writes a report ----------
static int selfTest(const S &out) {
    FILE *o = _wfopen(join(out, L"selftest_report.txt").c_str(), L"w");
    if (!o)
        return 1;
    int bad = 0;
    auto check = [&](const char *n, bool ok) {
        fprintf(o, "%s  %s\n", ok ? "PASS" : "FAIL", n);
        fflush(o);
        bad += !ok;
    };
    S src = join(parent(g_root), L"DesktopFoldersTestDesk");
    CreateDirectoryW(src.c_str(), 0);
    g_desktop = src;
    std::vector<S> files;
    for (int i = 0; i < 11; i++) {
        S p = join(src, L"Item " + std::to_wstring(i + 1) + (i % 3 == 0 ? L".txt" : i % 3 == 1 ? L".html" : L".zip"));
        FILE *q = _wfopen(p.c_str(), L"w");
        if (q) {
            fputs("test", q);
            fclose(q);
        }
        files.push_back(p);
    }
    CreateDirectoryW(join(g_root, L"Games").c_str(), 0);
    DeskFolder *f = loadFolder(L"Games");
    check("tile window created and visible", IsWindow(f->hwnd) && IsWindowVisible(f->hwnd));
    addFiles(f, files);
    scan(f);
    fprintf(o, "INFO  %d items, move result %08lx\n", (int)f->items.size(), (unsigned long)g_lastHr);
    check("11 desktop items moved into the folder", f->items.size() == 11);
    bool gone = true;
    for (auto &p : files)
        gone = gone && !PathFileExistsW(p.c_str());
    check("items left the desktop", gone);
    int ic = 0;
    for (auto &i : f->items)
        ic += !!i.icon;
    check("every item has an icon", ic == (int)f->items.size());
    {
        Bitmap b((int)(TW * f->dpi), (int)(TH * f->dpi), PixelFormat32bppPARGB);
        paintTile(f, &b);
        savePng(b, join(out, L"selftest_tile.png"));
    }
    S outside = join(parent(g_root), L"DesktopFoldersOutside.txt");
    {
        FILE *q = _wfopen(outside.c_str(), L"w");
        if (q)
            fclose(q);
    }
    addFiles(f, {outside});
    scan(f);
    check("item from elsewhere becomes a shortcut, original kept",
          f->items.size() == 12 && PathFileExistsW(outside.c_str()));
    DeleteFileW(outside.c_str());
    LARGE_INTEGER q, a, b;
    QueryPerformanceFrequency(&q);
    g_panel.show(f);
    check("panel opened", g_panel.open && IsWindowVisible(g_panel.hwnd));
    QueryPerformanceCounter(&a);
    for (int i = 0; i < 30; i++)
        g_panel.frame(0.5f, 1);
    QueryPerformanceCounter(&b);
    double ms = (b.QuadPart - a.QuadPart) * 1000.0 / q.QuadPart / 30;
    fprintf(o, "INFO  %.1f ms to draw one animation frame (under 16 is 60 fps)\n", ms);
    g_panel.frame(1, 1);
    {
        std::unique_ptr<Bitmap> v(g_panel.surf.view());
        Bitmap flat(v->GetWidth(), v->GetHeight(), PixelFormat32bppARGB);
        Graphics g(&flat);
        g.Clear(Color(255, 90, 110, 140));
        g.DrawImage(v.get(), 0, 0, v->GetWidth(), v->GetHeight());
        savePng(flat, join(out, L"selftest_panel.png"));
    }
    if (f->items.size() < 4) {
        fprintf(o, "RESULT: FAILED\n");
        fclose(o);
        return 1;
    }
    std::swap(f->items[0], f->items[3]);
    S first = f->items[0].name;
    saveOrder(f);
    scan(f);
    check("custom order is remembered", f->items[0].name == first);
    g_panel.hide();
    check("panel closed", !IsWindowVisible(g_panel.hwnd) && IsWindowVisible(f->hwnd));
    check("rename works", renameFolder(f, L"Play: Time") && f->name == L"Play Time" && f->items.size() == 12);
    dissolve(f);
    int back = 0;
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW(join(src, L"*").c_str(), &d);
    std::vector<S> left;
    if (h != INVALID_HANDLE_VALUE) {
        do
            if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                back++;
                left.push_back(join(src, d.cFileName));
            }
        while (FindNextFileW(h, &d));
        FindClose(h);
    }
    check("removing the folder returns all 12 items to the desktop",
          back == 12 && g_folders.empty() && !PathFileExistsW(join(g_root, L"Play Time").c_str()));
    for (auto &p : left)
        DeleteFileW(p.c_str());
    RemoveDirectoryW(src.c_str());
    fprintf(o, "%s\n", bad ? "RESULT: FAILED" : "RESULT: ALL PASSED");
    fclose(o);
    return bad;
}

// Asks a running copy to close, and waits for it. True once none is running.
static bool quitRunning() {
    HWND h = FindWindowW(L"DFMsg", 0);
    if (!h)
        return true;
    DWORD pid = 0, tid = GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
    PostThreadMessageW(tid, WM_QUIT, 0, 0);
    bool gone = p && WaitForSingleObject(p, 6000) == WAIT_OBJECT_0;
    if (p)
        CloseHandle(p);
    return gone;
}
// Puts every stored item back on the desktop. Used by the uninstaller. Returns 0 only if nothing is left behind.
static int restoreAll() {
    std::vector<S> dirs, files;
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW(join(g_root, L"*").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do
        if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && d.cFileName[0] != L'.')
            dirs.push_back(join(g_root, d.cFileName));
    while (FindNextFileW(h, &d));
    FindClose(h);
    for (auto &dir : dirs) {
        h = FindFirstFileW(join(dir, L"*").c_str(), &d);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        do {
            S n = d.cFileName;
            if (n != L"." && n != L".." && !same(n, L"desktop.ini"))
                files.push_back(join(dir, n));
        } while (FindNextFileW(h, &d));
        FindClose(h);
    }
    if (!files.empty() && !moveItems(files, g_desktop))
        return 1;
    bool left = false;
    for (auto &dir : dirs) {
        DeleteFileW(join(dir, L"desktop.ini").c_str());
        if (!RemoveDirectoryW(dir.c_str()))
            left = true;
    } // only ever removes empty folders
    if (left)
        return 1;
    DeleteFileW(g_ini.c_str());
    RemoveDirectoryW(g_root.c_str());
    return 0;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmd, int) {
    g_inst = inst;
    std::vector<wchar_t> b(32768);
    GetModuleFileNameW(0, b.data(), (DWORD)b.size());
    g_exe = b.data();
    g_test = StrStrIW(leaf(g_exe).c_str(), L"SelfTest") != 0;
    bool quit = StrStrIW(cmd, L"/quit") != 0, restore = StrStrIW(cmd, L"/restore") != 0;
    if (quit || restore) {
        if (!quitRunning())
            return 1;
        if (!restore)
            return 0;
        OleInitialize(0);
        g_desktop = known(FOLDERID_Desktop);
        g_root = join(known(FOLDERID_Profile), APP);
        g_ini = join(g_root, L"settings.ini");
        int r = restoreAll();
        OleUninitialize();
        return r;
    }
    HANDLE mx = CreateMutexW(0, TRUE, g_test ? L"DesktopFoldersTest" : L"DesktopFoldersApp");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND h = FindWindowW(L"DFMsg", 0)) {
            DWORD p;
            GetWindowThreadProcessId(h, &p);
            AllowSetForegroundWindow(p);
            PostMessageW(h, WM_APP + 3, 0, 0);
        }
        return 0;
    }
    typedef BOOL(WINAPI * DA)(HANDLE);
    DA da = (DA)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (da)
        da((HANDLE)-4);
    OleInitialize(0);
    GdiplusStartupInput gi;
    ULONG_PTR tok;
    GdiplusStartup(&tok, &gi, 0);
    g_desktop = known(FOLDERID_Desktop);
    g_publicDesktop = known(FOLDERID_PublicDesktop);
    S home = known(FOLDERID_Profile);
    g_root = join(home, g_test ? L"DesktopFoldersSelfTest" : APP);
    CreateDirectoryW(g_root.c_str(), 0);
    g_ini = join(g_root, L"settings.ini");
    SetFileAttributesW(g_ini.c_str(), FILE_ATTRIBUTE_HIDDEN);
    WNDCLASSEXW c = {sizeof c};
    c.hInstance = inst;
    c.hCursor = LoadCursor(0, IDC_ARROW);
    c.lpfnWndProc = tileProc;
    c.lpszClassName = L"DFTile";
    RegisterClassExW(&c);
    c.lpfnWndProc = panelProc;
    c.lpszClassName = L"DFPanel";
    RegisterClassExW(&c);
    c.lpfnWndProc = msgProc;
    c.lpszClassName = L"DFMsg";
    RegisterClassExW(&c);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_msg = CreateWindowExW(WS_EX_TOOLWINDOW, L"DFMsg", APP, WS_POPUP, 0, 0, 0, 0, 0, 0, inst, 0);
    g_panel.hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"DFPanel", APP, WS_POPUP, 0, 0,
                                   10, 10, 0, 0, inst, 0);
    {
        Target *d = new Target(g_panel.hwnd, 0);
        RegisterDragDrop(g_panel.hwnd, d);
        d->Release();
    }
    if (g_test) {
        int r = selfTest(parent(g_exe));
        DeleteFileW(g_ini.c_str());
        RemoveDirectoryW(g_root.c_str());
        return r;
    }
    bool first = !iniInt(L"*app", L"ran", 0);
    if (first) {
        iniSet(L"*app", L"ran", L"1");
        if (!PathFileExistsW(join(g_root, L"My folder").c_str()))
            CreateDirectoryW(join(g_root, L"My folder").c_str(), 0);
    }
    g_startup = iniInt(L"*app", L"startup", 1) != 0;
    if (g_startup)
        setStartup(true); // also keeps the path right if the program was moved
    std::vector<S> names;
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW(join(g_root, L"*").c_str(), &d);
    if (h != INVALID_HANDLE_VALUE) {
        do
            if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && d.cFileName[0] != L'.')
                names.push_back(d.cFileName);
        while (FindNextFileW(h, &d));
        FindClose(h);
    }
    for (auto &n : names)
        loadFolder(n);
    if (g_folders.empty()) {
        S n = freeName(L"My folder");
        CreateDirectoryW(join(g_root, n).c_str(), 0);
        loadFolder(n);
    }
    PIDLIST_ABSOLUTE rid = 0;
    ULONG reg = 0;
    if (SUCCEEDED(SHParseDisplayName(g_root.c_str(), 0, &rid, 0, 0))) {
        SHChangeNotifyEntry e = {rid, TRUE};
        reg = SHChangeNotifyRegister(g_msg, SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
                                     SHCNE_CREATE | SHCNE_DELETE | SHCNE_RENAMEITEM | SHCNE_MKDIR | SHCNE_RMDIR,
                                     WM_REFRESH, 1, &e);
    }
    g_hook =
        SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, 0, onForeground, 0, 0, WINEVENT_OUTOFCONTEXT);
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    MSG m;
    while (GetMessageW(&m, 0, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (reg)
        SHChangeNotifyDeregister(reg);
    CoTaskMemFree(rid);
    UnhookWinEvent(g_hook);
    for (auto &f : g_folders) {
        RevokeDragDrop(f->hwnd);
        DestroyWindow(f->hwnd);
    }
    g_folders.clear();
    CloseHandle(mx);
    return 0;
}
