// NOVA RAM - lightweight Windows RAM optimizer. Pure Win32 + GDI, no runtime dependencies.
#define UNICODE
#define _UNICODE
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <shellapi.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <dwmapi.h>
#include <stdio.h>
#include <wchar.h>
#include <math.h>

// ---------------- palette (AMOLED: true black + graphite ramp + one orange accent) ----------------
#define BG 0x000000
#define SURF 0x0C0C0D
#define SURF2 0x151516
#define SEL 0x26262A
#define LINE 0x1E1E20
#define TXT 0xF2F2F3
#define TXT2 0x9A9AA0
#define TXT3 0x5C5C62
#define ACC 0xE8833A
#define GRN 0x6FBF8E
#define RED 0xE5604D

enum { WM_TRAY = WM_APP + 1, WM_DONE, WM_SHOW };
enum { TM_MON = 1, TM_ANIM, TM_PROG, TM_TRIM, TM_PG };
enum { HK_CLEAN = 1, HK_OPEN, HK_HIDE };
enum { IDM_OPEN = 101, IDM_QUICK, IDM_AUTO, IDM_START, IDM_EXIT };
enum { PG_MAIN, PG_SET };
enum { T_TOG, T_STEP, T_MODE, T_HK, T_BTN };

static const wchar_t* CLS = L"NOVA_RAM_WND";
static const wchar_t* modeName[3] = { L"Smart", L"Quick", L"Full" };

static HINSTANCE hInst;
static HWND hwnd;
static int dpi = 96;
static UINT wmTaskbar;
static bool elevated = false;

// ---------------- config ----------------
struct Cfg { int autostart, closeTray, autoClean, thr, monSec, autoMin, coolMin, notify, mode; int hkMod[3], hkVk[3]; };
static Cfg g;
static wchar_t ini[MAX_PATH];

static int gi(const wchar_t* k, int d, int lo, int hi) {
    int v = (int)GetPrivateProfileIntW(L"NOVA", k, d, ini);
    return v < lo ? lo : v > hi ? hi : v;
}
static void si(const wchar_t* k, int v) {
    wchar_t b[16]; swprintf(b, 16, L"%d", v);
    WritePrivateProfileStringW(L"NOVA", k, b, ini);
}
static const wchar_t* kMod[3] = { L"HotkeyCleanMod", L"HotkeyOpenMod", L"HotkeyHideMod" };
static const wchar_t* kVk[3] = { L"HotkeyCleanVk", L"HotkeyOpenVk", L"HotkeyHideVk" };

static bool getAutostart() {
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"NOVA RAM", RRF_RT_REG_SZ, 0, 0, 0) == ERROR_SUCCESS;
}
static void setAutostart(bool on) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, 0, 0, KEY_SET_VALUE, 0, &k, 0) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t p[MAX_PATH + 16];
        GetModuleFileNameW(0, p + 1, MAX_PATH);
        p[0] = L'"'; wcscat(p, L"\" /tray");
        RegSetValueExW(k, L"NOVA RAM", 0, REG_SZ, (const BYTE*)p, (DWORD)((wcslen(p) + 1) * 2));
    } else RegDeleteValueW(k, L"NOVA RAM");
    RegCloseKey(k);
}
static void initIni() {
    wchar_t d[MAX_PATH];
    GetModuleFileNameW(0, d, MAX_PATH);
    wchar_t* s = wcsrchr(d, L'\\'); if (s) *s = 0;
    swprintf(ini, MAX_PATH, L"%ls\\config.ini", d);
    HANDLE h = CreateFileW(ini, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) { // exe folder is read-only -> use %APPDATA%
        wchar_t a[MAX_PATH]; GetEnvironmentVariableW(L"APPDATA", a, MAX_PATH);
        swprintf(d, MAX_PATH, L"%ls\\NOVA RAM", a); CreateDirectoryW(d, 0);
        swprintf(ini, MAX_PATH, L"%ls\\config.ini", d);
    } else CloseHandle(h);
}
static void loadCfg() {
    g.autostart = getAutostart();
    g.closeTray = gi(L"CloseToTray", 1, 0, 1);
    g.autoClean = gi(L"AutoClean", 0, 0, 1);
    g.thr = gi(L"ThresholdMB", 1024, 256, 16384);
    g.monSec = gi(L"MonitorSec", 2, 1, 5);
    g.autoMin = gi(L"AutoIntervalMin", 0, 0, 240);
    g.coolMin = gi(L"CooldownMin", 10, 5, 120);
    g.notify = gi(L"Notifications", 1, 0, 1);
    g.mode = gi(L"Mode", 0, 0, 2);
    static const int dv[3] = { 'M', 'O', 'H' };
    for (int i = 0; i < 3; i++) {
        g.hkMod[i] = gi(kMod[i], MOD_CONTROL | MOD_ALT, 1, 15);
        g.hkVk[i] = gi(kVk[i], dv[i], 1, 254);
    }
}
static void saveCfg() {
    si(L"CloseToTray", g.closeTray); si(L"AutoClean", g.autoClean); si(L"ThresholdMB", g.thr);
    si(L"MonitorSec", g.monSec); si(L"AutoIntervalMin", g.autoMin); si(L"CooldownMin", g.coolMin);
    si(L"Notifications", g.notify); si(L"Mode", g.mode);
    for (int i = 0; i < 3; i++) { si(kMod[i], g.hkMod[i]); si(kVk[i], g.hkVk[i]); }
}

// ---------------- memory sampling ----------------
struct Mem { ULONGLONG total, avail, used, cu, cl; int pct; DWORD procs; };
static Mem m;
static wchar_t tip[128], prevTip[128];

static void fmtB(ULONGLONG b, wchar_t* o) {
    if (b >= 1073741824ULL) swprintf(o, 32, L"%.1f GB", (double)b / 1073741824.0);
    else swprintf(o, 32, L"%u MB", (unsigned)(b >> 20));
}
static void fmtS(LONGLONG v, wchar_t* o) {
    wchar_t t[32]; fmtB((ULONGLONG)(v < 0 ? -v : v), t);
    swprintf(o, 48, L"%ls%ls", v < 0 ? L"\u2212" : L"+", t);
}
static void sample() {
    MEMORYSTATUSEX s; s.dwLength = sizeof s; GlobalMemoryStatusEx(&s);
    PERFORMANCE_INFORMATION p; p.cb = sizeof p; GetPerformanceInfo(&p, sizeof p);
    m.total = s.ullTotalPhys; m.avail = s.ullAvailPhys; m.used = m.total - m.avail; m.pct = (int)s.dwMemoryLoad;
    m.cu = (ULONGLONG)p.CommitTotal * p.PageSize; m.cl = (ULONGLONG)p.CommitLimit * p.PageSize; m.procs = p.ProcessCount;
    wchar_t a[32]; fmtB(m.avail, a);
    swprintf(tip, 128, L"RAM: %d%% | Available: %ls", m.pct, a);
}

// ---------------- cleaning ----------------
struct CleanRes {
    int mode; LONGLONG freed; ULONGLONG wsFreed; unsigned trimmed, denied, skipped; DWORD ms;
    bool cacheOk, volFlushed, sysWs, sysMod, sysLow; SYSTEMTIME at; bool valid;
};
static CleanRes gres;
static volatile LONG g_prog = 0;
static bool cleaning = false, notifyAfter = false;
static ULONGLONG lastCleanTick = 0, startTick = 0;

static bool isElevated() {
    HANDLE t; bool r = false;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) {
        TOKEN_ELEVATION e; DWORD n;
        if (GetTokenInformation(t, TokenElevation, &e, sizeof e, &n)) r = e.TokenIsElevated != 0;
        CloseHandle(t);
    }
    return r;
}
static bool enablePriv(const wchar_t* name) {
    HANDLE t; if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &t)) return false;
    TOKEN_PRIVILEGES tp; tp.PrivilegeCount = 1; tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    bool ok = LookupPrivilegeValueW(0, name, &tp.Privileges[0].Luid) &&
              AdjustTokenPrivileges(t, FALSE, &tp, 0, 0, 0) && GetLastError() == ERROR_SUCCESS;
    CloseHandle(t); return ok;
}
static bool isProtected(DWORD pid, const wchar_t* n) {
    if (pid <= 4) return true;
    static const wchar_t* p[] = { L"system", L"registry", L"memory compression", L"smss.exe", L"csrss.exe", L"wininit.exe",
        L"winlogon.exe", L"services.exe", L"lsass.exe", L"lsaiso.exe", L"dwm.exe", L"fontdrvhost.exe", L"securityhealthservice.exe" };
    for (auto s : p) if (!_wcsicmp(n, s)) return true;
    return false;
}
static bool smartSkip(const wchar_t* n) {
    static const wchar_t* p[] = { L"explorer.exe", L"svchost.exe", L"audiodg.exe", L"sihost.exe", L"ctfmon.exe", L"taskmgr.exe" };
    for (auto s : p) if (!_wcsicmp(n, s)) return true;
    return false;
}
static void trimSelf() { EmptyWorkingSet(GetCurrentProcess()); }

static DWORD WINAPI cleanThread(LPVOID arg) {
    int mode = (int)(INT_PTR)arg;
    CleanRes r; ZeroMemory(&r, sizeof r); r.mode = mode;
    DWORD t0 = GetTickCount();
    MEMORYSTATUSEX a; a.dwLength = sizeof a; GlobalMemoryStatusEx(&a);
    ULONGLONG before = a.ullAvailPhys;
    bool full = mode == 2 && elevated;

    // Full: write dirty pages of the system volume to disk first (needs admin)
    if (full) {
        wchar_t w[MAX_PATH]; GetWindowsDirectoryW(w, MAX_PATH);
        wchar_t v[8] = { L'\\', L'\\', L'.', L'\\', w[0], L':', 0 };
        HANDLE h = CreateFileW(v, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
        if (h != INVALID_HANDLE_VALUE) { r.volFlushed = FlushFileBuffers(h) != 0; CloseHandle(h); }
    }
    InterlockedExchange(&g_prog, 3);

    static DWORD pids[2048]; static bool smartFlag[2048]; int n = 0;
    DWORD fg = 0, self = GetCurrentProcessId();
    GetWindowThreadProcessId(GetForegroundWindow(), &fg);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe; pe.dwSize = sizeof pe;
        if (Process32FirstW(snap, &pe)) do {
            if (pe.th32ProcessID == self || isProtected(pe.th32ProcessID, pe.szExeFile)) continue;
            if (n < 2048) { smartFlag[n] = smartSkip(pe.szExeFile); pids[n++] = pe.th32ProcessID; }
        } while (Process32NextW(snap, &pe));
        CloseHandle(snap);
    }
    for (int i = 0; i < n; i++) {
        InterlockedExchange(&g_prog, 3 + (i * 77) / (n ? n : 1));
        HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_SET_QUOTA | PROCESS_VM_READ, FALSE, pids[i]);
        if (!h) { r.denied++; continue; }
        PROCESS_MEMORY_COUNTERS pc; pc.cb = sizeof pc;
        if (!GetProcessMemoryInfo(h, &pc, sizeof pc)) { r.denied++; CloseHandle(h); continue; }
        SIZE_T ws0 = pc.WorkingSetSize;
        if (mode == 0 && (pids[i] == fg || smartFlag[i] || ws0 < (16u << 20))) { r.skipped++; CloseHandle(h); continue; }
        if (EmptyWorkingSet(h)) {
            r.trimmed++;
            if (GetProcessMemoryInfo(h, &pc, sizeof pc) && ws0 > pc.WorkingSetSize) r.wsFreed += ws0 - pc.WorkingSetSize;
        } else r.denied++;
        CloseHandle(h);
    }
    if (full) {
        InterlockedExchange(&g_prog, 82);
        // System-wide memory lists (the same calls RAMMap and Mem Reduct make). NtSetSystemInformation
        // is not in the official docs, so it is used only in Full mode with admin rights.
        typedef LONG(NTAPI * PNt)(ULONG, PVOID, ULONG);
        PNt nt = (PNt)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSetSystemInformation");
        if (nt && enablePriv(SE_PROF_SINGLE_PROCESS_NAME)) {
            auto cmd = [&](int c) { int v = c; return nt(80 /*SystemMemoryListInformation*/, &v, sizeof v) >= 0; };
            r.sysWs = cmd(2);   // empty all working sets, kernel ones included
            r.sysMod = cmd(3);  // flush modified page list to disk
            Sleep(250);         // let the modified page writer finish
            r.sysLow = cmd(5);  // purge low-priority standby pages
            cmd(2);             // second sweep for pages released by the flush
        }
        typedef BOOL(WINAPI * PFN)(SIZE_T, SIZE_T, DWORD);
        PFN f = (PFN)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetSystemFileCacheSize");
        r.cacheOk = f && enablePriv(SE_INCREASE_QUOTA_NAME) && f((SIZE_T)-1, (SIZE_T)-1, 0);
    }
    trimSelf();
    InterlockedExchange(&g_prog, 92);
    // let the memory manager settle; Full waits until the number stops moving
    ULONGLONG prev = 0; int iters = full ? 8 : 2;
    for (int i = 0; i < iters; i++) {
        Sleep(full ? 250 : 200);
        GlobalMemoryStatusEx(&a);
        if (full && i >= 2) {
            LONGLONG dl = (LONGLONG)a.ullAvailPhys - (LONGLONG)prev; if (dl < 0) dl = -dl;
            if (dl < (8LL << 20)) break;
        }
        prev = a.ullAvailPhys;
    }
    r.freed = (LONGLONG)a.ullAvailPhys - (LONGLONG)before;
    r.ms = GetTickCount() - t0;
    GetLocalTime(&r.at); r.valid = true;
    gres = r;
    InterlockedExchange(&g_prog, 100);
    PostMessageW(hwnd, WM_DONE, 0, 0);
    return 0;
}

// ---------------- UI state ----------------
static int page = PG_MAIN, hov = 0, capIdx = -1;
static bool tracking = false, animOn = false, hkFail[3];
static float dispPct = 0, tgtPct = 0;
static bool pgAnim = false; static int pgFrom = 0, pgTo = 0; static ULONGLONG pgStart = 0; static const int PG_MS = 240;
static CleanRes lastRes; static bool haveRes = false;
static HFONT fS, fN, fB, fFig, fPct, fU, fM, fK, fI;
static HICON hIconBig, hIconSm;
static NOTIFYICONDATAW nid;

static int S(int v) { return MulDiv(v, dpi, 96); }
static float gFade = 1.0f; // page transition: colors are scaled toward the black background
static COLORREF C(unsigned h) {
    int r = (h >> 16) & 255, gr = (h >> 8) & 255, b = h & 255;
    if (gFade < 1.0f) { r = (int)(r * gFade); gr = (int)(gr * gFade); b = (int)(b * gFade); }
    return RGB(r, gr, b);
}
static RECT R(int l, int t, int r, int b) { RECT x = { S(l), S(t), S(r), S(b) }; return x; }
static bool in(const RECT& r, int x, int y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

static HFONT mk(int px, int w, const wchar_t* face) {
    return CreateFontW(-S(px), 0, 0, 0, w, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
}
static void makeFonts() {
    fS = mk(12, 400, L"Segoe UI"); fN = mk(13, 400, L"Segoe UI"); fB = mk(14, 600, L"Segoe UI");
    fFig = mk(52, 300, L"Segoe UI Light"); fPct = mk(28, 300, L"Segoe UI Light"); fU = mk(16, 400, L"Segoe UI");
    fM = mk(13, 400, L"Consolas"); fK = mk(12, 400, L"Consolas"); fI = mk(16, 400, L"Segoe MDL2 Assets");
}
static void rr(HDC d, RECT r, int rad, unsigned col) {
    HBRUSH b = CreateSolidBrush(C(col));
    HGDIOBJ ob = SelectObject(d, b), op = SelectObject(d, GetStockObject(NULL_PEN));
    RoundRect(d, r.left, r.top, r.right + 1, r.bottom + 1, S(rad) * 2, S(rad) * 2);
    SelectObject(d, ob); SelectObject(d, op); DeleteObject(b);
}
static void dot(HDC d, RECT r, unsigned col) {
    HBRUSH b = CreateSolidBrush(C(col));
    HGDIOBJ ob = SelectObject(d, b), op = SelectObject(d, GetStockObject(NULL_PEN));
    Ellipse(d, r.left, r.top, r.right + 1, r.bottom + 1);
    SelectObject(d, ob); SelectObject(d, op); DeleteObject(b);
}
static void tx(HDC d, const wchar_t* s, RECT r, HFONT f, unsigned col, UINT fl) {
    SelectObject(d, f); SetTextColor(d, C(col));
    DrawTextW(d, s, -1, &r, fl | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
}

// hotkey text
static void fmtHK(int mod, int vk, wchar_t* o) {
    o[0] = 0;
    if (mod & MOD_CONTROL) wcscat(o, L"Ctrl+");
    if (mod & MOD_ALT) wcscat(o, L"Alt+");
    if (mod & MOD_SHIFT) wcscat(o, L"Shift+");
    if (mod & MOD_WIN) wcscat(o, L"Win+");
    wchar_t k[32] = L"?";
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) { k[0] = (wchar_t)vk; k[1] = 0; }
    else if (vk >= VK_F1 && vk <= VK_F24) swprintf(k, 32, L"F%d", vk - VK_F1 + 1);
    else { LONG sc = (LONG)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16; if (!GetKeyNameTextW(sc, k, 32)) swprintf(k, 32, L"0x%02X", vk); }
    wcscat(o, k);
}

// ---------------- layout / items ----------------
struct Item { int type; const wchar_t* label; int id; };
static const Item items[] = {
    { T_TOG, L"Запуск вместе с Windows", 0 },
    { T_TOG, L"Сворачивать в трей при закрытии", 1 },
    { T_TOG, L"Уведомления Windows", 2 },
    { T_TOG, L"Автоочистка по порогу RAM", 3 },
    { T_STEP, L"Порог свободной RAM", 0 },
    { T_STEP, L"Пауза между автоочистками", 1 },
    { T_STEP, L"Автоочистка по таймеру", 2 },
    { T_STEP, L"Интервал мониторинга", 3 },
    { T_MODE, L"Режим очистки", 0 },
    { T_HK, L"Очистка памяти", 0 },
    { T_HK, L"Открыть окно", 1 },
    { T_HK, L"Скрыть в трей", 2 },
    { T_BTN, L"Права администратора", 0 },
};
static const int NITEMS = sizeof(items) / sizeof(items[0]);
static const wchar_t* modeDesc[3] = {
    L"Крупные фоновые процессы, активное окно не трогает",
    L"Все доступные процессы, кроме защищённых системных",
    L"Quick плюс системные списки памяти и кэш (нужны права администратора)" };
static int* togPtr(int id) { return id == 0 ? &g.autostart : id == 1 ? &g.closeTray : id == 2 ? &g.notify : &g.autoClean; }
static RECT rowTop(int i) { return R(24, 64 + i * 36, 376, 100 + i * 36); }
static RECT rTog(int y) { return R(320, y + 8, 356, y + 28); }
static RECT rMinus(int y) { return R(246, y + 6, 270, y + 30); }
static RECT rPlus(int y) { return R(332, y + 6, 356, y + 30); }
static RECT rVal(int y) { return R(270, y + 6, 332, y + 30); }
static RECT rMode(int y, int j) { return R(206 + j * 50, y + 6, 256 + j * 50, y + 30); }
static RECT rHk(int y) { return R(216, y + 4, 356, y + 32); }
static RECT rBt(int y) { return R(246, y + 6, 356, y + 30); }
static RECT chipR(int i) { return R(26 + i * 116, 282, 142 + i * 116, 310); }
static RECT rNav() { return R(328, 8, 376, 48); }
static RECT rBtn() { return R(24, 352, 376, 396); }
static RECT cellR(int i) { int x = 26 + (i % 16) * 22, y = 152 + (i / 16) * 22; return R(x, y, x + 18, y + 18); }

static void stepVal(int id, wchar_t* o) {
    switch (id) {
    case 0: swprintf(o, 32, L"%d MB", g.thr); break;
    case 1: swprintf(o, 32, L"%d мин", g.coolMin); break;
    case 2: if (!g.autoMin) wcscpy(o, L"Выкл"); else swprintf(o, 32, L"%d мин", g.autoMin); break;
    default: swprintf(o, 32, L"%d с", g.monSec);
    }
}
static int tw(HDC d, HFONT f, const wchar_t* s) { SIZE z; SelectObject(d, f); GetTextExtentPoint32W(d, s, (int)wcslen(s), &z); return z.cx; }
static unsigned mix(unsigned a, unsigned b, float t) {
    int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255, br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
    return ((unsigned)(ar + (br - ar) * t) << 16) | ((unsigned)(ag + (bg - ag) * t) << 8) | (unsigned)(ab + (bb - ab) * t);
}
// keycaps: the product's signature detail, used for every hotkey
static void drawCaps(HDC d, int xr, int yc, int mod, int vk, unsigned fill, unsigned border, unsigned col) {
    wchar_t p[6][16]; int n = 0, w[6], tot = 0;
    if (mod & MOD_CONTROL) wcscpy(p[n++], L"Ctrl");
    if (mod & MOD_ALT) wcscpy(p[n++], L"Alt");
    if (mod & MOD_SHIFT) wcscpy(p[n++], L"Shift");
    if (mod & MOD_WIN) wcscpy(p[n++], L"Win");
    wchar_t k[48]; fmtHK(0, vk, k); lstrcpynW(p[n++], k, 16);
    for (int i = 0; i < n; i++) { w[i] = tw(d, fK, p[i]) + S(12); if (w[i] < S(20)) w[i] = S(20); tot += w[i]; }
    tot += (n - 1) * S(4);
    int x = xr - tot;
    for (int i = 0; i < n; i++) {
        RECT r = { x, yc - S(10), x + w[i], yc + S(10) };
        rr(d, r, 5, border);
        RECT in2 = { r.left + 1, r.top + 1, r.right - 1, r.bottom - 1 }; rr(d, in2, 4, fill);
        tx(d, p[i], r, fK, col, DT_CENTER);
        x += w[i] + S(4);
    }
}

// ---------------- painting ----------------
static void paint(HDC hdc) {
    RECT cr; GetClientRect(hwnd, &cr);
    HDC d = CreateCompatibleDC(hdc);
    HBITMAP bm = CreateCompatibleBitmap(hdc, cr.right, cr.bottom);
    HGDIOBJ ob = SelectObject(d, bm);
    SetBkMode(d, TRANSPARENT);
    HBRUSH bg = CreateSolidBrush(C(BG)); FillRect(d, &cr, bg); DeleteObject(bg);
    // page transition: old page fades and slides out, then the new one fades and slides in
    int drawPg = page, dx = 0; float fade = 1.0f;
    if (pgAnim) {
        float tt = (float)(GetTickCount64() - pgStart) / (float)PG_MS; if (tt > 1.0f) tt = 1.0f;
        bool second = tt >= 0.5f; float e = second ? (tt - 0.5f) * 2.0f : tt * 2.0f;
        e = 1.0f - (1.0f - e) * (1.0f - e) * (1.0f - e);
        int dir = pgTo == PG_SET ? 1 : -1;
        if (!second) { drawPg = pgFrom; fade = 1.0f - e; dx = -dir * (int)(e * S(24)); }
        else { drawPg = pgTo; fade = e; dx = dir * (int)((1.0f - e) * S(24)); }
    }
    gFade = fade;
    bool mainPg = drawPg == PG_MAIN;
    wchar_t a[64], b[64], c[128];

    // header: flat three-bar mark + wordmark
    if (mainPg) {
        RECT b1 = R(24, 28, 27, 34), b2 = R(30, 24, 33, 34), b3 = R(36, 20, 39, 34);
        HBRUSH ab = CreateSolidBrush(C(ACC)); FillRect(d, &b1, ab); FillRect(d, &b2, ab); FillRect(d, &b3, ab); DeleteObject(ab);
        tx(d, L"NOVA RAM", R(48, 0, 250, 56), fB, TXT, DT_LEFT);
    } else tx(d, L"Настройки", R(24, 0, 250, 56), fB, TXT, DT_LEFT);
    tx(d, mainPg ? L"\uE713" : L"\uE711", rNav(), fI, hov / 10000 == 1 ? TXT : TXT3, DT_CENTER);

    SetViewportOrgEx(d, dx, 0, 0);
    if (mainPg) {
        bool hot = m.pct >= 85; unsigned fillCol = hot ? RED : ACC;
        // readout
        tx(d, L"Занято", R(24, 68, 200, 86), fS, TXT2, DT_LEFT);
        tx(d, L"Загрузка", R(200, 68, 376, 86), fS, TXT2, DT_RIGHT);
        wchar_t num[16], unit[8];
        if (m.used >= 1073741824ULL) { swprintf(num, 16, L"%.1f", (double)m.used / 1073741824.0); wcscpy(unit, L"GB"); }
        else { swprintf(num, 16, L"%u", (unsigned)(m.used >> 20)); wcscpy(unit, L"MB"); }
        int nw = tw(d, fFig, num);
        tx(d, num, R(24, 84, 250, 140), fFig, TXT, DT_LEFT);
        RECT ur = { S(24) + nw + S(6), S(112), S(376), S(136) };
        tx(d, unit, ur, fU, TXT2, DT_LEFT);
        fmtB(m.total, b); swprintf(c, 128, L"/ %ls", b);
        ur.left += tw(d, fU, unit) + S(8); tx(d, c, ur, fU, TXT3, DT_LEFT);
        swprintf(a, 64, L"%d%%", (int)(dispPct + 0.5f));
        tx(d, a, R(200, 96, 376, 132), fPct, TXT, DT_RIGHT);

        // memory map: 64 cells, each is 1/64 of physical RAM
        float fill = dispPct / 100.0f * 64.0f;
        int usedNow = (int)(tgtPct / 100.0f * 64.0f + 0.5f), freedCells = 0;
        if (haveRes && !cleaning && lastRes.freed > 0 && m.total && GetTickCount64() - lastCleanTick < 20000)
            freedCells = (int)((double)lastRes.freed / (double)m.total * 64.0 + 0.5);
        for (int i = 0; i < 64; i++) {
            RECT cell = cellR(i); float f = fill - i;
            if (f >= 1.0f) rr(d, cell, 3, fillCol);
            else if (f > 0.0f) rr(d, cell, 3, mix(SURF2, fillCol, f));
            else if (i >= usedNow && i < usedNow + freedCells) { // released by the last clean
                rr(d, cell, 3, GRN); RECT in2 = { cell.left + 1, cell.top + 1, cell.right - 1, cell.bottom - 1 }; rr(d, in2, 2, BG);
            } else rr(d, cell, 3, SURF2);
        }
        ULONGLONG cellB = m.total / 64; fmtB(cellB, a); swprintf(c, 128, L"1 ячейка = %ls", a);
        tx(d, c, R(24, 244, 200, 264), fS, TXT3, DT_LEFT);
        fmtB(m.avail, a); swprintf(c, 128, L"Свободно  %ls", a);
        tx(d, c, R(200, 244, 376, 264), fS, TXT2, DT_RIGHT);

        // mode selector
        rr(d, R(24, 280, 376, 312), 10, SURF);
        for (int i = 0; i < 3; i++) {
            bool sel = g.mode == i, h = hov == 20000 + i * 100;
            if (sel) rr(d, chipR(i), 8, SEL);
            tx(d, modeName[i], chipR(i), fN, sel || h ? TXT : TXT2, DT_CENTER);
        }
        tx(d, modeDesc[g.mode], R(24, 320, 376, 340), fS, TXT3, DT_LEFT);

        // primary action: off-white button with the hotkey as keycaps
        RECT br = rBtn();
        if (cleaning) {
            rr(d, br, 10, SURF2);
            int pw = (int)((br.right - br.left) * (float)g_prog / 100.0f);
            if (pw > S(20)) { RECT f = br; f.right = f.left + pw; rr(d, f, 10, SEL); }
            swprintf(a, 64, L"Очистка  %d%%", (int)g_prog);
            RECT tr = br; tr.left += S(20); tx(d, a, tr, fB, TXT, DT_LEFT);
        } else {
            rr(d, br, 10, hov == 30000 ? 0xFFFFFF : TXT);
            RECT tr = br; tr.left += S(20); tx(d, L"Очистить", tr, fB, 0x0C0C0D, DT_LEFT);
            if (!hkFail[0]) drawCaps(d, br.right - S(16), (br.top + br.bottom) / 2, g.hkMod[0], g.hkVk[0], 0xE4E4E6, 0xC6C6C9, 0x18181A);
        }

        // result
        if (cleaning) tx(d, L"Освобождаем рабочие наборы процессов", R(24, 408, 376, 430), fN, TXT2, DT_LEFT);
        else if (!haveRes) tx(d, L"Очистка ещё не запускалась", R(24, 408, 376, 430), fN, TXT3, DT_LEFT);
        else {
            const CleanRes& r = lastRes; unsigned col = TXT2;
            if (r.freed > 8LL * 1048576) { fmtS(r.freed, a); swprintf(c, 128, L"%ls освобождено", a); col = GRN; }
            else if (r.freed >= -8LL * 1048576) wcscpy(c, L"Свободная память почти не изменилась");
            else { fmtB((ULONGLONG)(-r.freed), a); swprintf(c, 128, L"Доступно на %ls меньше из-за фоновой активности", a); }
            tx(d, c, R(24, 408, 376, 430), fB, col, DT_LEFT);
            fmtB(r.wsFreed, a);
            swprintf(c, 128, L"%ls · %u процессов · рабочие наборы −%ls · %.1f с", modeName[r.mode], r.trimmed, a, r.ms / 1000.0);
            tx(d, c, R(24, 432, 376, 450), fS, TXT2, DT_LEFT);
            if (r.mode == 2) {
                if (!elevated) wcscpy(c, L"Кэш файловой системы не тронут: нужны права администратора");
                else if (r.sysWs && r.sysMod) wcscpy(c, r.cacheOk ? L"Системные списки памяти и кэш файловой системы очищены" : L"Системные списки очищены, кэш файловой системы не удалось");
                else wcscpy(c, L"Системные списки памяти очистить не удалось");
            } else swprintf(c, 128, L"Пропущено %u, нет доступа %u", r.skipped, r.denied);
            tx(d, c, R(24, 450, 376, 468), fS, TXT3, DT_LEFT);
        }

        // details: plain rows, mono values
        wchar_t v[5][64];
        fmtB(m.total, v[0]); fmtB(m.avail, v[1]);
        fmtB(m.cu, a); fmtB(m.cl, b); swprintf(v[2], 64, L"%ls / %ls", a, b);
        swprintf(v[3], 64, L"%u", (unsigned)m.procs);
        if (haveRes) swprintf(v[4], 64, L"%02d:%02d:%02d", lastRes.at.wHour, lastRes.at.wMinute, lastRes.at.wSecond); else wcscpy(v[4], L"—");
        static const wchar_t* lb[5] = { L"Всего физической памяти", L"Доступно", L"Подкачка (commit)", L"Процессов", L"Последняя очистка" };
        for (int i = 0; i < 5; i++) {
            int y = 484 + i * 24;
            if (i < 4) { HBRUSH lbr = CreateSolidBrush(C(LINE)); RECT l = R(24, y + 23, 376, y + 24); FillRect(d, &l, lbr); DeleteObject(lbr); }
            tx(d, lb[i], R(24, y, 220, y + 24), fN, TXT2, DT_LEFT);
            tx(d, v[i], R(200, y, 376, y + 24), fM, TXT, DT_RIGHT);
        }
    } else {
        for (int i = 0; i < NITEMS; i++) {
            const Item& it = items[i]; int y = 64 + i * 36;
            tx(d, it.label, R(24, y, 236, y + 36), fN, TXT, DT_LEFT);
            if (i < NITEMS - 1) { HBRUSH lbr = CreateSolidBrush(C(LINE)); RECT l = R(24, y + 35, 376, y + 36); FillRect(d, &l, lbr); DeleteObject(lbr); }
            if (it.type == T_TOG) {
                bool on = *togPtr(it.id) != 0;
                rr(d, rTog(y), 10, on ? ACC : SEL);
                int kx = on ? 320 + 36 - 3 - 14 : 320 + 3;
                dot(d, R(kx, y + 11, kx + 14, y + 25), on ? 0x0C0C0D : TXT2);
            } else if (it.type == T_STEP) {
                rr(d, rMinus(y), 8, hov == 40000 + i * 100 + 1 ? SEL : SURF2); tx(d, L"\u2212", rMinus(y), fN, TXT2, DT_CENTER);
                rr(d, rPlus(y), 8, hov == 40000 + i * 100 + 2 ? SEL : SURF2); tx(d, L"+", rPlus(y), fN, TXT2, DT_CENTER);
                stepVal(it.id, a); tx(d, a, rVal(y), fM, TXT, DT_CENTER);
            } else if (it.type == T_MODE) {
                rr(d, R(206, y + 6, 356, y + 30), 8, SURF2);
                for (int j = 0; j < 3; j++) {
                    bool sel = g.mode == j; if (sel) rr(d, rMode(y, j), 8, SEL);
                    tx(d, modeName[j], rMode(y, j), fS, sel ? TXT : TXT2, DT_CENTER);
                }
            } else if (it.type == T_HK) {
                if (capIdx == it.id) {
                    RECT r = rHk(y); r.left += S(20); rr(d, r, 8, ACC);
                    RECT in2 = { r.left + 1, r.top + 1, r.right - 1, r.bottom - 1 }; rr(d, in2, 7, BG);
                    tx(d, L"Нажмите сочетание", r, fS, TXT, DT_CENTER);
                } else drawCaps(d, S(356), S(y + 18), g.hkMod[it.id], g.hkVk[it.id], SURF2, SEL, hkFail[it.id] ? RED : TXT);
            } else {
                if (elevated) tx(d, L"активны", rBt(y), fN, GRN, DT_RIGHT);
                else { rr(d, rBt(y), 8, hov == 40000 + i * 100 + 1 ? SEL : SURF2); tx(d, L"Перезапуск", rBt(y), fS, TXT, DT_CENTER); }
            }
        }
        RECT hr = R(24, 548, 376, 612); SelectObject(d, fS); SetTextColor(d, C(TXT3));
        DrawTextW(d, L"Клик по сочетанию, затем новая комбинация, Esc отменяет. Красным выделены сочетания, занятые другим приложением. Режим Full использует системный кэш, для него нужны права администратора.", -1, &hr, DT_WORDBREAK | DT_NOPREFIX);
    }
    SetViewportOrgEx(d, 0, 0, 0); gFade = 1.0f;
    BitBlt(hdc, 0, 0, cr.right, cr.bottom, d, 0, 0, SRCCOPY);
    SelectObject(d, ob); DeleteObject(bm); DeleteDC(d);
}

// ---------------- hit testing ----------------
static int hitCode(int x, int y) {
    if (in(rNav(), x, y)) return 10000;
    if (page == PG_MAIN) {
        for (int i = 0; i < 3; i++) if (in(chipR(i), x, y)) return 20000 + i * 100;
        if (in(rBtn(), x, y)) return 30000;
    } else {
        for (int i = 0; i < NITEMS; i++) {
            int ry = 64 + i * 36; RECT row = rowTop(i); if (!in(row, x, y)) continue;
            int b = 40000 + i * 100;
            switch (items[i].type) {
            case T_TOG: return b + 1;
            case T_STEP: if (in(rMinus(ry), x, y)) return b + 1; if (in(rPlus(ry), x, y)) return b + 2; break;
            case T_MODE: for (int j = 0; j < 3; j++) if (in(rMode(ry, j), x, y)) return b + 1 + j; break;
            case T_HK: if (in(rHk(ry), x, y)) return b + 1; break;
            case T_BTN: if (!elevated && in(rBt(ry), x, y)) return b + 1; break;
            }
        }
    }
    return 0;
}

// ---------------- tray, hotkeys, helpers ----------------
static void trayAdd() {
    ZeroMemory(&nid, sizeof nid); nid.cbSize = sizeof nid; nid.hWnd = hwnd; nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; nid.uCallbackMessage = WM_TRAY; nid.hIcon = hIconSm;
    lstrcpynW(nid.szTip, tip, 128); Shell_NotifyIconW(NIM_ADD, &nid);
}
static void trayTip() {
    NOTIFYICONDATAW n; ZeroMemory(&n, sizeof n); n.cbSize = sizeof n; n.hWnd = hwnd; n.uID = 1; n.uFlags = NIF_TIP;
    lstrcpynW(n.szTip, tip, 128); Shell_NotifyIconW(NIM_MODIFY, &n);
}
static void balloon(const wchar_t* t, const wchar_t* msg) {
    NOTIFYICONDATAW n; ZeroMemory(&n, sizeof n); n.cbSize = sizeof n; n.hWnd = hwnd; n.uID = 1;
    n.uFlags = NIF_INFO; n.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    lstrcpynW(n.szInfoTitle, t, 64); lstrcpynW(n.szInfo, msg, 256);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}
static void unregAll() { for (int i = 0; i < 3; i++) UnregisterHotKey(hwnd, HK_CLEAN + i); }
static void regAll() {
    unregAll();
    for (int i = 0; i < 3; i++) hkFail[i] = !RegisterHotKey(hwnd, HK_CLEAN + i, g.hkMod[i] | MOD_NOREPEAT, g.hkVk[i]);
}
static bool visible() { return IsWindowVisible(hwnd) && !IsIconic(hwnd); }
static void inval() { if (visible()) InvalidateRect(hwnd, 0, FALSE); }
static void startAnim() { if (!animOn && visible()) { animOn = true; SetTimer(hwnd, TM_ANIM, 16, 0); } }
static void setTarget() { tgtPct = (float)m.pct; if (!visible()) dispPct = tgtPct; else startAnim(); }

static void goPage(int to) {
    if (capIdx >= 0) { capIdx = -1; regAll(); }
    if (!visible()) { page = to; return; }
    pgFrom = pgAnim ? pgTo : page; pgTo = to; page = to;
    pgStart = GetTickCount64(); pgAnim = true; SetTimer(hwnd, TM_PG, 15, 0); InvalidateRect(hwnd, 0, FALSE);
}
static void showWin() {
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE); else ShowWindow(hwnd, SW_SHOW);
    sample(); dispPct = 0; tgtPct = (float)m.pct; startAnim();
    SetForegroundWindow(hwnd); InvalidateRect(hwnd, 0, FALSE);
}
static void hideWin() {
    if (capIdx >= 0) { capIdx = -1; regAll(); }
    ShowWindow(hwnd, SW_HIDE); trimSelf();
}
static void startClean(int mode, bool fromUI) {
    if (cleaning) return;
    cleaning = true; notifyAfter = !(fromUI && visible()); InterlockedExchange(&g_prog, 0);
    SetTimer(hwnd, TM_PROG, 50, 0); inval();
    HANDLE h = CreateThread(0, 0, cleanThread, (LPVOID)(INT_PTR)mode, 0, 0);
    if (h) CloseHandle(h); else { cleaning = false; KillTimer(hwnd, TM_PROG); }
}
static void restartElevated() {
    wchar_t p[MAX_PATH]; GetModuleFileNameW(0, p, MAX_PATH);
    SHELLEXECUTEINFOW e; ZeroMemory(&e, sizeof e); e.cbSize = sizeof e; e.lpVerb = L"runas"; e.lpFile = p;
    e.lpParameters = L"/wait"; e.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&e)) DestroyWindow(hwnd); // user accepted UAC; old instance exits
}
static void autoCheck() {
    if (cleaning) return;
    ULONGLONG now = GetTickCount64();
    ULONGLONG ref = lastCleanTick ? lastCleanTick : 0;
    if (g.autoClean && (UINT)(m.avail >> 20) < (UINT)g.thr && (!ref || now - ref >= (ULONGLONG)g.coolMin * 60000ULL)) {
        startClean(0, false); return;
    }
    if (g.autoMin > 0) {
        ULONGLONG base = ref > startTick ? ref : startTick;
        if (now - base >= (ULONGLONG)g.autoMin * 60000ULL) startClean(0, false);
    }
}
static int monCount = 0;
static void onMon() {
    sample();
    if (wcscmp(tip, prevTip)) { wcscpy(prevTip, tip); trayTip(); }
    setTarget(); inval();
    if (!visible() && ++monCount >= 10) { monCount = 0; trimSelf(); }
    autoCheck();
}

static void rowClick(int i, int s) {
    const Item& it = items[i];
    switch (it.type) {
    case T_TOG: {
        int* p = togPtr(it.id); *p = !*p;
        if (it.id == 0) setAutostart(*p != 0);
        break; }
    case T_STEP: {
        int dl = s == 1 ? -1 : 1;
        if (it.id == 0) { g.thr += dl * 256; if (g.thr < 256) g.thr = 256; if (g.thr > 16384) g.thr = 16384; }
        else if (it.id == 1) { g.coolMin += dl * 5; if (g.coolMin < 5) g.coolMin = 5; if (g.coolMin > 120) g.coolMin = 120; }
        else if (it.id == 2) { g.autoMin += dl * 15; if (g.autoMin < 0) g.autoMin = 0; if (g.autoMin > 240) g.autoMin = 240; }
        else { g.monSec += dl; if (g.monSec < 1) g.monSec = 1; if (g.monSec > 5) g.monSec = 5; SetTimer(hwnd, TM_MON, g.monSec * 1000, 0); }
        break; }
    case T_MODE: g.mode = s - 1; break;
    case T_HK: capIdx = it.id; unregAll(); SetFocus(hwnd); break;
    case T_BTN: restartElevated(); return;
    }
    saveCfg(); InvalidateRect(hwnd, 0, FALSE);
}

static void trayMenu() {
    HMENU mn = CreatePopupMenu();
    AppendMenuW(mn, MF_STRING, IDM_OPEN, L"Открыть NOVA RAM");
    AppendMenuW(mn, MF_STRING, IDM_QUICK, L"Быстрая очистка");
    AppendMenuW(mn, MF_SEPARATOR, 0, 0);
    AppendMenuW(mn, MF_STRING | (g.autoClean ? MF_CHECKED : 0), IDM_AUTO, L"Автоматическая очистка");
    AppendMenuW(mn, MF_STRING | (g.autostart ? MF_CHECKED : 0), IDM_START, L"Запуск вместе с Windows");
    AppendMenuW(mn, MF_SEPARATOR, 0, 0);
    AppendMenuW(mn, MF_STRING, IDM_EXIT, L"Выход");
    SetMenuDefaultItem(mn, IDM_OPEN, FALSE);
    POINT pt; GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(mn, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, 0);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(mn);
}

static void onDone() {
    cleaning = false; KillTimer(hwnd, TM_PROG);
    lastRes = gres; haveRes = true; lastCleanTick = GetTickCount64();
    sample(); wcscpy(prevTip, tip); trayTip(); setTarget();
    if (notifyAfter && g.notify) {
        wchar_t a[48], b[160];
        if (lastRes.freed > 8LL * 1048576) { fmtS(lastRes.freed, a); swprintf(b, 160, L"%ls освобождено (%ls)", a, modeName[lastRes.mode]); }
        else swprintf(b, 160, L"Заметного прироста нет (%ls). Доступно: %d%% занято", modeName[lastRes.mode], m.pct);
        balloon(L"NOVA RAM — очистка завершена", b);
    }
    inval();
}

// ---------------- window procedure ----------------
static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == wmTaskbar && wmTaskbar) { trayAdd(); return 0; }
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); paint(dc); EndPaint(h, &ps); return 0; }
    case WM_TIMER:
        if (wp == TM_MON) onMon();
        else if (wp == TM_ANIM) {
            float df = tgtPct - dispPct; dispPct += df * 0.3f;
            if (fabsf(df) < 0.2f || !visible()) { dispPct = tgtPct; animOn = false; KillTimer(h, TM_ANIM); }
            inval();
        } else if (wp == TM_PG) {
            if (GetTickCount64() - pgStart >= (ULONGLONG)PG_MS || !visible()) { pgAnim = false; KillTimer(h, TM_PG); }
            InvalidateRect(h, 0, FALSE);
        } else if (wp == TM_PROG) inval();
        else if (wp == TM_TRIM) { KillTimer(h, TM_TRIM); if (!cleaning) trimSelf(); }
        return 0;
    case WM_MOUSEMOVE: {
        int c = hitCode((short)LOWORD(lp), (short)HIWORD(lp));
        if (c != hov) { hov = c; InvalidateRect(h, 0, FALSE); }
        if (!tracking) { TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 }; TrackMouseEvent(&t); tracking = true; }
        return 0; }
    case WM_MOUSELEAVE: tracking = false; if (hov) { hov = 0; InvalidateRect(h, 0, FALSE); } return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && hov) { SetCursor(LoadCursorW(0, IDC_HAND)); return TRUE; }
        break;
    case WM_LBUTTONDOWN: {
        int c = hitCode((short)LOWORD(lp), (short)HIWORD(lp));
        if (capIdx >= 0) { capIdx = -1; regAll(); InvalidateRect(h, 0, FALSE); if (!c) return 0; }
        if (!c) return 0;
        int k = c / 10000, i = (c % 10000) / 100, s = c % 100;
        if (k == 1) goPage(page == PG_MAIN ? PG_SET : PG_MAIN);
        else if (k == 2) { g.mode = i; saveCfg(); InvalidateRect(h, 0, FALSE); }
        else if (k == 3) startClean(g.mode, true);
        else if (k == 4) rowClick(i, s);
        return 0; }
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if (capIdx >= 0) {
            if (wp == VK_ESCAPE) { capIdx = -1; regAll(); InvalidateRect(h, 0, FALSE); return 0; }
            if (wp == VK_SHIFT || wp == VK_CONTROL || wp == VK_MENU || wp == VK_LWIN || wp == VK_RWIN) return 0;
            int mod = 0;
            if (GetKeyState(VK_CONTROL) & 0x8000) mod |= MOD_CONTROL;
            if (GetKeyState(VK_MENU) & 0x8000) mod |= MOD_ALT;
            if (GetKeyState(VK_SHIFT) & 0x8000) mod |= MOD_SHIFT;
            if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) mod |= MOD_WIN;
            if (!mod) return 0; // a modifier is required for a global hotkey
            g.hkMod[capIdx] = mod; g.hkVk[capIdx] = (int)wp; capIdx = -1;
            saveCfg(); regAll(); InvalidateRect(h, 0, FALSE);
            return 0;
        }
        break;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_KEYMENU && capIdx >= 0) return 0;
        break;
    case WM_HOTKEY:
        if (wp == HK_CLEAN) startClean(g.mode, false);
        else if (wp == HK_OPEN) showWin();
        else if (wp == HK_HIDE) hideWin();
        return 0;
    case WM_TRAY:
        if (lp == WM_LBUTTONDBLCLK) showWin();
        else if (lp == WM_RBUTTONUP) trayMenu();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDM_OPEN: showWin(); break;
        case IDM_QUICK: startClean(1, false); break;
        case IDM_AUTO: g.autoClean = !g.autoClean; saveCfg(); inval(); break;
        case IDM_START: g.autostart = !g.autostart; setAutostart(g.autostart != 0); saveCfg(); inval(); break;
        case IDM_EXIT: DestroyWindow(h); break;
        }
        return 0;
    case WM_DONE: onDone(); return 0;
    case WM_SHOW: showWin(); return 0;
    case WM_CLOSE:
        if (g.closeTray) hideWin(); else DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        unregAll(); Shell_NotifyIconW(NIM_DELETE, &nid); PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE, LPSTR, int) {
    hInst = hi;
    const wchar_t* cmd = GetCommandLineW();
    bool startTray = wcsstr(cmd, L"/tray") != 0, waitPrev = wcsstr(cmd, L"/wait") != 0;

    // single instance (after /wait the previous instance may still be shutting down)
    HANDLE mtx = 0;
    for (int tries = 0; tries < (waitPrev ? 24 : 1); tries++) {
        mtx = CreateMutexW(0, TRUE, L"Local\\NOVA_RAM_SINGLE_INSTANCE");
        if (mtx && GetLastError() != ERROR_ALREADY_EXISTS) break;
        if (mtx) { CloseHandle(mtx); mtx = 0; }
        if (waitPrev) Sleep(250);
    }
    if (!mtx) {
        HWND o = FindWindowW(CLS, 0);
        if (o) PostMessageW(o, WM_SHOW, 0, 0);
        return 0;
    }

    HDC sdc = GetDC(0); dpi = GetDeviceCaps(sdc, LOGPIXELSX); ReleaseDC(0, sdc);
    if (dpi < 96) dpi = 96;
    elevated = isElevated();
    initIni(); loadCfg(); saveCfg();
    makeFonts(); sample(); wcscpy(prevTip, tip);
    wmTaskbar = RegisterWindowMessageW(L"TaskbarCreated");
    hIconBig = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    hIconSm = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);

    WNDCLASSEXW wc; ZeroMemory(&wc, sizeof wc);
    wc.cbSize = sizeof wc; wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = CLS;
    wc.hCursor = LoadCursorW(0, IDC_ARROW); wc.hIcon = hIconBig; wc.hIconSm = hIconSm;
    RegisterClassExW(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = { 0, 0, S(400), S(620) }; AdjustWindowRect(&rc, style, FALSE);
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    int x = wa.left + ((wa.right - wa.left) - ww) / 2, y = wa.top + ((wa.bottom - wa.top) - wh) / 2;
    if (y < wa.top) y = wa.top;
    hwnd = CreateWindowExW(0, CLS, L"NOVA RAM", style, x, y, ww, wh, 0, 0, hi, 0);
    if (!hwnd) return 1;

    BOOL on = TRUE; DwmSetWindowAttribute(hwnd, 20, &on, sizeof on);
    COLORREF cap = 0x00000000, txt = 0x00F3F2F2;
    DwmSetWindowAttribute(hwnd, 35, &cap, sizeof cap); DwmSetWindowAttribute(hwnd, 36, &txt, sizeof txt);
    DwmSetWindowAttribute(hwnd, 34, &cap, sizeof cap);

    trayAdd(); regAll();
    startTick = GetTickCount64();
    SetTimer(hwnd, TM_MON, g.monSec * 1000, 0);
    SetTimer(hwnd, TM_TRIM, 4000, 0);

    bool anyFail = hkFail[0] || hkFail[1] || hkFail[2];
    if (anyFail) {
        wchar_t b[200], k[48]; int f = hkFail[0] ? 0 : hkFail[1] ? 1 : 2; fmtHK(g.hkMod[f], g.hkVk[f], k);
        swprintf(b, 200, L"Сочетание %ls занято другим приложением. Измените его в настройках.", k);
        balloon(L"NOVA RAM", b);
    }
    if (!startTray) showWin();

    MSG msg;
    while (GetMessageW(&msg, 0, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    CloseHandle(mtx);
    return 0;
}
