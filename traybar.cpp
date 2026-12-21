// traybar — compact native Windows 11 system-monitor widget + tray icon.
// C++20 / MSVC x64 / Win32 + GDI only.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif

#include <sdkddkver.h>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <iphlpapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <exception>
#include <memory>
#include <vector>

#if !defined(_M_X64) || defined(_M_ARM64EC)
#error "traybar requires an x64 (AMD64) MSVC target"
#endif

namespace {

// ---------------------------------------------------------------------------
// Configuration block
// ---------------------------------------------------------------------------

constexpr wchar_t kWindowClassName[] = L"TraybarWidgetWindowClass";
constexpr wchar_t kWindowTitle[] = L"traybar";
constexpr wchar_t kMutexName[] = L"Local\\TraybarSingleInstanceMutex";
constexpr wchar_t kTaskbarCreatedMessageName[] = L"TaskbarCreated";
constexpr wchar_t kShowWidgetMessageName[] = L"TraybarShowWidgetMessage";

constexpr wchar_t kSettingsDirName[] = L"traybar";
constexpr wchar_t kSettingsFileName[] = L"settings.ini";
constexpr wchar_t kSettingsSection[] = L"window";

constexpr UINT kTrayCallbackMessage = WM_APP + 1;
constexpr UINT kNotifyIconId = 1;
constexpr UINT_PTR kTimerMetrics = 1;
constexpr UINT kTimerIntervalMs = 1000;

constexpr UINT kCmdToggleWidget = 1001;
constexpr UINT kCmdTopmost = 1002;
constexpr UINT kCmdExit = 1003;

constexpr int kFindWindowAttempts = 80;
constexpr DWORD kFindWindowDelayMs = 25;

// Layout is expressed in logical pixels at 96 DPI and scaled by window DPI.
constexpr int kWindowWidth = 332;
constexpr int kWindowHeight = 192;
constexpr int kCornerRadius = 16;
constexpr int kPadX = 20;
constexpr int kHeaderTop = 14;
constexpr int kHeaderHeight = 16;
constexpr int kCpuTop = 42;
constexpr int kCpuRowHeight = 32;
constexpr int kCpuBarTop = 79;
constexpr int kBarHeight = 8;
constexpr int kRamTop = 101;
constexpr int kRamRowHeight = 20;
constexpr int kRamBarTop = 128;
constexpr int kNetTop = 151;
constexpr int kNetRowHeight = 22;
constexpr int kNetLabelReserve = 44;
constexpr int kWindowMargin = 24;

constexpr int kYellowThreshold = 65;
constexpr int kRedThreshold = 85;

// Palette.
constexpr COLORREF kColorPanel = RGB(15, 23, 42);       // #0F172A
constexpr COLORREF kColorBorder = RGB(51, 65, 85);      // #334155
constexpr COLORREF kColorTrack = RGB(35, 48, 70);       // #233046
constexpr COLORREF kColorPrimary = RGB(248, 250, 252);  // #F8FAFC
constexpr COLORREF kColorLabel = RGB(203, 213, 225);    // #CBD5E1
constexpr COLORREF kColorInfo = RGB(226, 232, 240);     // #E2E8F0
constexpr COLORREF kColorHeader = RGB(148, 163, 184);   // #94A3B8
constexpr COLORREF kColorGreen = RGB(52, 211, 153);     // #34D399
constexpr COLORREF kColorCyan = RGB(56, 189, 248);      // #38BDF8
constexpr COLORREF kColorYellow = RGB(251, 191, 36);    // #FBBF24
constexpr COLORREF kColorRed = RGB(248, 113, 113);      // #F87171
constexpr COLORREF kColorNetDown = RGB(125, 211, 252);  // #7DD3FC
constexpr COLORREF kColorNetUp = RGB(110, 231, 183);    // #6EE7B7

constexpr wchar_t kMenuShow[] = L"Показать виджет";
constexpr wchar_t kMenuHide[] = L"Скрыть виджет";
constexpr wchar_t kMenuTopmost[] = L"Поверх всех окон";
constexpr wchar_t kMenuExit[] = L"Выход";

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

bool IsValidGdiObject(HGDIOBJ object) {
    return object != nullptr && object != HGDI_ERROR;
}

int ClampPercent(int value) {
    return std::clamp(value, 0, 100);
}

int PercentToDisplay(double percent) {
    if (!std::isfinite(percent)) {
        return 0;
    }
    const long rounded = std::lround(percent);
    if (rounded <= 0) {
        return 0;
    }
    if (rounded >= 100) {
        return 100;
    }
    return static_cast<int>(rounded);
}

ULONGLONG SaturatingAdd(ULONGLONG a, ULONGLONG b) {
    return (a > MAXULONGLONG - b) ? MAXULONGLONG : (a + b);
}

ULONGLONG FileTimeToUInt64(const FILETIME& value) {
    return (static_cast<ULONGLONG>(value.dwHighDateTime) << 32) |
           static_cast<ULONGLONG>(value.dwLowDateTime);
}

void FormatRate(double bytesPerSecond, wchar_t* buffer, size_t bufferCount) {
    if (buffer == nullptr || bufferCount == 0) {
        return;
    }
    buffer[0] = L'\0';
    if (!std::isfinite(bytesPerSecond) || bytesPerSecond <= 0.0) {
        _snwprintf_s(buffer, bufferCount, _TRUNCATE, L"0 B/s");
        return;
    }
    if (bytesPerSecond < 1024.0) {
        const auto whole = static_cast<unsigned long long>(bytesPerSecond);
        _snwprintf_s(buffer, bufferCount, _TRUNCATE, L"%llu B/s", whole);
    } else if (bytesPerSecond < 1024.0 * 1024.0) {
        _snwprintf_s(buffer, bufferCount, _TRUNCATE, L"%.1f KB/s", bytesPerSecond / 1024.0);
    } else {
        _snwprintf_s(buffer, bufferCount, _TRUNCATE, L"%.1f MB/s", bytesPerSecond / (1024.0 * 1024.0));
    }
}

void DrawTextLine(HDC dc, HFONT font, COLORREF color, const wchar_t* text, const RECT& rect, UINT format) {
    if (dc == nullptr || font == nullptr || text == nullptr) {
        return;
    }
    HGDIOBJ oldFont = SelectObject(dc, font);
    if (!IsValidGdiObject(oldFont)) {
        return;
    }
    SetTextColor(dc, color);
    RECT target = rect;
    // DrawTextW does not modify the string unless DT_MODIFYSTRING is passed.
    DrawTextW(dc, const_cast<LPWSTR>(text), -1, &target,
              format | DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, oldFont);
}

// ---------------------------------------------------------------------------
// DPI awareness and single-instance activation
// ---------------------------------------------------------------------------

void EnablePerMonitorDpiAwareness() {
    if (SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        return;
    }
    if (GetLastError() == ERROR_ACCESS_DENIED) {
        return;  // Already set for this process (for example by a manifest).
    }
    // V2 unavailable: stay per-monitor with V1 instead of dropping to system-aware.
    if (SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE)) {
        return;
    }
    if (GetLastError() == ERROR_ACCESS_DENIED) {
        return;
    }
    // Last-resort fallback for hosts that know neither per-monitor context.
    SetProcessDPIAware();
}

bool NotifyExistingInstance() {
    const UINT showMessage = RegisterWindowMessageW(kShowWidgetMessageName);
    if (showMessage == 0) {
        return false;
    }

    for (int attempt = 0; attempt < kFindWindowAttempts; ++attempt) {
        HWND existing = FindWindowW(kWindowClassName, nullptr);
        if (existing != nullptr) {
            // Grant foreground rights only to the process that owns the widget
            // (and only right before asking it to raise itself).
            DWORD ownerPid = 0;
            GetWindowThreadProcessId(existing, &ownerPid);
            if (ownerPid != 0) {
                AllowSetForegroundWindow(ownerPid);
            }

            DWORD_PTR result = 0;
            if (SendMessageTimeoutW(existing, showMessage, 0, 0,
                                    SMTO_ABORTIFHUNG | SMTO_NORMAL, 2000, &result) != 0) {
                return true;
            }
            // One retry covers a first instance that is still finishing startup or
            // was briefly busy. Never force visibility from this process: doing so
            // would bypass the owner's m_visible/settings state.
            Sleep(50);
            if (SendMessageTimeoutW(existing, showMessage, 0, 0,
                                    SMTO_ABORTIFHUNG | SMTO_NORMAL, 2000, &result) != 0) {
                return true;
            }
            return false;
        }
        Sleep(kFindWindowDelayMs);
    }
    return false;
}

enum class MutexAcquireResult {
    Acquired,
    AlreadyExists,
    Failed,
};

// Attempts to become the single owner of the per-session mutex. ERROR_ACCESS_DENIED
// means another instance owns it in a different security context.
MutexAcquireResult TryAcquireInstanceMutex(HANDLE& mutex) {
    mutex = nullptr;
    SetLastError(0);
    HANDLE handle = CreateMutexW(nullptr, FALSE, kMutexName);
    if (handle == nullptr) {
        return (GetLastError() == ERROR_ACCESS_DENIED) ? MutexAcquireResult::AlreadyExists
                                                       : MutexAcquireResult::Failed;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(handle);
        return MutexAcquireResult::AlreadyExists;
    }
    mutex = handle;
    return MutexAcquireResult::Acquired;
}

// ---------------------------------------------------------------------------
// Monitor / settings / window-region helpers
// ---------------------------------------------------------------------------

struct MonitorVisibilityQuery {
    RECT rect;
    bool visible;
};

BOOL CALLBACK MonitorVisibilityProc(HMONITOR, HDC, LPRECT monitorRect, LPARAM lParam) {
    auto* query = reinterpret_cast<MonitorVisibilityQuery*>(lParam);
    RECT overlap{};
    if (IntersectRect(&overlap, &query->rect, monitorRect)) {
        if ((overlap.right - overlap.left) >= 32 && (overlap.bottom - overlap.top) >= 32) {
            query->visible = true;
            return FALSE;
        }
    }
    return TRUE;
}

bool IsRectVisibleOnAnyMonitor(const RECT& rect) {
    MonitorVisibilityQuery query{rect, false};
    EnumDisplayMonitors(nullptr, nullptr, MonitorVisibilityProc, reinterpret_cast<LPARAM>(&query));
    return query.visible;
}

bool GetPrimaryWorkArea(RECT& workArea);

BOOL CALLBACK PrimaryMonitorProc(HMONITOR monitor, HDC, LPRECT, LPARAM lParam) {
    auto* primary = reinterpret_cast<HMONITOR*>(lParam);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info) && (info.dwFlags & MONITORINFOF_PRIMARY) != 0) {
        *primary = monitor;
        return FALSE;
    }
    return TRUE;
}

HMONITOR GetPrimaryMonitor() {
    HMONITOR primary = nullptr;
    EnumDisplayMonitors(nullptr, nullptr, PrimaryMonitorProc, reinterpret_cast<LPARAM>(&primary));
    if (primary == nullptr) {
        primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    }
    return primary;
}

using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, MONITOR_DPI_TYPE, UINT*, UINT*);

// Resolves the effective DPI of an arbitrary monitor without linking Shcore.
// Returns 0 when the API is unavailable so callers can fall back to 96.
UINT GetMonitorDpi(HMONITOR monitor) {
    if (monitor == nullptr) {
        return 0;
    }
    static const GetDpiForMonitorFn getDpiForMonitor = []() -> GetDpiForMonitorFn {
        HMODULE shcore = GetModuleHandleW(L"shcore.dll");
        if (shcore == nullptr) {
            shcore = LoadLibraryW(L"shcore.dll");
        }
        return (shcore != nullptr)
                   ? reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor"))
                   : nullptr;
    }();
    if (getDpiForMonitor == nullptr) {
        return 0;
    }
    UINT dpiX = 0;
    UINT dpiY = 0;
    if (SUCCEEDED(getDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX > 0) {
        return dpiX;
    }
    return 0;
}

int ScaleForDpi(int logicalPixels, UINT dpi) {
    return MulDiv(logicalPixels, static_cast<int>(dpi == 0 ? 96 : dpi), 96);
}

// Pulls a rectangle fully inside the work area of the monitor it overlaps most.
// A saved position can point at a monitor that was since unplugged or rearranged,
// and "visible enough to pass the 32x32 test" still means half the widget hangs
// off the screen edge.
RECT ClampRectToNearestWorkArea(const RECT& rect) {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    const HMONITOR monitor = MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST);
    RECT work{};
    if (monitor != nullptr && GetMonitorInfoW(monitor, &info)) {
        work = info.rcWork;
    } else if (!GetPrimaryWorkArea(work)) {
        return rect;
    }
    if (work.right <= work.left || work.bottom <= work.top) {
        return rect;
    }
    const int rectWidth = rect.right - rect.left;
    const int rectHeight = rect.bottom - rect.top;
    int x = rect.left;
    int y = rect.top;
    if (x + rectWidth > work.right) {
        x = work.right - rectWidth;
    }
    if (y + rectHeight > work.bottom) {
        y = work.bottom - rectHeight;
    }
    // A widget wider than the work area pins to the top-left corner instead of
    // sliding off the opposite edge.
    if (x < work.left) {
        x = work.left;
    }
    if (y < work.top) {
        y = work.top;
    }
    return RECT{x, y, x + rectWidth, y + rectHeight};
}

bool GetPrimaryWorkArea(RECT& workArea) {
    const HMONITOR primary = GetPrimaryMonitor();
    if (primary != nullptr) {
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(primary, &info) &&
            info.rcWork.right > info.rcWork.left && info.rcWork.bottom > info.rcWork.top) {
            workArea = info.rcWork;
            return true;
        }
    }
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0) &&
        workArea.right > workArea.left && workArea.bottom > workArea.top) {
        return true;
    }
    workArea = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    return (workArea.right > workArea.left && workArea.bottom > workArea.top);
}

// ---------------------------------------------------------------------------
// Programmatic tray icon (GDI -> 32bpp DIB + mask -> CreateIconIndirect)
// ---------------------------------------------------------------------------

bool IsInsideRoundedRect(double x, double y, double left, double top, double right, double bottom, double radius) {
    if (x < left || x > right || y < top || y > bottom) {
        return false;
    }
    radius = std::clamp(radius, 0.0, std::min((right - left) * 0.5, (bottom - top) * 0.5));
    double closestX = x;
    if (closestX < left + radius) {
        closestX = left + radius;
    } else if (closestX > right - radius) {
        closestX = right - radius;
    }
    double closestY = y;
    if (closestY < top + radius) {
        closestY = top + radius;
    } else if (closestY > bottom - radius) {
        closestY = bottom - radius;
    }
    const double dx = x - closestX;
    const double dy = y - closestY;
    return (dx * dx + dy * dy) <= (radius * radius);
}

void FillRoundedRectGdi(HDC dc, int left, int top, int right, int bottom, int ellipse, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    if (brush == nullptr) {
        return;
    }
    HGDIOBJ oldBrush = SelectObject(dc, brush);
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    if (IsValidGdiObject(oldBrush) && IsValidGdiObject(oldPen)) {
        RoundRect(dc, left, top, right, bottom, ellipse, ellipse);
    }
    if (IsValidGdiObject(oldPen)) {
        SelectObject(dc, oldPen);
    }
    if (IsValidGdiObject(oldBrush)) {
        SelectObject(dc, oldBrush);
    }
    DeleteObject(brush);
}

HICON CreateTrayIconProgrammatic() {
    // Render at the shell's small-icon size for the current DPI instead of
    // scaling a fixed 32 px icon down on 100-175% displays.
    int iconSize = GetSystemMetrics(SM_CXSMICON);
    if (iconSize < 16 || iconSize > 32) {
        iconSize = 32;
    }
    const int kSize = iconSize;
    const auto S = [kSize](int logical) {
        return std::max(1, MulDiv(logical, kSize, 32));
    };
    const double cornerRadius = static_cast<double>(kSize) * 8.0 / 32.0;

    BITMAPINFO colorInfo{};
    colorInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    colorInfo.bmiHeader.biWidth = kSize;
    colorInfo.bmiHeader.biHeight = -kSize;  // top-down
    colorInfo.bmiHeader.biPlanes = 1;
    colorInfo.bmiHeader.biBitCount = 32;
    colorInfo.bmiHeader.biCompression = BI_RGB;

    void* colorBits = nullptr;
    HBITMAP colorBitmap = CreateDIBSection(nullptr, &colorInfo, DIB_RGB_COLORS, &colorBits, nullptr, 0);
    if (colorBitmap == nullptr || colorBits == nullptr) {
        if (colorBitmap != nullptr) {
            DeleteObject(colorBitmap);
        }
        return nullptr;
    }

    HDC dc = CreateCompatibleDC(nullptr);
    if (dc == nullptr) {
        DeleteObject(colorBitmap);
        return nullptr;
    }
    HGDIOBJ previousBitmap = SelectObject(dc, colorBitmap);
    if (!IsValidGdiObject(previousBitmap)) {
        DeleteDC(dc);
        DeleteObject(colorBitmap);
        return nullptr;
    }

    // GDI artwork: dark rounded tile, cyan border, three rising signal bars.
    RECT full{0, 0, kSize, kSize};
    FillRect(dc, &full, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    FillRoundedRectGdi(dc, 0, 0, kSize, kSize, S(16), kColorPanel);

    HPEN borderPen = CreatePen(PS_SOLID, S(2), kColorCyan);
    if (borderPen != nullptr) {
        HGDIOBJ oldPen = SelectObject(dc, borderPen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        if (IsValidGdiObject(oldPen) && IsValidGdiObject(oldBrush)) {
            RoundRect(dc, S(1), S(1), kSize - S(1), kSize - S(1), S(14), S(14));
        }
        if (IsValidGdiObject(oldBrush)) {
            SelectObject(dc, oldBrush);
        }
        if (IsValidGdiObject(oldPen)) {
            SelectObject(dc, oldPen);
        }
        DeleteObject(borderPen);
    }

    constexpr int kBarCount = 3;
    const int barX[kBarCount] = {S(8), S(14), S(20)};
    const int barTop[kBarCount] = {S(17), S(12), S(7)};
    const int barWidth = S(4);
    const int barBottom = S(24);
    const int barEllipse = S(4);
    const COLORREF barColors[kBarCount] = {kColorGreen, kColorCyan, kColorYellow};
    for (int i = 0; i < kBarCount; ++i) {
        FillRoundedRectGdi(dc, barX[i], barTop[i], barX[i] + barWidth, barBottom, barEllipse, barColors[i]);
    }

    // Put the DIB back into the state it had before selection.
    SelectObject(dc, previousBitmap);
    DeleteDC(dc);

    // Flush batched GDI operations before touching DIB bits directly.
    GdiFlush();

    // GDI leaves the alpha byte at zero. The icon uses binary alpha, so it is
    // valid under both straight and premultiplied interpretation.
    auto* pixels = static_cast<std::uint8_t*>(colorBits);
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const bool inside = IsInsideRoundedRect(x + 0.5, y + 0.5, 0.0, 0.0,
                                                     static_cast<double>(kSize),
                                                     static_cast<double>(kSize), cornerRadius);
            pixels[(y * kSize + x) * 4 + 3] = inside ? 255u : 0u;
        }
    }

    // AND mask: 1 = transparent, 0 = opaque. BITMAPINFO only reserves one
    // RGBQUAD, while a 1bpp DIB with biClrUsed == 0 uses two palette entries.
    struct MaskBitmapInfo {
        BITMAPINFOHEADER header;
        RGBQUAD colors[2];
    };
    MaskBitmapInfo maskInfo{};
    maskInfo.header.biSize = sizeof(BITMAPINFOHEADER);
    maskInfo.header.biWidth = kSize;
    maskInfo.header.biHeight = -kSize;
    maskInfo.header.biPlanes = 1;
    maskInfo.header.biBitCount = 1;
    maskInfo.header.biCompression = BI_RGB;
    maskInfo.colors[0] = RGBQUAD{0, 0, 0, 0};
    maskInfo.colors[1] = RGBQUAD{255, 255, 255, 0};

    void* maskBits = nullptr;
    HBITMAP maskBitmap = CreateDIBSection(nullptr, reinterpret_cast<BITMAPINFO*>(&maskInfo),
                                          DIB_RGB_COLORS, &maskBits, nullptr, 0);
    if (maskBitmap == nullptr || maskBits == nullptr) {
        if (maskBitmap != nullptr) {
            DeleteObject(maskBitmap);
        }
        DeleteObject(colorBitmap);
        return nullptr;
    }

    const int maskStride = ((kSize + 31) / 32) * 4;
    auto* mask = static_cast<std::uint8_t*>(maskBits);
    ZeroMemory(mask, static_cast<size_t>(maskStride * kSize));
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const bool inside = IsInsideRoundedRect(x + 0.5, y + 0.5, 0.0, 0.0,
                                                     static_cast<double>(kSize),
                                                     static_cast<double>(kSize), cornerRadius);
            if (!inside) {
                mask[y * maskStride + (x / 8)] |= static_cast<std::uint8_t>(0x80u >> (x % 8));
            }
        }
    }

    ICONINFO iconInfo{};
    iconInfo.fIcon = TRUE;
    iconInfo.hbmMask = maskBitmap;
    iconInfo.hbmColor = colorBitmap;
    HICON icon = CreateIconIndirect(&iconInfo);

    DeleteObject(maskBitmap);
    DeleteObject(colorBitmap);
    return icon;
}

// ---------------------------------------------------------------------------
// Application object
// ---------------------------------------------------------------------------

struct NetworkBaseline {
    ULONGLONG luid = 0;
    ULONGLONG inOctets = 0;
    ULONGLONG outOctets = 0;
};

struct MibTableDeleter {
    void operator()(MIB_IF_TABLE2* table) const noexcept {
        if (table != nullptr) {
            FreeMibTable(table);
        }
    }
};

class TraybarApp {
public:
    explicit TraybarApp(HINSTANCE instance) : m_instance(instance) {}
    ~TraybarApp();

    TraybarApp(const TraybarApp&) = delete;
    TraybarApp& operator=(const TraybarApp&) = delete;

    int Run();

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    // Startup / shutdown.
    bool RegisterWindowClass();
    bool CreateMainWindow();
    bool InitializeUi();
    void CreateTrayIconResource();
    void ReleaseResources();
    void Shutdown();

    // Settings.
    bool EnsureSettingsPath();
    void LoadSettings();
    bool SaveSettings();
    bool ReadSettingsInt(const wchar_t* key, int& value) const;
    bool ReadSettingsBool(const wchar_t* key, bool defaultValue) const;

    // DPI and layout.
    int Scale(int logicalPixels) const;
    void OnDpiChanged(UINT newDpi, const RECT* suggestedRect);
    void UpdateWindowRegion(int width, int height);
    RECT ComputeInitialRect(UINT& dpi) const;

    // Fonts and drawing objects.
    bool RebuildFonts();
    void DestroyFonts();
    bool CreateDrawingObjects();
    void DestroyDrawingObjects();
    HFONT CreateUiFont(int logicalHeight, int weight, const wchar_t* face) const;

    // Painting.
    void OnPaint();
    bool EnsureBackBuffer(HDC referenceDc, int width, int height);
    void DestroyBackBuffer();
    void DrawScene(HDC dc, int width, int height) const;
    void DrawBar(HDC dc, int x, int y, int width, int height, int percent, HBRUSH calmBrush) const;
    HBRUSH PickLoadBrush(int percent, HBRUSH calmBrush) const;

    // Metrics and tray.
    void OnTimer();
    void SampleMetrics();
    void RefreshTooltipText();
    NOTIFYICONDATAW MakeTrayData(UINT flags) const;
    bool AddTrayIcon();
    bool UpdateTrayTooltip();
    void RemoveTrayIcon();
    void OnTaskbarCreated();
    void OnTrayCallback(WPARAM wParam, LPARAM lParam);
    void ShowTrayMenu();

    // Window state.
    void OnShowRequest();
    void ShowWidget(bool activate);
    void HideWidget();
    void ToggleWidget();
    void SetTopmost(bool enable);

    // Mouse drag.
    void OnLButtonDown();
    void OnMouseMove();
    void OnLButtonUp();

    HINSTANCE m_instance = nullptr;
    HWND m_hwnd = nullptr;
    UINT m_dpi = 96;
    UINT m_taskbarCreatedMessage = 0;
    UINT m_showWidgetMessage = 0;
    bool m_classRegistered = false;
    bool m_resourcesReleased = false;
    bool m_initialized = false;
    bool m_pendingShowRequest = false;

    // Settings.
    wchar_t m_settingsPath[1024] = {};
    bool m_visible = true;
    bool m_topmost = true;
    bool m_hasSavedPosition = false;
    int m_savedX = 0;
    int m_savedY = 0;

    // Tray icon.
    HICON m_trayIcon = nullptr;
    bool m_trayIconOwned = false;
    bool m_trayAdded = false;
    bool m_timerActive = false;
    wchar_t m_tooltip[128] = L"traybar";

    // CPU metrics.
    bool m_hasCpuBaseline = false;
    ULONGLONG m_prevIdle = 0;
    ULONGLONG m_prevKernel = 0;
    ULONGLONG m_prevUser = 0;
    double m_cpuPercent = 0.0;
    int m_cpuDisplayPercent = 0;

    // RAM metrics.
    ULONGLONG m_ramTotalBytes = 0;
    ULONGLONG m_ramUsedBytes = 0;
    int m_ramPercent = 0;

    // Network metrics. Baselines are tracked per interface (LUID) so that
    // disappearing/reappearing adapters cannot cause a false traffic spike.
    bool m_hasNetBaseline = false;
    std::vector<NetworkBaseline> m_netBaselines;
    LARGE_INTEGER m_netBaselineCounter{};
    LARGE_INTEGER m_qpcFrequency{};
    double m_netDownBytesPerSecond = 0.0;
    double m_netUpBytesPerSecond = 0.0;

    // GDI objects owned by the app.
    HFONT m_fontHeader = nullptr;
    HFONT m_fontLabel = nullptr;
    HFONT m_fontValue = nullptr;
    HFONT m_fontInfo = nullptr;
    HBRUSH m_brPanel = nullptr;
    HBRUSH m_brTrack = nullptr;
    HBRUSH m_brGreen = nullptr;
    HBRUSH m_brCyan = nullptr;
    HBRUSH m_brYellow = nullptr;
    HBRUSH m_brRed = nullptr;
    HPEN m_penBorder = nullptr;

    HDC m_memDC = nullptr;
    HBITMAP m_memBitmap = nullptr;
    HGDIOBJ m_memOldBitmap = nullptr;
    int m_backBufferWidth = 0;
    int m_backBufferHeight = 0;

    // Interaction state.
    bool m_dragging = false;
    bool m_dragMoved = false;
    int m_dragOffsetX = 0;
    int m_dragOffsetY = 0;
    bool m_menuOpen = false;
    bool m_cleanedUp = false;
};

TraybarApp::~TraybarApp() {
    Shutdown();
}

// ---------------------------------------------------------------------------
// Entry / lifecycle
// ---------------------------------------------------------------------------

int TraybarApp::Run() {
    m_taskbarCreatedMessage = RegisterWindowMessageW(kTaskbarCreatedMessageName);
    m_showWidgetMessage = RegisterWindowMessageW(kShowWidgetMessageName);
    if (m_taskbarCreatedMessage == 0 || m_showWidgetMessage == 0) {
        OutputDebugStringW(L"traybar: RegisterWindowMessageW failed; tray recovery or second-instance show may be unavailable\n");
    }

    LoadSettings();

    if (!RegisterWindowClass()) {
        OutputDebugStringW(L"traybar: RegisterClassExW failed\n");
        Shutdown();
        return 1;
    }
    CreateTrayIconResource();
    if (!CreateMainWindow()) {
        OutputDebugStringW(L"traybar: CreateWindowExW failed\n");
        Shutdown();
        return 1;
    }
    if (!InitializeUi()) {
        OutputDebugStringW(L"traybar: UI initialization failed\n");
        if (m_hwnd != nullptr) {
            DestroyWindow(m_hwnd);  // triggers WM_DESTROY -> ReleaseResources + PostQuitMessage
        }
        Shutdown();
        return 1;
    }

    MSG message{};
    int exitCode = 0;
    for (;;) {
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result == -1) {
            exitCode = 1;
            break;
        }
        if (result == 0) {
            exitCode = static_cast<int>(message.wParam);
            break;
        }
        try {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        } catch (const std::exception&) {
            OutputDebugStringW(L"traybar: exception escaped window procedure\n");
            exitCode = 1;
            break;
        }
    }

    Shutdown();
    return exitCode;
}

LRESULT CALLBACK TraybarApp::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* app = static_cast<TraybarApp*>(createStruct->lpCreateParams);
        if (app != nullptr) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
            app->m_hwnd = hwnd;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    auto* app = reinterpret_cast<TraybarApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (app != nullptr) {
        return app->HandleMessage(hwnd, message, wParam, lParam);
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT TraybarApp::HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (m_showWidgetMessage != 0 && message == m_showWidgetMessage) {
        OnShowRequest();
        return 0;
    }
    if (m_taskbarCreatedMessage != 0 && message == m_taskbarCreatedMessage) {
        OnTaskbarCreated();
        return 0;
    }

    switch (message) {
    case WM_SIZE: {
        const int width = static_cast<int>(LOWORD(lParam));
        const int height = static_cast<int>(HIWORD(lParam));
        if (width > 0 && height > 0) {
            UpdateWindowRegion(width, height);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_DPICHANGED:
        OnDpiChanged(static_cast<UINT>(LOWORD(wParam)), reinterpret_cast<const RECT*>(lParam));
        return 0;
    case WM_ERASEBKGND:
        return 1;  // WM_PAINT paints the complete buffered frame.
    case WM_PAINT:
        OnPaint();
        return 0;
    case WM_TIMER:
        if (static_cast<UINT_PTR>(wParam) == kTimerMetrics) {
            OnTimer();
            return 0;
        }
        break;
    case kTrayCallbackMessage:
        OnTrayCallback(wParam, lParam);
        return 0;
    case WM_LBUTTONDOWN:
        OnLButtonDown();
        return 0;
    case WM_MOUSEMOVE:
        OnMouseMove();
        return 0;
    case WM_LBUTTONUP:
        OnLButtonUp();
        return 0;
    case WM_CAPTURECHANGED:
        if (m_dragging) {
            m_dragging = false;
            if (m_dragMoved) {
                m_dragMoved = false;
                SaveSettings();
            }
        }
        return 0;
    case WM_CLOSE:
        SaveSettings();
        if (!DestroyWindow(hwnd)) {
            OutputDebugStringW(L"traybar: DestroyWindow failed on WM_CLOSE\n");
        }
        return 0;
    case WM_ENDSESSION:
        if (wParam != 0) {
            SaveSettings();
            if (!DestroyWindow(hwnd)) {
                OutputDebugStringW(L"traybar: DestroyWindow failed on WM_ENDSESSION\n");
            }
        }
        return 0;
    case WM_DESTROY:
        ReleaseResources();
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        m_hwnd = nullptr;
        return DefWindowProcW(hwnd, message, wParam, lParam);
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool TraybarApp::RegisterWindowClass() {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = &TraybarApp::WindowProc;
    windowClass.hInstance = m_instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = nullptr;
    windowClass.lpszClassName = kWindowClassName;

    if (!RegisterClassExW(&windowClass)) {
        return false;
    }
    m_classRegistered = true;
    return true;
}

bool TraybarApp::CreateMainWindow() {
    const DWORD exStyle = WS_EX_TOOLWINDOW | (m_topmost ? WS_EX_TOPMOST : 0);
    m_hwnd = CreateWindowExW(exStyle, kWindowClassName, kWindowTitle, WS_POPUP,
                             0, 0, kWindowWidth, kWindowHeight,
                             nullptr, nullptr, m_instance, this);
    if (m_hwnd == nullptr) {
        return false;
    }

    // UIPI would otherwise drop these registered (> WM_USER) messages when this
    // process runs elevated and Explorer / the second instance runs at medium IL.
    if (m_taskbarCreatedMessage != 0 &&
        !ChangeWindowMessageFilterEx(m_hwnd, m_taskbarCreatedMessage, MSGFLT_ALLOW, nullptr)) {
        OutputDebugStringW(L"traybar: ChangeWindowMessageFilterEx(TaskbarCreated) failed\n");
    }
    if (m_showWidgetMessage != 0 &&
        !ChangeWindowMessageFilterEx(m_hwnd, m_showWidgetMessage, MSGFLT_ALLOW, nullptr)) {
        OutputDebugStringW(L"traybar: ChangeWindowMessageFilterEx(show) failed\n");
    }
    return true;
}

void TraybarApp::CreateTrayIconResource() {
    m_trayIcon = CreateTrayIconProgrammatic();
    m_trayIconOwned = (m_trayIcon != nullptr);
    if (m_trayIcon == nullptr) {
        // Fallback: shared system icon; must not be passed to DestroyIcon.
        m_trayIcon = LoadIconW(nullptr, IDI_APPLICATION);
        m_trayIconOwned = false;
    }
}

bool TraybarApp::InitializeUi() {
    // Pick the DPI of the monitor that will actually host the window (the saved
    // position's monitor or the primary one) before scaling fonts and layout.
    UINT dpi = 96;
    const RECT initial = ComputeInitialRect(dpi);
    m_dpi = dpi;

    const bool fontsOk = RebuildFonts();
    const bool objectsOk = CreateDrawingObjects();
    if (!fontsOk || !objectsOk) {
        OutputDebugStringW(L"traybar: failed to create GDI resources\n");
        return false;
    }

    if (!QueryPerformanceFrequency(&m_qpcFrequency) || m_qpcFrequency.QuadPart <= 0) {
        m_qpcFrequency.QuadPart = 0;
    }

    const int width = initial.right - initial.left;
    const int height = initial.bottom - initial.top;

    UINT flags = SWP_NOACTIVATE;
    if (m_visible) {
        flags |= SWP_SHOWWINDOW;
    }
    if (!SetWindowPos(m_hwnd, m_topmost ? HWND_TOPMOST : HWND_TOP,
                      initial.left, initial.top, width, height, flags)) {
        return false;
    }

    // The placed rect may differ from the stored one (clamped onto a monitor that
    // actually exists, or adjusted by WM_DPICHANGED), so keep the cached
    // coordinates in sync with the real window.
    RECT placed{};
    if (GetWindowRect(m_hwnd, &placed)) {
        m_savedX = placed.left;
        m_savedY = placed.top;
    } else {
        m_savedX = initial.left;
        m_savedY = initial.top;
    }
    m_hasSavedPosition = true;

    // WM_SIZE normally updates the region; a direct refresh also covers a no-op move.
    RECT client{};
    if (GetClientRect(m_hwnd, &client)) {
        UpdateWindowRegion(client.right - client.left, client.bottom - client.top);
    }

    // First sample only establishes CPU/network baselines; RAM is read immediately.
    SampleMetrics();
    AddTrayIcon();  // If Explorer is not ready, the timer retries once per second.

    if (SetTimer(m_hwnd, kTimerMetrics, kTimerIntervalMs, nullptr) == 0) {
        return false;
    }
    m_timerActive = true;
    m_initialized = true;

    InvalidateRect(m_hwnd, nullptr, FALSE);
    if (m_pendingShowRequest) {
        m_pendingShowRequest = false;
        OnShowRequest();
    }
    return true;
}

void TraybarApp::ReleaseResources() {
    if (m_resourcesReleased) {
        return;
    }
    m_resourcesReleased = true;

    if (m_hwnd != nullptr && m_timerActive) {
        KillTimer(m_hwnd, kTimerMetrics);
        m_timerActive = false;
    }
    if (m_hwnd != nullptr) {
        RemoveTrayIcon();
    } else {
        m_trayAdded = false;
    }
    if (m_trayIconOwned && m_trayIcon != nullptr) {
        DestroyIcon(m_trayIcon);
    }
    m_trayIcon = nullptr;
    m_trayIconOwned = false;

    DestroyBackBuffer();
    DestroyFonts();
    DestroyDrawingObjects();
}

void TraybarApp::Shutdown() {
    if (m_cleanedUp) {
        return;
    }
    m_cleanedUp = true;

    // UnregisterClassW fails with ERROR_CLASS_HAS_WINDOWS while a window of the
    // class still exists, so tear down any surviving window first.
    if (m_hwnd != nullptr) {
        if (!DestroyWindow(m_hwnd)) {
            OutputDebugStringW(L"traybar: DestroyWindow failed in Shutdown\n");
        }
    }
    ReleaseResources();
    if (m_classRegistered) {
        if (!UnregisterClassW(kWindowClassName, m_instance)) {
            OutputDebugStringW(L"traybar: UnregisterClassW failed\n");
        }
        m_classRegistered = false;
    }
}

// ---------------------------------------------------------------------------
// Settings (%APPDATA%\traybar\settings.ini)
// ---------------------------------------------------------------------------

bool TraybarApp::EnsureSettingsPath() {
    if (m_settingsPath[0] != L'\0') {
        return true;
    }

    // Prefer the environment variable (supports long profile paths) and keep
    // SHGetFolderPathW as the documented fallback.
    wchar_t appData[1024] = {};
    const DWORD length = GetEnvironmentVariableW(L"APPDATA", appData, ARRAYSIZE(appData));
    if (length == 0 || length >= ARRAYSIZE(appData)) {
        appData[0] = L'\0';
        const HRESULT hr = SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appData);
        if (FAILED(hr) || appData[0] == L'\0') {
            OutputDebugStringW(L"traybar: cannot resolve APPDATA\n");
            return false;
        }
    }

    size_t appDataLength = wcslen(appData);
    while (appDataLength > 0 && (appData[appDataLength - 1] == L'\\' || appData[appDataLength - 1] == L'/')) {
        appData[--appDataLength] = L'\0';
    }
    if (appDataLength == 0) {
        return false;
    }

    wchar_t directory[1024] = {};
    if (_snwprintf_s(directory, ARRAYSIZE(directory), _TRUNCATE, L"%ls\\%ls", appData, kSettingsDirName) < 0) {
        OutputDebugStringW(L"traybar: settings directory path is too long\n");
        return false;
    }

    if (!CreateDirectoryW(directory, nullptr)) {
        const DWORD error = GetLastError();
        const DWORD attributes = GetFileAttributesW(directory);
        if (error != ERROR_ALREADY_EXISTS || attributes == INVALID_FILE_ATTRIBUTES ||
            (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            OutputDebugStringW(L"traybar: cannot create settings directory\n");
            return false;
        }
    }

    if (_snwprintf_s(m_settingsPath, ARRAYSIZE(m_settingsPath), _TRUNCATE,
                     L"%ls\\%ls", directory, kSettingsFileName) < 0) {
        m_settingsPath[0] = L'\0';
        OutputDebugStringW(L"traybar: settings file path is too long\n");
        return false;
    }
    return true;
}

bool TraybarApp::ReadSettingsInt(const wchar_t* key, int& value) const {
    wchar_t buffer[64] = {};
    const DWORD copied = GetPrivateProfileStringW(kSettingsSection, key, L"", buffer,
                                                  ARRAYSIZE(buffer), m_settingsPath);
    if (copied == 0 || copied >= ARRAYSIZE(buffer) - 1 || buffer[0] == L'\0') {
        return false;
    }
    wchar_t* end = nullptr;
    const long parsed = wcstol(buffer, &end, 10);
    if (end == buffer) {
        return false;
    }
    while (*end == L' ' || *end == L'\t' || *end == L'\r' || *end == L'\n') {
        ++end;
    }
    if (*end != L'\0' || parsed < -1000000L || parsed > 1000000L) {
        return false;
    }
    value = static_cast<int>(parsed);
    return true;
}

bool TraybarApp::ReadSettingsBool(const wchar_t* key, bool defaultValue) const {
    wchar_t buffer[16] = {};
    const DWORD copied = GetPrivateProfileStringW(kSettingsSection, key, L"", buffer,
                                                  ARRAYSIZE(buffer), m_settingsPath);
    if (copied == 0 || copied >= ARRAYSIZE(buffer) - 1) {
        return defaultValue;
    }

    wchar_t* begin = buffer;
    while (*begin == L' ' || *begin == L'\t' || *begin == L'\r' || *begin == L'\n') {
        ++begin;
    }
    wchar_t* end = begin + wcslen(begin);
    while (end > begin && (end[-1] == L' ' || end[-1] == L'\t' ||
                           end[-1] == L'\r' || end[-1] == L'\n')) {
        --end;
    }
    if (end - begin == 1) {
        if (*begin == L'1') {
            return true;
        }
        if (*begin == L'0') {
            return false;
        }
    }
    // Missing or malformed value: use the documented default.
    return defaultValue;
}

void TraybarApp::LoadSettings() {
    // First-run defaults: visible, topmost, no saved position.
    m_visible = true;
    m_topmost = true;
    m_hasSavedPosition = false;
    m_savedX = 0;
    m_savedY = 0;

    if (!EnsureSettingsPath()) {
        return;
    }
    if (GetFileAttributesW(m_settingsPath) == INVALID_FILE_ATTRIBUTES) {
        return;
    }

    m_visible = ReadSettingsBool(L"visible", true);
    m_topmost = ReadSettingsBool(L"topmost", true);

    int x = 0;
    int y = 0;
    if (ReadSettingsInt(L"x", x) && ReadSettingsInt(L"y", y)) {
        m_savedX = x;
        m_savedY = y;
        m_hasSavedPosition = true;
    }
}

bool TraybarApp::SaveSettings() {
    // Never persist the temporary (0,0) creation position before InitializeUi()
    // has placed and sized the window.
    if (!m_initialized) {
        return false;
    }
    if (!EnsureSettingsPath()) {
        return false;
    }

    int x = m_savedX;
    int y = m_savedY;
    bool havePosition = false;
    if (m_hwnd != nullptr) {
        RECT rect{};
        if (GetWindowRect(m_hwnd, &rect)) {
            x = rect.left;
            y = rect.top;
            m_savedX = x;
            m_savedY = y;
            m_hasSavedPosition = true;
            havePosition = true;
        }
    }
    if (!havePosition && m_hasSavedPosition) {
        x = m_savedX;
        y = m_savedY;
        havePosition = true;
    }
    if (!havePosition) {
        OutputDebugStringW(L"traybar: SaveSettings skipped: no valid window position\n");
        return false;
    }

    // Write the complete INI into a temporary file in the same directory and
    // atomically replace settings.ini, so a failed write cannot leave a mix of old
    // and new keys. The file is intentionally ANSI/ASCII: all keys and values are
    // ASCII and GetPrivateProfileStringW reads that format without a BOM.
    wchar_t tempPath[ARRAYSIZE(m_settingsPath) + 8] = {};
    if (swprintf_s(tempPath, ARRAYSIZE(tempPath), L"%ls.tmp", m_settingsPath) < 0) {
        OutputDebugStringW(L"traybar: SaveSettings temp path is too long\n");
        return false;
    }

    char content[256] = {};
    const int contentLength = _snprintf_s(content, ARRAYSIZE(content), _TRUNCATE,
                                          "[%ls]\r\nx=%d\r\ny=%d\r\nvisible=%d\r\ntopmost=%d\r\n",
                                          kSettingsSection, x, y, m_visible ? 1 : 0, m_topmost ? 1 : 0);
    if (contentLength < 0) {
        OutputDebugStringW(L"traybar: SaveSettings content formatting failed\n");
        return false;
    }

    HANDLE file = CreateFileW(tempPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        OutputDebugStringW(L"traybar: SaveSettings failed to create temporary file\n");
        return false;
    }
    const DWORD byteCount = static_cast<DWORD>(contentLength);
    DWORD writtenBytes = 0;
    const BOOL writeOk = WriteFile(file, content, byteCount, &writtenBytes, nullptr);
    const BOOL flushOk = (writeOk && writtenBytes == byteCount) ? FlushFileBuffers(file) : FALSE;
    CloseHandle(file);
    if (!writeOk || writtenBytes != byteCount || !flushOk) {
        DeleteFileW(tempPath);
        OutputDebugStringW(L"traybar: SaveSettings failed to write temporary file\n");
        return false;
    }

    if (!MoveFileExW(tempPath, m_settingsPath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tempPath);
        OutputDebugStringW(L"traybar: SaveSettings failed to replace settings file\n");
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// DPI / geometry / GDI resources
// ---------------------------------------------------------------------------

int TraybarApp::Scale(int logicalPixels) const {
    return MulDiv(logicalPixels, static_cast<int>(m_dpi), 96);
}

RECT TraybarApp::ComputeInitialRect(UINT& dpi) const {
    if (m_hasSavedPosition) {
        // Resolve the DPI of the monitor the saved top-left belongs to before
        // measuring the restored rectangle; otherwise a mixed-DPI setup can
        // pick/clamp to the wrong monitor.
        const HMONITOR savedMonitor = MonitorFromPoint(POINT{m_savedX, m_savedY}, MONITOR_DEFAULTTONEAREST);
        UINT savedDpi = GetMonitorDpi(savedMonitor);
        if (savedDpi == 0) {
            savedDpi = 96;
        }
        const int savedWidth = ScaleForDpi(kWindowWidth, savedDpi);
        const int savedHeight = ScaleForDpi(kWindowHeight, savedDpi);
        const RECT saved{m_savedX, m_savedY, m_savedX + savedWidth, m_savedY + savedHeight};
        if (IsRectVisibleOnAnyMonitor(saved)) {
            const HMONITOR target = MonitorFromRect(&saved, MONITOR_DEFAULTTONEAREST);
            UINT targetDpi = GetMonitorDpi(target);
            if (targetDpi == 0) {
                targetDpi = savedDpi;
            }
            const int width = ScaleForDpi(kWindowWidth, targetDpi);
            const int height = ScaleForDpi(kWindowHeight, targetDpi);
            dpi = targetDpi;
            return ClampRectToNearestWorkArea(RECT{m_savedX, m_savedY, m_savedX + width, m_savedY + height});
        }
    }

    const HMONITOR primary = GetPrimaryMonitor();
    UINT primaryDpi = GetMonitorDpi(primary);
    if (primaryDpi == 0) {
        primaryDpi = 96;
    }
    const int width = ScaleForDpi(kWindowWidth, primaryDpi);
    const int height = ScaleForDpi(kWindowHeight, primaryDpi);
    dpi = primaryDpi;

    RECT work{};
    bool haveWork = false;
    if (primary != nullptr) {
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(primary, &info) &&
            info.rcWork.right > info.rcWork.left && info.rcWork.bottom > info.rcWork.top) {
            work = info.rcWork;
            haveWork = true;
        }
    }
    if (!haveWork && !GetPrimaryWorkArea(work)) {
        const int screenWidth = GetSystemMetrics(SM_CXSCREEN);
        const int screenHeight = GetSystemMetrics(SM_CYSCREEN);
        const int marginFallback = ScaleForDpi(kWindowMargin, primaryDpi);
        const int x = std::max(0, screenWidth - width - marginFallback);
        const int y = std::max(0, screenHeight - height - marginFallback);
        return RECT{x, y, x + width, y + height};
    }

    const int margin = ScaleForDpi(kWindowMargin, primaryDpi);
    const int workLeft = static_cast<int>(work.left);
    const int workTop = static_cast<int>(work.top);
    const int workRight = static_cast<int>(work.right);
    const int workBottom = static_cast<int>(work.bottom);
    const int maxX = std::max(workLeft, workRight - width);
    const int maxY = std::max(workTop, workBottom - height);
    const int x = std::clamp(workRight - width - margin, workLeft, maxX);
    const int y = std::clamp(workBottom - height - margin, workTop, maxY);
    return RECT{x, y, x + width, y + height};
}

void TraybarApp::UpdateWindowRegion(int width, int height) {
    if (m_hwnd == nullptr || width <= 0 || height <= 0) {
        return;
    }
    const int corner = std::max(2, Scale(kCornerRadius * 2));
    HRGN region = CreateRoundRectRgn(0, 0, width, height, corner, corner);
    if (region == nullptr) {
        return;
    }
    if (!SetWindowRgn(m_hwnd, region, TRUE)) {
        DeleteObject(region);
    }
    // On success the system owns the region; it must not be deleted here.
}

void TraybarApp::OnDpiChanged(UINT newDpi, const RECT* suggestedRect) {
    if (m_hwnd == nullptr) {
        return;
    }
    if (newDpi == 0) {
        newDpi = 96;
    }
    m_dpi = newDpi;

    // Both helpers build new resources before replacing the old ones, so a
    // failure keeps the previous valid handles instead of leaving nulls behind.
    const bool fontsOk = RebuildFonts();
    const bool objectsOk = CreateDrawingObjects();
    if (!fontsOk || !objectsOk) {
        OutputDebugStringW(L"traybar: failed to rebuild GDI resources after DPI change\n");
    }

    const int width = Scale(kWindowWidth);
    const int height = Scale(kWindowHeight);

    RECT current{};
    const bool haveCurrent = GetWindowRect(m_hwnd, &current) != FALSE;
    int x = haveCurrent ? current.left : m_savedX;
    int y = haveCurrent ? current.top : m_savedY;
    if (suggestedRect != nullptr) {
        x = suggestedRect->left;
        y = suggestedRect->top;
    }

    BOOL positioned = SetWindowPos(m_hwnd, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    if (!positioned) {
        // Give transient desktop/z-order failures one retry before resyncing.
        positioned = SetWindowPos(m_hwnd, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (!positioned) {
        // The OS has already assigned the new-DPI monitor to the window, so
        // "rolling back" to the old m_dpi would disagree with GetDpiForWindow().
        // Resync layout resources to the DPI Windows actually reports instead.
        OutputDebugStringW(L"traybar: SetWindowPos failed in WM_DPICHANGED; resyncing to window DPI\n");
        UINT actualDpi = GetDpiForWindow(m_hwnd);
        if (actualDpi == 0) {
            actualDpi = 96;
        }
        m_dpi = actualDpi;
        const bool fontsRestored = RebuildFonts();
        const bool objectsRestored = CreateDrawingObjects();
        if (!fontsRestored || !objectsRestored) {
            OutputDebugStringW(L"traybar: failed to restore GDI resources after DPI change failure\n");
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    // WM_SIZE normally refreshes the region, but if the scaled size happens to
    // match the old one WM_SIZE is not sent; the corner radius still changed.
    RECT client{};
    if (GetClientRect(m_hwnd, &client)) {
        UpdateWindowRegion(client.right - client.left, client.bottom - client.top);
    }

    if (m_dragging) {
        // Keep the cursor anchored to the same spot in the resized widget.
        POINT cursor{};
        RECT rect{};
        if (GetCursorPos(&cursor) && GetWindowRect(m_hwnd, &rect)) {
            m_dragOffsetX = cursor.x - rect.left;
            m_dragOffsetY = cursor.y - rect.top;
        }
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void TraybarApp::DestroyFonts() {
    auto release = [](HFONT& font) {
        if (font == nullptr) {
            return;
        }
        if (!DeleteObject(font)) {
            OutputDebugStringW(L"traybar: DeleteObject(font) failed\n");
        }
        font = nullptr;
    };
    release(m_fontHeader);
    release(m_fontLabel);
    release(m_fontValue);
    release(m_fontInfo);
}

HFONT TraybarApp::CreateUiFont(int logicalHeight, int weight, const wchar_t* face) const {
    const int height = -std::max(1, Scale(logicalHeight));
    return CreateFontW(height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, face);
}

bool TraybarApp::RebuildFonts() {
    wchar_t face[LF_FACESIZE] = L"Segoe UI";
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0) &&
        metrics.lfMessageFont.lfFaceName[0] != L'\0') {
        wcsncpy_s(face, metrics.lfMessageFont.lfFaceName, _TRUNCATE);
    }

    // Build the complete replacement set first; on failure keep the old fonts.
    HFONT newHeader = CreateUiFont(11, FW_SEMIBOLD, face);
    HFONT newLabel = CreateUiFont(13, FW_SEMIBOLD, face);
    HFONT newValue = CreateUiFont(24, FW_SEMIBOLD, face);
    HFONT newInfo = CreateUiFont(13, FW_NORMAL, face);
    if (newHeader == nullptr || newLabel == nullptr || newValue == nullptr || newInfo == nullptr) {
        if (newHeader != nullptr) {
            DeleteObject(newHeader);
        }
        if (newLabel != nullptr) {
            DeleteObject(newLabel);
        }
        if (newValue != nullptr) {
            DeleteObject(newValue);
        }
        if (newInfo != nullptr) {
            DeleteObject(newInfo);
        }
        OutputDebugStringW(L"traybar: CreateFontW failed\n");
        return false;
    }

    DestroyFonts();
    m_fontHeader = newHeader;
    m_fontLabel = newLabel;
    m_fontValue = newValue;
    m_fontInfo = newInfo;
    return true;
}

void TraybarApp::DestroyDrawingObjects() {
    auto release = [](auto& object) {
        if (object == nullptr) {
            return;
        }
        if (!DeleteObject(object)) {
            OutputDebugStringW(L"traybar: DeleteObject(drawing object) failed\n");
        }
        object = nullptr;
    };
    release(m_brPanel);
    release(m_brTrack);
    release(m_brGreen);
    release(m_brCyan);
    release(m_brYellow);
    release(m_brRed);
    release(m_penBorder);
}

bool TraybarApp::CreateDrawingObjects() {
    // Create everything into locals first; on failure keep the previous set.
    HBRUSH panel = CreateSolidBrush(kColorPanel);
    HBRUSH track = CreateSolidBrush(kColorTrack);
    HBRUSH green = CreateSolidBrush(kColorGreen);
    HBRUSH cyan = CreateSolidBrush(kColorCyan);
    HBRUSH yellow = CreateSolidBrush(kColorYellow);
    HBRUSH red = CreateSolidBrush(kColorRed);

    LOGBRUSH borderStyle{};
    borderStyle.lbStyle = BS_SOLID;
    borderStyle.lbColor = kColorBorder;
    borderStyle.lbHatch = 0;
    HPEN border = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_FLAT | PS_JOIN_MITER,
                               static_cast<DWORD>(std::max(1, Scale(1))),
                               &borderStyle, 0, nullptr);

    if (panel == nullptr || track == nullptr || green == nullptr ||
        cyan == nullptr || yellow == nullptr || red == nullptr || border == nullptr) {
        auto discard = [](auto object) {
            if (object != nullptr && !DeleteObject(object)) {
                OutputDebugStringW(L"traybar: DeleteObject(partial drawing object) failed\n");
            }
        };
        discard(panel);
        discard(track);
        discard(green);
        discard(cyan);
        discard(yellow);
        discard(red);
        discard(border);
        OutputDebugStringW(L"traybar: failed to create drawing objects\n");
        return false;
    }

    DestroyDrawingObjects();
    m_brPanel = panel;
    m_brTrack = track;
    m_brGreen = green;
    m_brCyan = cyan;
    m_brYellow = yellow;
    m_brRed = red;
    m_penBorder = border;
    return true;
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------

bool TraybarApp::EnsureBackBuffer(HDC referenceDc, int width, int height) {
    if (referenceDc == nullptr || width <= 0 || height <= 0) {
        return false;
    }
    if (m_memDC == nullptr) {
        m_memDC = CreateCompatibleDC(referenceDc);
        if (m_memDC == nullptr) {
            return false;
        }
    }
    if (m_memDC != nullptr && m_memBitmap != nullptr &&
        m_backBufferWidth == width && m_backBufferHeight == height) {
        return true;
    }

    HBITMAP bitmap = CreateCompatibleBitmap(referenceDc, width, height);
    if (bitmap == nullptr) {
        return false;
    }
    HGDIOBJ previous = SelectObject(m_memDC, bitmap);
    if (!IsValidGdiObject(previous)) {
        DeleteObject(bitmap);
        return false;
    }

    if (m_memBitmap != nullptr) {
        // The previous back buffer is now deselected and can be released safely.
        if (!DeleteObject(previous)) {
            OutputDebugStringW(L"traybar: failed to delete old back buffer\n");
        }
    } else {
        // Original 1x1 monochrome bitmap created with the memory DC; not owned by us.
        m_memOldBitmap = previous;
    }
    m_memBitmap = bitmap;
    m_backBufferWidth = width;
    m_backBufferHeight = height;
    return true;
}

void TraybarApp::DestroyBackBuffer() {
    if (m_memDC != nullptr) {
        bool canDeleteBitmap = true;
        if (m_memOldBitmap != nullptr) {
            if (IsValidGdiObject(SelectObject(m_memDC, m_memOldBitmap))) {
                m_memOldBitmap = nullptr;
            } else {
                OutputDebugStringW(L"traybar: failed to restore original bitmap\n");
                canDeleteBitmap = false;
            }
        }
        if (m_memBitmap != nullptr) {
            if (canDeleteBitmap) {
                if (!DeleteObject(m_memBitmap)) {
                    OutputDebugStringW(L"traybar: failed to delete back buffer bitmap\n");
                }
            } else {
                // The bitmap is still selected into the DC and cannot be deleted
                // safely; drop the reference after logging so state stays coherent.
                OutputDebugStringW(L"traybar: back buffer bitmap left selected; skipping DeleteObject\n");
            }
            m_memBitmap = nullptr;
        }
        if (!DeleteDC(m_memDC)) {
            OutputDebugStringW(L"traybar: DeleteDC failed for back buffer\n");
        }
        m_memDC = nullptr;
    } else if (m_memBitmap != nullptr) {
        if (!DeleteObject(m_memBitmap)) {
            OutputDebugStringW(L"traybar: failed to delete back buffer bitmap\n");
        }
        m_memBitmap = nullptr;
    }
    m_backBufferWidth = 0;
    m_backBufferHeight = 0;
}

void TraybarApp::OnPaint() {
    PAINTSTRUCT paint{};
    HDC hdc = BeginPaint(m_hwnd, &paint);
    if (hdc == nullptr) {
        return;
    }

    RECT client{};
    if (GetClientRect(m_hwnd, &client)) {
        const int width = client.right - client.left;
        const int height = client.bottom - client.top;
        if (width > 0 && height > 0) {
            if (EnsureBackBuffer(hdc, width, height)) {
                DrawScene(m_memDC, width, height);
                if (!BitBlt(hdc, 0, 0, width, height, m_memDC, 0, 0, SRCCOPY)) {
                    FillRect(hdc, &client, m_brPanel != nullptr
                                               ? m_brPanel
                                               : static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
                }
            } else {
                FillRect(hdc, &client, m_brPanel != nullptr
                                           ? m_brPanel
                                           : static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            }
        }
    }
    EndPaint(m_hwnd, &paint);
}

HBRUSH TraybarApp::PickLoadBrush(int percent, HBRUSH calmBrush) const {
    if (percent >= kRedThreshold && m_brRed != nullptr) {
        return m_brRed;
    }
    if (percent >= kYellowThreshold && m_brYellow != nullptr) {
        return m_brYellow;
    }
    return calmBrush;
}

void TraybarApp::DrawBar(HDC dc, int x, int y, int width, int height, int percent, HBRUSH calmBrush) const {
    if (dc == nullptr || width <= 0 || height <= 0) {
        return;
    }
    const int clamped = ClampPercent(percent);
    HBRUSH fillBrush = PickLoadBrush(clamped, calmBrush);

    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    if (!IsValidGdiObject(oldPen)) {
        OutputDebugStringW(L"traybar: SelectObject(NULL_PEN) failed in DrawBar\n");
        return;
    }

    if (m_brTrack != nullptr) {
        HGDIOBJ oldBrush = SelectObject(dc, m_brTrack);
        if (IsValidGdiObject(oldBrush)) {
            RoundRect(dc, x, y, x + width, y + height, height, height);
            SelectObject(dc, oldBrush);
        }
    }

    // The fill is independent of the track: a missing track brush must not hide it.
    if (clamped > 0 && fillBrush != nullptr) {
        int fillWidth = MulDiv(width, clamped, 100);
        // A pill needs at least its height in width to keep round caps.
        fillWidth = std::clamp(fillWidth, std::min(height, width), width);
        HGDIOBJ oldBrush = SelectObject(dc, fillBrush);
        if (IsValidGdiObject(oldBrush)) {
            RoundRect(dc, x, y, x + fillWidth, y + height, height, height);
            SelectObject(dc, oldBrush);
        }
    }

    SelectObject(dc, oldPen);
}

void TraybarApp::DrawScene(HDC dc, int width, int height) const {
    if (dc == nullptr || width <= 0 || height <= 0) {
        return;
    }

    const int savedFrameDc = SaveDC(dc);
    SetBkMode(dc, TRANSPARENT);
    RECT full{0, 0, width, height};

    if (m_brPanel != nullptr) {
        FillRect(dc, &full, m_brPanel);

        const int inset = std::max(1, Scale(1));
        const int ellipse = std::max(2, Scale(kCornerRadius * 2) - inset * 2);
        HGDIOBJ oldPen = (m_penBorder != nullptr) ? SelectObject(dc, m_penBorder) : nullptr;
        HGDIOBJ oldBrush = IsValidGdiObject(oldPen) ? SelectObject(dc, GetStockObject(HOLLOW_BRUSH)) : nullptr;
        if (IsValidGdiObject(oldPen) && IsValidGdiObject(oldBrush)) {
            RoundRect(dc, inset, inset, width - inset, height - inset, ellipse, ellipse);
        }
        if (IsValidGdiObject(oldBrush)) {
            SelectObject(dc, oldBrush);
        }
        if (IsValidGdiObject(oldPen)) {
            SelectObject(dc, oldPen);
        }
    } else {
        FillRect(dc, &full, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    }

    const int left = Scale(kPadX);
    const int right = width - left;

    const int headerTop = Scale(kHeaderTop);
    const int headerHeight = Scale(kHeaderHeight);
    const RECT headerRect{left, headerTop, right, headerTop + headerHeight};
    DrawTextLine(dc, m_fontHeader, kColorHeader, L"TRAYBAR", headerRect, DT_LEFT);

    // "LIVE" indicator: green dot + label anchored to the right edge.
    if (m_fontHeader != nullptr) {
        HGDIOBJ oldFont = SelectObject(dc, m_fontHeader);
        if (IsValidGdiObject(oldFont)) {
            SIZE liveSize{};
            if (GetTextExtentPoint32W(dc, L"LIVE", 4, &liveSize)) {
                const int dotSize = std::max(Scale(5), 3);
                const int gap = Scale(6);
                const int liveX = right - liveSize.cx;
                const int dotX = liveX - gap - dotSize;
                const int dotY = headerTop + (headerHeight - dotSize) / 2;

                if (m_brGreen != nullptr) {
                    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
                    HGDIOBJ oldBrush = SelectObject(dc, m_brGreen);
                    if (IsValidGdiObject(oldPen) && IsValidGdiObject(oldBrush)) {
                        Ellipse(dc, dotX, dotY, dotX + dotSize, dotY + dotSize);
                    }
                    if (IsValidGdiObject(oldBrush)) {
                        SelectObject(dc, oldBrush);
                    }
                    if (IsValidGdiObject(oldPen)) {
                        SelectObject(dc, oldPen);
                    }
                }

                RECT liveRect{liveX, headerTop, right, headerTop + headerHeight};
                SetTextColor(dc, kColorGreen);
                DrawTextW(dc, const_cast<LPWSTR>(L"LIVE"), 4, &liveRect,
                          DT_RIGHT | DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER);
            }
            SelectObject(dc, oldFont);
        }
    }

    // Build value strings.
    wchar_t cpuText[16] = {};
    wchar_t ramText[64] = {};
    wchar_t downRate[32] = {};
    wchar_t upRate[32] = {};
    wchar_t downText[48] = {};
    wchar_t upText[48] = {};

    const int cpuPercent = ClampPercent(m_cpuDisplayPercent);
    const int ramPercent = ClampPercent(m_ramPercent);
    swprintf_s(cpuText, ARRAYSIZE(cpuText), L"%d%%", cpuPercent);

    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    const double usedGiB = static_cast<double>(m_ramUsedBytes) / kGiB;
    const double totalGiB = static_cast<double>(m_ramTotalBytes) / kGiB;
    swprintf_s(ramText, ARRAYSIZE(ramText), L"%.1f / %.1f GB  \u00B7  %d%%", usedGiB, totalGiB, ramPercent);

    FormatRate(m_netDownBytesPerSecond, downRate, ARRAYSIZE(downRate));
    FormatRate(m_netUpBytesPerSecond, upRate, ARRAYSIZE(upRate));
    swprintf_s(downText, ARRAYSIZE(downText), L"\u2193 %ls", downRate);
    swprintf_s(upText, ARRAYSIZE(upText), L"\u2191 %ls", upRate);

    // CPU row.
    const int cpuTop = Scale(kCpuTop);
    const int cpuHeight = Scale(kCpuRowHeight);
    DrawTextLine(dc, m_fontLabel, kColorLabel, L"CPU", RECT{left, cpuTop, right, cpuTop + cpuHeight}, DT_LEFT);

    COLORREF cpuValueColor = kColorPrimary;
    if (cpuPercent >= kRedThreshold) {
        cpuValueColor = kColorRed;
    } else if (cpuPercent >= kYellowThreshold) {
        cpuValueColor = kColorYellow;
    }
    DrawTextLine(dc, m_fontValue, cpuValueColor, cpuText,
                 RECT{left, cpuTop, right, cpuTop + cpuHeight}, DT_RIGHT);
    DrawBar(dc, left, Scale(kCpuBarTop), right - left, Scale(kBarHeight), cpuPercent, m_brGreen);

    // RAM row.
    const int ramTop = Scale(kRamTop);
    const int ramHeight = Scale(kRamRowHeight);
    DrawTextLine(dc, m_fontLabel, kColorLabel, L"RAM", RECT{left, ramTop, right, ramTop + ramHeight}, DT_LEFT);
    DrawTextLine(dc, m_fontInfo, kColorInfo, ramText, RECT{left, ramTop, right, ramTop + ramHeight}, DT_RIGHT);
    DrawBar(dc, left, Scale(kRamBarTop), right - left, Scale(kBarHeight), ramPercent, m_brCyan);

    // NET row: two colored right-aligned segments.
    const int netTop = Scale(kNetTop);
    const int netHeight = Scale(kNetRowHeight);
    DrawTextLine(dc, m_fontLabel, kColorLabel, L"NET", RECT{left, netTop, right, netTop + netHeight}, DT_LEFT);

    if (m_fontInfo != nullptr) {
        HGDIOBJ oldFont = SelectObject(dc, m_fontInfo);
        if (IsValidGdiObject(oldFont)) {
            SIZE downSize{};
            SIZE upSize{};
            const int downLength = static_cast<int>(wcslen(downText));
            const int upLength = static_cast<int>(wcslen(upText));
            if (downLength > 0 && upLength > 0 &&
                GetTextExtentPoint32W(dc, downText, downLength, &downSize) &&
                GetTextExtentPoint32W(dc, upText, upLength, &upSize)) {
                const int gap = Scale(16);
                const int totalWidth = downSize.cx + gap + upSize.cx;
                const int minX = left + Scale(kNetLabelReserve);
                int x = right - totalWidth;
                const bool needsClip = (x < minX);
                if (needsClip) {
                    x = minX;
                }
                const int y = netTop + (netHeight - downSize.cy) / 2;

                // Extremely high rates can exceed the row; clip to the reserved
                // right-hand area instead of painting over the label or border.
                const int savedDc = SaveDC(dc);
                if (savedDc != 0) {
                    if (needsClip) {
                        IntersectClipRect(dc, minX, netTop, right, netTop + netHeight);
                    }
                    SetTextColor(dc, kColorNetDown);
                    TextOutW(dc, x, y, downText, downLength);
                    SetTextColor(dc, kColorNetUp);
                    TextOutW(dc, x + downSize.cx + gap, y, upText, upLength);
                    if (!RestoreDC(dc, savedDc)) {
                        OutputDebugStringW(L"traybar: RestoreDC failed for NET row\n");
                    }
                }
                // Without a saved DC state the row cannot be clipped safely, so the
                // rate text is skipped instead of painting over the label or border.
            }
            SelectObject(dc, oldFont);
        }
    }

    if (savedFrameDc != 0 && !RestoreDC(dc, savedFrameDc)) {
        OutputDebugStringW(L"traybar: RestoreDC failed at the end of DrawScene\n");
    }
}

// ---------------------------------------------------------------------------
// Metrics
// ---------------------------------------------------------------------------

void TraybarApp::SampleMetrics() {
    // RAM: GlobalMemoryStatusEx is cheap enough to read every second.
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory) && memory.ullTotalPhys > 0) {
        m_ramTotalBytes = memory.ullTotalPhys;
        m_ramUsedBytes = (memory.ullAvailPhys <= memory.ullTotalPhys)
                             ? (memory.ullTotalPhys - memory.ullAvailPhys)
                             : 0;
        const double percent = static_cast<double>(m_ramUsedBytes) * 100.0 /
                               static_cast<double>(m_ramTotalBytes);
        m_ramPercent = PercentToDisplay(percent);
    } else {
        // Keep the last valid sample across a transient API failure.
    }

    // CPU: GetSystemTimes deltas. Kernel time already includes idle time.
    FILETIME idleTime{};
    FILETIME kernelTime{};
    FILETIME userTime{};
    if (GetSystemTimes(&idleTime, &kernelTime, &userTime)) {
        const ULONGLONG idle = FileTimeToUInt64(idleTime);
        const ULONGLONG kernel = FileTimeToUInt64(kernelTime);
        const ULONGLONG user = FileTimeToUInt64(userTime);

        if (!m_hasCpuBaseline) {
            // First sample: record baseline only, never report a spike.
            m_prevIdle = idle;
            m_prevKernel = kernel;
            m_prevUser = user;
            m_hasCpuBaseline = true;
            m_cpuPercent = 0.0;
        } else if (idle < m_prevIdle || kernel < m_prevKernel || user < m_prevUser) {
            // Counter reset / wrap: re-baseline instead of underflowing unsigned values.
            m_prevIdle = idle;
            m_prevKernel = kernel;
            m_prevUser = user;
            m_cpuPercent = 0.0;
        } else {
            const ULONGLONG idleDelta = idle - m_prevIdle;
            const ULONGLONG kernelDelta = kernel - m_prevKernel;
            const ULONGLONG userDelta = user - m_prevUser;
            m_prevIdle = idle;
            m_prevKernel = kernel;
            m_prevUser = user;

            const ULONGLONG totalDelta = SaturatingAdd(kernelDelta, userDelta);
            if (totalDelta > 0) {
                const ULONGLONG busyDelta = (totalDelta > idleDelta) ? (totalDelta - idleDelta) : 0;
                const double percent = static_cast<double>(busyDelta) * 100.0 /
                                       static_cast<double>(totalDelta);
                m_cpuPercent = std::clamp(percent, 0.0, 100.0);
            } else {
                m_cpuPercent = 0.0;
            }
        }
    } else {
        // Keep the last valid CPU sample across a transient API failure.
    }
    m_cpuDisplayPercent = PercentToDisplay(m_cpuPercent);

    // Network: snapshot active non-loopback interfaces.
    std::vector<NetworkBaseline> currentInterfaces;
    bool tableOk = false;
    PMIB_IF_TABLE2 rawTable = nullptr;
    const NETIO_STATUS tableStatus = GetIfTable2(&rawTable);
    std::unique_ptr<MIB_IF_TABLE2, MibTableDeleter> table(
        (tableStatus == NO_ERROR) ? rawTable : nullptr);
    if (tableStatus == NO_ERROR && table != nullptr) {
        try {
            currentInterfaces.reserve(table->NumEntries);
            for (ULONG i = 0; i < table->NumEntries; ++i) {
                const MIB_IF_ROW2& row = table->Table[i];
                if (row.OperStatus != IfOperStatusUp) {
                    continue;
                }
                if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK) {
                    continue;
                }
                currentInterfaces.push_back(NetworkBaseline{
                    static_cast<ULONGLONG>(row.InterfaceLuid.Value),
                    static_cast<ULONGLONG>(row.InOctets),
                    static_cast<ULONGLONG>(row.OutOctets)});
            }
            tableOk = true;
        } catch (const std::bad_alloc&) {
            OutputDebugStringW(L"traybar: network snapshot allocation failed\n");
            currentInterfaces.clear();
            tableOk = false;
        }
    }
    // table is released by MibTableDeleter on every exit path.

    LARGE_INTEGER now{};
    const bool haveCounter = (m_qpcFrequency.QuadPart > 0) && (QueryPerformanceCounter(&now) != FALSE);

    if (tableOk && haveCounter) {
        if (!m_hasNetBaseline) {
            // First successful snapshot: record per-interface baselines only.
            m_netBaselines = currentInterfaces;
            m_netBaselineCounter = now;
            m_hasNetBaseline = true;
            m_netDownBytesPerSecond = 0.0;
            m_netUpBytesPerSecond = 0.0;
        } else {
            const LONGLONG elapsedTicks = now.QuadPart - m_netBaselineCounter.QuadPart;
            if (elapsedTicks > 0) {
                const double elapsedSeconds = static_cast<double>(elapsedTicks) /
                                              static_cast<double>(m_qpcFrequency.QuadPart);
                try {
                    ULONGLONG inDeltaTotal = 0;
                    ULONGLONG outDeltaTotal = 0;
                    std::vector<NetworkBaseline> nextBaselines;
                    nextBaselines.reserve(currentInterfaces.size());

                    for (const NetworkBaseline& current : currentInterfaces) {
                        ULONGLONG inDelta = 0;
                        ULONGLONG outDelta = 0;
                        for (const NetworkBaseline& previous : m_netBaselines) {
                            if (previous.luid != current.luid) {
                                continue;
                            }
                            // A lower per-interface counter means reset/wrap: zero delta for
                            // this adapter, then continue from its new value next tick.
                            if (current.inOctets >= previous.inOctets) {
                                inDelta = current.inOctets - previous.inOctets;
                            }
                            if (current.outOctets >= previous.outOctets) {
                                outDelta = current.outOctets - previous.outOctets;
                            }
                            break;
                        }
                        // Interfaces absent from the previous snapshot (new adapters or
                        // adapters coming back Up) contribute no delta on their first tick.
                        inDeltaTotal = SaturatingAdd(inDeltaTotal, inDelta);
                        outDeltaTotal = SaturatingAdd(outDeltaTotal, outDelta);
                        nextBaselines.push_back(current);
                    }

                    // Replaces the baseline set: disappeared/Down interfaces are dropped, so
                    // their accumulated lifetime octets can never reappear as a spike.
                    m_netBaselines.swap(nextBaselines);
                    m_netBaselineCounter = now;

                    if (elapsedSeconds > 0.000001) {
                        m_netDownBytesPerSecond = static_cast<double>(inDeltaTotal) / elapsedSeconds;
                        m_netUpBytesPerSecond = static_cast<double>(outDeltaTotal) / elapsedSeconds;
                    } else {
                        m_netDownBytesPerSecond = 0.0;
                        m_netUpBytesPerSecond = 0.0;
                    }
                } catch (const std::bad_alloc&) {
                    OutputDebugStringW(L"traybar: network baseline allocation failed\n");
                    m_netDownBytesPerSecond = 0.0;
                    m_netUpBytesPerSecond = 0.0;
                }
            } else {
                m_netDownBytesPerSecond = 0.0;
                m_netUpBytesPerSecond = 0.0;
            }
        }
    } else {
        // API failure, no table, or no QPC: show zero and keep the last valid
        // per-interface baselines; recovery calculates deltas over the whole gap.
        m_netDownBytesPerSecond = 0.0;
        m_netUpBytesPerSecond = 0.0;
    }

    RefreshTooltipText();
}

void TraybarApp::RefreshTooltipText() {
    wchar_t downRate[32] = {};
    wchar_t upRate[32] = {};
    FormatRate(m_netDownBytesPerSecond, downRate, ARRAYSIZE(downRate));
    FormatRate(m_netUpBytesPerSecond, upRate, ARRAYSIZE(upRate));

    const int written = _snwprintf_s(m_tooltip, ARRAYSIZE(m_tooltip), _TRUNCATE,
                                     L"CPU %d%% | RAM %d%% | \u2193 %ls \u2191 %ls",
                                     ClampPercent(m_cpuDisplayPercent), ClampPercent(m_ramPercent),
                                     downRate, upRate);
    if (written < 0) {
        wcsncpy_s(m_tooltip, L"traybar", _TRUNCATE);
    }
}

// ---------------------------------------------------------------------------
// Tray icon
// ---------------------------------------------------------------------------

NOTIFYICONDATAW TraybarApp::MakeTrayData(UINT flags) const {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = m_hwnd;
    data.uID = kNotifyIconId;
    data.uFlags = flags;
    data.uVersion = NOTIFYICON_VERSION_4;
    if ((flags & NIF_MESSAGE) != 0) {
        data.uCallbackMessage = kTrayCallbackMessage;
    }
    if ((flags & NIF_ICON) != 0) {
        data.hIcon = m_trayIcon;
    }
    if ((flags & NIF_TIP) != 0) {
        wcsncpy_s(data.szTip, m_tooltip, _TRUNCATE);
    }
    return data;
}

bool TraybarApp::AddTrayIcon() {
    if (m_hwnd == nullptr || m_trayIcon == nullptr) {
        return false;
    }

    constexpr UINT kAddFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    NOTIFYICONDATAW data = MakeTrayData(kAddFlags);
    if (!Shell_NotifyIconW(NIM_ADD, &data)) {
        // NIM_ADD fails if an icon with this id is somehow still registered
        // (for example after a transient NIM_MODIFY failure). A full NIM_MODIFY
        // repairs that case and fails harmlessly when the icon is truly absent.
        data = MakeTrayData(kAddFlags);
        if (!Shell_NotifyIconW(NIM_MODIFY, &data)) {
            m_trayAdded = false;
            return false;
        }
    }
    m_trayAdded = true;
    NOTIFYICONDATAW versionData = MakeTrayData(0);
    if (!Shell_NotifyIconW(NIM_SETVERSION, &versionData)) {
        OutputDebugStringW(L"traybar: NIM_SETVERSION failed\n");
    }
    return true;
}

bool TraybarApp::UpdateTrayTooltip() {
    if (m_hwnd == nullptr || !m_trayAdded) {
        return false;
    }

    NOTIFYICONDATAW data = MakeTrayData(NIF_TIP);
    if (!Shell_NotifyIconW(NIM_MODIFY, &data)) {
        // Explorer may have restarted without us seeing the broadcast yet;
        // the next timer tick will try to add the icon again.
        m_trayAdded = false;
        return false;
    }
    return true;
}

void TraybarApp::RemoveTrayIcon() {
    if (m_hwnd == nullptr) {
        m_trayAdded = false;
        return;
    }
    // Always send NIM_DELETE for a valid window. m_trayAdded may be false after a
    // transient NIM_MODIFY failure even though the shell still owns the icon.
    NOTIFYICONDATAW data = MakeTrayData(0);
    Shell_NotifyIconW(NIM_DELETE, &data);
    m_trayAdded = false;
}

void TraybarApp::OnTaskbarCreated() {
    // Explorer was restarted: our icon registration is gone, so add it again.
    m_trayAdded = false;
    AddTrayIcon();
}

void TraybarApp::OnTrayCallback(WPARAM wParam, LPARAM lParam) {
    const UINT event = LOWORD(lParam);
    const UINT iconId = HIWORD(lParam);

    // NOTIFYICON_VERSION_4: HIWORD(lParam) is the icon id, LOWORD(lParam) is the
    // notification event, and wParam holds the cursor coordinates.
    if (iconId == kNotifyIconId) {
        if (event == NIN_SELECT || event == NIN_KEYSELECT) {
            ToggleWidget();
        } else if (event == WM_CONTEXTMENU) {
            ShowTrayMenu();
        }
        return;
    }

    // Legacy fallback (in case the shell did not apply the version request):
    // wParam is the icon id and LOWORD(lParam) is the mouse message.
    if (static_cast<UINT>(wParam) != kNotifyIconId) {
        return;
    }
    if (event == WM_LBUTTONUP || event == NIN_SELECT || event == NIN_KEYSELECT) {
        ToggleWidget();
    } else if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
        ShowTrayMenu();
    }
}

void TraybarApp::ShowTrayMenu() {
    if (m_menuOpen) {
        return;
    }
    m_menuOpen = true;

    HMENU menu = CreatePopupMenu();
    UINT command = 0;
    if (menu != nullptr) {
        AppendMenuW(menu, MF_STRING, kCmdToggleWidget, m_visible ? kMenuHide : kMenuShow);
        AppendMenuW(menu, MF_STRING | (m_topmost ? MF_CHECKED : MF_UNCHECKED), kCmdTopmost, kMenuTopmost);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdExit, kMenuExit);

        POINT cursor{};
        if (!GetCursorPos(&cursor)) {
            RECT rect{};
            if (GetWindowRect(m_hwnd, &rect)) {
                cursor.x = rect.left + 16;
                cursor.y = rect.top + 16;
            }
        }

        // Required by the notification-area menu pattern so the menu dismisses
        // correctly when the user clicks elsewhere.
        if (!SetForegroundWindow(m_hwnd)) {
            OutputDebugStringW(L"traybar: SetForegroundWindow failed for tray menu\n");
        }
        command = static_cast<UINT>(TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                                     cursor.x, cursor.y, m_hwnd, nullptr));
        PostMessageW(m_hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);
    }
    m_menuOpen = false;

    switch (command) {
    case kCmdToggleWidget:
        ToggleWidget();
        break;
    case kCmdTopmost:
        SetTopmost(!m_topmost);
        break;
    case kCmdExit:
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        break;
    default:
        break;
    }
}

void TraybarApp::OnTimer() {
    if (!m_trayAdded) {
        AddTrayIcon();
    }

    SampleMetrics();

    if (m_trayAdded) {
        UpdateTrayTooltip();
    }
    if (m_visible && m_hwnd != nullptr) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

// ---------------------------------------------------------------------------
// Window visibility / topmost
// ---------------------------------------------------------------------------

void TraybarApp::OnShowRequest() {
    if (!m_initialized) {
        // A second instance can find our window before InitializeUi() has placed it.
        // Defer the request so visibility/position are persisted only after setup.
        m_pendingShowRequest = true;
        return;
    }
    ShowWidget(true);
}

void TraybarApp::ShowWidget(bool activate) {
    if (m_hwnd == nullptr) {
        return;
    }
    const bool wasVisible = m_visible;
    const bool wasTopmost = m_topmost;
    constexpr UINT kBaseFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE;

    bool positioned = false;
    if (activate && !m_topmost) {
        // Raising a non-topmost window from a background process can be blocked by
        // the foreground lock. A temporary topmost round-trip guarantees the widget
        // ends up above ordinary windows, then leaves WS_EX_TOPMOST cleared.
        positioned = SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, kBaseFlags) != FALSE;
        if (positioned) {
            if (!SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, kBaseFlags)) {
                // The raise already went through, so the window really is topmost now.
                // Adopt that instead of leaving m_topmost disagreeing with the actual
                // extended style; the menu check mark must not lie about Z-order.
                OutputDebugStringW(L"traybar: failed to clear topmost after raise\n");
                m_topmost = true;
            }
        }
    } else {
        positioned = SetWindowPos(m_hwnd, m_topmost ? HWND_TOPMOST : HWND_TOP,
                                  0, 0, 0, 0, kBaseFlags) != FALSE;
    }
    if (!positioned) {
        return;
    }
    m_visible = true;

    if (activate) {
        // Best effort; the actual focus change remains subject to Windows foreground rules.
        SetForegroundWindow(m_hwnd);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);

    if (!wasVisible || wasTopmost != m_topmost) {
        SaveSettings();
    }
}

void TraybarApp::HideWidget() {
    if (m_hwnd == nullptr) {
        return;
    }
    if (m_dragging) {
        m_dragging = false;
        m_dragMoved = false;
        if (GetCapture() == m_hwnd) {
            ReleaseCapture();
        }
    }
    ShowWindow(m_hwnd, SW_HIDE);
    if (m_visible) {
        m_visible = false;
        SaveSettings();
    }
}

void TraybarApp::ToggleWidget() {
    if (m_visible) {
        HideWidget();
    } else {
        ShowWidget(false);
    }
}

void TraybarApp::SetTopmost(bool enable) {
    if (m_hwnd == nullptr || m_topmost == enable) {
        return;
    }
    if (!SetWindowPos(m_hwnd, enable ? HWND_TOPMOST : HWND_NOTOPMOST,
                      0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) {
        return;
    }
    m_topmost = enable;
    SaveSettings();
}

// ---------------------------------------------------------------------------
// Mouse dragging (whole client area is the drag handle)
// ---------------------------------------------------------------------------

void TraybarApp::OnLButtonDown() {
    if (m_hwnd == nullptr || m_dragging) {
        return;
    }
    POINT cursor{};
    RECT rect{};
    if (!GetCursorPos(&cursor) || !GetWindowRect(m_hwnd, &rect)) {
        return;
    }

    SetCapture(m_hwnd);
    if (GetCapture() != m_hwnd) {
        OutputDebugStringW(L"traybar: SetCapture failed; drag not started\n");
        return;
    }
    m_dragging = true;
    m_dragMoved = false;
    m_dragOffsetX = cursor.x - rect.left;
    m_dragOffsetY = cursor.y - rect.top;
}

void TraybarApp::OnMouseMove() {
    if (!m_dragging || m_hwnd == nullptr) {
        return;
    }
    // GetAsyncKeyState reflects the physical button, unlike GetKeyState which
    // tracks this thread's message-queue state and can lag behind during drags.
    if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) {
        // The button state can be lost if capture was broken externally.
        m_dragging = false;
        if (GetCapture() == m_hwnd) {
            ReleaseCapture();
        }
        if (m_dragMoved) {
            m_dragMoved = false;
            SaveSettings();
        }
        return;
    }

    POINT cursor{};
    if (!GetCursorPos(&cursor)) {
        return;
    }
    int x = cursor.x - m_dragOffsetX;
    int y = cursor.y - m_dragOffsetY;

    RECT current{};
    if (GetWindowRect(m_hwnd, &current)) {
        const int width = current.right - current.left;
        const int height = current.bottom - current.top;
        const HMONITOR monitor = MonitorFromPoint(POINT{cursor.x, cursor.y}, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (monitor != nullptr && GetMonitorInfoW(monitor, &info)) {
            const int workLeft = static_cast<int>(info.rcWork.left);
            const int workTop = static_cast<int>(info.rcWork.top);
            const int workRight = static_cast<int>(info.rcWork.right);
            const int workBottom = static_cast<int>(info.rcWork.bottom);
            const int maxX = std::max(workLeft, workRight - width);
            const int maxY = std::max(workTop, workBottom - height);
            x = std::clamp(x, workLeft, maxX);
            y = std::clamp(y, workTop, maxY);
        }
        if (x != current.left || y != current.top) {
            if (SetWindowPos(m_hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)) {
                m_dragMoved = true;
            } else {
                OutputDebugStringW(L"traybar: SetWindowPos failed during drag\n");
            }
        }
    }
}

void TraybarApp::OnLButtonUp() {
    if (!m_dragging || m_hwnd == nullptr) {
        return;
    }
    const bool moved = m_dragMoved;
    m_dragging = false;
    m_dragMoved = false;
    if (GetCapture() == m_hwnd) {
        ReleaseCapture();  // WM_CAPTURECHANGED sees m_dragging == false and skips saving
    }
    if (moved) {
        SaveSettings();
    }
}

}  // namespace

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    EnablePerMonitorDpiAwareness();

    // Single instance per logged-on session. The mutex is released automatically
    // by the kernel if the process crashes.
    HANDLE singleInstanceMutex = nullptr;
    const MutexAcquireResult acquireResult = TryAcquireInstanceMutex(singleInstanceMutex);
    if (acquireResult == MutexAcquireResult::Failed) {
        OutputDebugStringW(L"traybar: CreateMutexW failed\n");
        return 1;
    }
    if (acquireResult == MutexAcquireResult::AlreadyExists) {
        if (NotifyExistingInstance()) {
            return 0;
        }
        // The owner may have exited between our mutex check and the notification.
        // Give it a short grace period to release the mutex, then try to become
        // the owner ourselves instead of leaving no instance running.
        for (int retry = 0; retry < 10 && singleInstanceMutex == nullptr; ++retry) {
            Sleep(50);
            if (TryAcquireInstanceMutex(singleInstanceMutex) == MutexAcquireResult::Failed) {
                break;
            }
        }
        if (singleInstanceMutex == nullptr) {
            OutputDebugStringW(L"traybar: failed to notify the existing instance\n");
            return 1;
        }
    }

    int exitCode = 1;
    {
        TraybarApp app(hInstance);
        exitCode = app.Run();
    }
    CloseHandle(singleInstanceMutex);
    return exitCode;
}
