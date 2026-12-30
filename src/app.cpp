#include "app.h"

#include <windowsx.h>

#include <d2d1helper.h>
#include <commdlg.h>
#include <shellapi.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>

#include "eink.h"
#include "file_assoc.h"
#include "resource.h"
#include "util.h"
#include "voice_name.h"

using Microsoft::WRL::ComPtr;

namespace bv {

namespace {

constexpr UINT kMsgOpenPending = WM_APP + 1;
constexpr UINT kMsgPdfBatchReady = WM_APP + 2;
constexpr UINT kMsgMediaPlayPause = WM_APP + 130;
constexpr UINT_PTR kTimerTtsPoll = 1;
constexpr int kHotkeyToggle = 1;
constexpr int kHotkeyStop = 2;
constexpr int kPdfInitialPages = 4;      // 首屏同步解析的页数
constexpr int kPdfBgBatchPages = 16;     // 后台每批解析并通知 UI 的页数
constexpr float kPlaceholderChapterHeight = 1.0f;  // 未加载页占位高度（保证可定位且各页位置唯一）

HHOOK g_mediaKeyHook = nullptr;
HWND g_mediaKeyHwnd = nullptr;

// 全局低级键盘钩子：捕获媒体播放/暂停键（VK_MEDIA_PLAY_PAUSE），
// 这样即使窗口在后台，耳机/键盘上的播放暂停键也能控制朗读。
LRESULT CALLBACK MediaKeyHookProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && g_mediaKeyHwnd != nullptr) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (kb != nullptr && kb->vkCode == VK_MEDIA_PLAY_PAUSE) {
            if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
                PostMessageW(g_mediaKeyHwnd, kMsgMediaPlayPause, 0, 0);
                return 1;
            }
            if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP) {
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

// 命令 ID（按钮 / 菜单复用）
enum CommandId : int {
    kCmdOpen = 1001,
    kCmdToggleSidebar = 1002,
    kCmdFontDec = 1003,
    kCmdFontInc = 1004,
    kCmdToggleTts = 1005,
    kCmdStopTts = 1006,
    kCmdMore = 1007,  // 旧版“更多”按钮（已移除，命令 ID 保留不用）
    kCmdPrevChapter = 1008,
    kCmdNextChapter = 1009,
    kCmdFullscreen = 1010,
    kCmdExit = 1011,
    kCmdMarginMenu = 1012,  // 工具栏“边距”下拉菜单
    kCmdRateMenu = 1013,    // 工具栏“语速”下拉菜单
    kCmdVoiceMenu = 1014,   // 工具栏“语音”下拉菜单
    kCmdFontMenu = 1015,    // 工具栏“字体”下拉菜单
    kCmdRegisterDefault = 1016,  // 设为默认打开程序（工具栏按钮已去掉，仅保留命令分支）
    kCmdRecentMenu = 1017,       // 工具栏“最近”下拉菜单
    kCmdEinkRefresh = 1018,      // 保留给内部命令表（界面不再提供按钮）
    kCmdReadFromHere = 1101,
    kCmdPauseResume = 1102,
    kCmdStopTts2 = 1103,
    kCmdCopyBlock = 1104,
    kCmdAbout = 1105,
    kCmdVoiceBase = 2000,  // +0 自动，+1..n 对应语音
    kCmdRateBase = 2100,   // +下标（0..4）
    kCmdFontBase = 2200,   // +下标（字体族）
    kCmdMarginBase = 2300, // +下标（左右留白预设）
    kCmdRecentBase = 2400, // +下标（最近文件列表，最多 kMaxRecent 条）
};

// 正文左右留白预设（DIP），工具“边距”菜单按此顺序列出。
struct MarginPreset {
    int dip;
    const wchar_t* label;
};
const MarginPreset kMarginPresets[] = {
    {16, L"很窄"}, {40, L"窄"}, {72, L"标准"}, {112, L"宽"}, {160, L"更宽"}, {240, L"超宽"},
};

// 白色背景主题。这些不是 constexpr：ApplyInkPalette() 会按 inkMode 把文字/边框
// 压到纯黑白（墨水屏灰阶极少，浅灰会被抖动成噪点）。
inline UINT32 kColPaper = 0xFFFFFF;
inline UINT32 kColSurface = 0xFFFFFF;
inline UINT32 kColSidebar = 0xF7F7F7;
inline UINT32 kColBorder = 0xE5E5E5;
inline UINT32 kColText = 0x1F1F1F;
inline UINT32 kColMuted = 0x7A7A7A;
constexpr UINT32 kColAccent = 0xB4532A;
constexpr UINT32 kColAccentHover = 0x9C4521;
constexpr UINT32 kColAccentSoft = 0xF5E6DE;
inline UINT32 kColCodeBg = 0xF3F4F6;
inline UINT32 kColQuoteBar = 0xBDBDBD;
inline UINT32 kColQuoteText = 0x4B5563;
inline UINT32 kColHover = 0xF0F0F0;
inline UINT32 kColScrollThumb = 0xC4C4C4;
inline UINT32 kColScrollThumbHot = 0x9A9A9A;

const wchar_t* const kFontFamilies[][2] = {
    {L"Microsoft YaHei", L"微软雅黑"},
    {L"SimSun", L"宋体"},
    {L"DengXian", L"等线"},
    {L"KaiTi", L"楷体"},
};

const int kRateValues[] = {-3, -1, 0, 2, 4, 6, 8, 10};
const wchar_t* const kRateLabels[] = {L"很慢", L"慢", L"正常", L"快", L"很快", L"更快", L"飞快", L"极速"};

D2D1_COLOR_F ColorOf(UINT32 rgb, float alpha = 1.0f) {
    return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, alpha);
}

bool PointInRectF(const D2D1_RECT_F& r, D2D1_POINT_2F p) {
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}

std::wstring EscapeMenuLabel(std::wstring s) {
    std::wstring out;
    out.reserve(s.size() + 8);
    for (wchar_t c : s) {
        if (c == L'&') {
            out += L"&&";
        } else if (c == L'\r' || c == L'\n' || c == L'\t') {
            out += L' ';
        } else {
            out += c;
        }
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------

MainWindow::MainWindow(HINSTANCE instance) : instance_(instance) {}

MainWindow::~MainWindow() {
    CancelPdfLoading();
    if (iconBig_ != nullptr) {
        DestroyIcon(iconBig_);
    }
    if (iconSmall_ != nullptr) {
        DestroyIcon(iconSmall_);
    }
    if (hotkeyToggleOk_) {
        UnregisterHotKey(hwnd_, kHotkeyToggle);
    }
    if (hotkeyStopOk_) {
        UnregisterHotKey(hwnd_, kHotkeyStop);
    }
    if (g_mediaKeyHook != nullptr) {
        UnhookWindowsHookEx(g_mediaKeyHook);
        g_mediaKeyHook = nullptr;
        g_mediaKeyHwnd = nullptr;
    }
}

bool MainWindow::RegisterWindowClass(HINSTANCE instance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &MainWindow::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    wc.lpszClassName = kMainWindowClass;
    if (RegisterClassExW(&wc) != 0) {
        return true;
    }
    return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

bool MainWindow::Create(const std::wstring& initialFile) {
    config_.Load();
    ApplyInkPalette();

    // 配置里的窗口宽高以 DIP 记录，按系统 DPI 换算成物理像素。
    UINT sysDpi = 96;
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 != nullptr) {
        using GetDpiForSystemFn = UINT(WINAPI*)();
        auto fn = reinterpret_cast<GetDpiForSystemFn>(reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForSystem")));
        if (fn != nullptr) {
            sysDpi = fn();
        }
    }
    const float createScale = sysDpi > 0 ? static_cast<float>(sysDpi) / 96.0f : 1.0f;

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int workW = work.right - work.left;
    int workH = work.bottom - work.top;
    int w = static_cast<int>((config_.winW > 0 ? config_.winW : 1180) * createScale);
    int h = static_cast<int>((config_.winH > 0 ? config_.winH : 820) * createScale);
    w = std::min(w, workW);
    h = std::min(h, workH);
    int x = config_.winX;
    int y = config_.winY;
    if (x == 0 && y == 0) {
        x = work.left + (workW - w) / 2;
        y = work.top + (workH - h) / 2;
    }
    // 确保窗口落在可见工作区内
    x = std::clamp(x, static_cast<int>(work.left), static_cast<int>(std::max<LONG>(work.left, work.right - w)));
    y = std::clamp(y, static_cast<int>(work.top), static_cast<int>(std::max<LONG>(work.top, work.bottom - h)));

    hwnd_ = CreateWindowExW(0, kMainWindowClass, kAppName, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, w, h, nullptr,
                            nullptr, instance_, this);
    if (hwnd_ == nullptr) {
        return false;
    }
    ShowWindow(hwnd_, config_.maximized ? SW_SHOWMAXIMIZED : SW_SHOW);
    UpdateWindow(hwnd_);

    if (!initialFile.empty()) {
        pendingOpenPath_ = initialFile;
        PostMessageW(hwnd_, kMsgOpenPending, 0, 0);
    } else if (!config_.recent.empty() && !config_.recent.front().path.empty()) {
        // 没有命令行文件时，默认打开上一次阅读的文件（最近阅读第一条）；
        // 文件已不存在或首次启动（无最近记录）时停留在欢迎页。
        const std::wstring& lastPath = config_.recent.front().path;
        const DWORD attr = GetFileAttributesW(lastPath.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            pendingOpenPath_ = lastPath;
            PostMessageW(hwnd_, kMsgOpenPending, 0, 0);
        }
    }
    return true;
}

bool MainWindow::OpenFileExternal(const std::wstring& path) {
    if (hwnd_ == nullptr) {
        return false;
    }
    if (IsIconic(hwnd_)) {
        ShowWindow(hwnd_, SW_RESTORE);
    }
    OpenFile(path);
    SetForegroundWindow(hwnd_);
    return true;
}

void MainWindow::OnCopyData(const COPYDATASTRUCT* cds) {
    if (cds == nullptr || cds->dwData != kCopyDataOpenFile || cds->lpData == nullptr ||
        cds->cbData < sizeof(wchar_t)) {
        return;
    }
    const size_t count = cds->cbData / sizeof(wchar_t);
    const wchar_t* data = static_cast<const wchar_t*>(cds->lpData);
    size_t len = 0;
    while (len < count && data[len] != L'\0') {
        ++len;
    }
    std::wstring path(data, len);
    pendingOpenPath_ = path;
    PostMessageW(hwnd_, kMsgOpenPending, 0, 0);
}

LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        if (self != nullptr) {
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return TRUE;
    }
    if (self == nullptr) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return self->HandleMessage(msg, wParam, lParam);
}

LRESULT MainWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            // 窗口图标：标题栏/任务栏/Alt+Tab 使用多尺寸 ico 中与目标尺寸最接近的帧
            iconBig_ = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                                     GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
                                                     LR_DEFAULTCOLOR));
            iconSmall_ = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                                       GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                                       LR_DEFAULTCOLOR));
            if (iconBig_ != nullptr) {
                SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(iconBig_));
            }
            if (iconSmall_ != nullptr) {
                SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconSmall_));
            }
            CreateGraphicResources();
            hotkeyToggleOk_ = RegisterHotKey(hwnd_, kHotkeyToggle, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'Z') != FALSE;
            hotkeyStopOk_ = RegisterHotKey(hwnd_, kHotkeyStop, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'S') != FALSE;
            g_mediaKeyHwnd = hwnd_;
            g_mediaKeyHook = SetWindowsHookExW(WH_KEYBOARD_LL, MediaKeyHookProc, nullptr, 0);
            mediaKeyHookOk_ = g_mediaKeyHook != nullptr;
            if (!mediaKeyHookOk_) {
                g_mediaKeyHwnd = nullptr;
            }
            DragAcceptFiles(hwnd_, TRUE);
            if (!hotkeyToggleOk_) {
                SetStatus(L"提示：全局热键 Ctrl+Alt+Z 已被其他程序占用", 8000);
            }
            return 0;
        }
        case WM_SIZE: {
            clientPxW_ = LOWORD(lParam);
            clientPxH_ = HIWORD(lParam);
            if (wParam != SIZE_MINIMIZED) {
                clientW_ = clientPxW_ / scale_;
                clientH_ = clientPxH_ / scale_;
                if (hwndRt_) {
                    hwndRt_->Resize(D2D1::SizeU(static_cast<UINT32>(std::max(1, clientPxW_)),
                                                static_cast<UINT32>(std::max(1, clientPxH_))));
                    rt_ = hwndRt_;
                }
                UpdateLayout();
                EnsureLayout();
                ClampScroll();
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_DPICHANGED: {
            const UINT dpi = HIWORD(wParam);
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            UpdateDpi(dpi, suggested);
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd_, &ps);
            (void)dc;
            Paint();
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = static_cast<LONG>(880 * scale_);
            mmi->ptMinTrackSize.y = static_cast<LONG>(600 * scale_);
            return 0;
        }
        case WM_MOUSEMOVE:
            OnMouseMove(lParam);
            return 0;
        case WM_MOUSELEAVE:
            mouseTracking_ = false;
            hoverButtonId_ = 0;
            hoverScrollbar_ = false;
            hoverWelcome_ = -1;
            hoverTocRow_ = -1;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN:
            OnLButtonDown(lParam);
            return 0;
        case WM_LBUTTONUP:
            OnLButtonUp(lParam);
            return 0;
        case WM_LBUTTONDBLCLK:
            OnLButtonDblClk(lParam);
            return 0;
        case WM_RBUTTONUP:
            OnRButtonUp(lParam);
            return 0;
        case WM_MOUSEWHEEL:
            OnMouseWheel(wParam, lParam);
            return 0;
        case WM_KEYDOWN:
            if (OnKeyDown(wParam)) {
                return 0;
            }
            break;
        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(hwnd_, &pt);
                D2D1_POINT_2F p{pt.x / scale_, pt.y / scale_};
                LPCWSTR cursorId = IDC_ARROW;
                if (hoverButtonId_ != 0 || hoverTocRow_ >= 0 || hoverWelcome_ >= 0 || hoverScrollbar_ ||
                    draggingScrollbar_) {
                    cursorId = IDC_HAND;
                } else if (hasDoc_ && InContent(p)) {
                    cursorId = IDC_IBEAM;
                }
                SetCursor(LoadCursorW(nullptr, cursorId));
                return TRUE;
            }
            break;
        }
        case WM_HOTKEY: {
            if (wParam == kHotkeyToggle) {
                ToggleReading();
                return 0;
            }
            if (wParam == kHotkeyStop) {
                StopReading();
                return 0;
            }
            return 0;
        }
        case WM_APPCOMMAND: {
            const int cmd = static_cast<int>(GET_APPCOMMAND_LPARAM(lParam) & 0x7FFF);
            if (cmd == APPCOMMAND_MEDIA_PLAY_PAUSE) {
                HandleMediaPlayPause();
                return TRUE;
            }
            break;
        }
        case WM_TIMER: {
            if (wParam == kTimerTtsPoll) {
                PollUtterance();
                return 0;
            }
            return 0;
        }
        case WM_COMMAND: {
            const int id = LOWORD(wParam);
            if (id >= 1000) {
                ExecuteCommand(id);
                return 0;
            }
            break;
        }
        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wParam);
            UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            if (count > 0) {
                std::vector<wchar_t> buf(32768, L'\0');
                if (DragQueryFileW(drop, 0, buf.data(), static_cast<UINT>(buf.size())) > 0) {
                    std::wstring path(buf.data());
                    DragFinish(drop);
                    OpenFile(path);
                    return 0;
                }
            }
            DragFinish(drop);
            return 0;
        }
        case WM_COPYDATA:
            OnCopyData(reinterpret_cast<const COPYDATASTRUCT*>(lParam));
            return TRUE;
        case WM_CLOSE: {
            SaveCurrentPosition();
            if (!fullscreen_) {
                WINDOWPLACEMENT wp{};
                wp.length = sizeof(wp);
                if (GetWindowPlacement(hwnd_, &wp)) {
                    config_.maximized = (wp.showCmd == SW_SHOWMAXIMIZED || wp.showCmd == SW_SHOWMAXIMIZED);
                    RECT r = wp.rcNormalPosition;
                    config_.winX = r.left;
                    config_.winY = r.top;
                    config_.winW = static_cast<int>((r.right - r.left) / scale_);
                    config_.winH = static_cast<int>((r.bottom - r.top) / scale_);
                }
            }
            config_.Save();
            DestroyWindow(hwnd_);
            return 0;
        }
        case WM_DESTROY: {
            CancelPdfLoading();
            StopReadingSilently();
            if (hotkeyToggleOk_) {
                UnregisterHotKey(hwnd_, kHotkeyToggle);
                hotkeyToggleOk_ = false;
            }
            if (hotkeyStopOk_) {
                UnregisterHotKey(hwnd_, kHotkeyStop);
                hotkeyStopOk_ = false;
            }
            if (g_mediaKeyHook != nullptr) {
                UnhookWindowsHookEx(g_mediaKeyHook);
                g_mediaKeyHook = nullptr;
                mediaKeyHookOk_ = false;
            }
            g_mediaKeyHwnd = nullptr;
            KillTimer(hwnd_, kTimerTtsPoll);
            if (iconBig_ != nullptr) {
                DestroyIcon(iconBig_);
                iconBig_ = nullptr;
            }
            if (iconSmall_ != nullptr) {
                DestroyIcon(iconSmall_);
                iconSmall_ = nullptr;
            }
            PostQuitMessage(0);
            return 0;
        }
        case WM_NCDESTROY: {
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            break;
        }
        default:
            break;
    }

    // 自定义消息
    if (msg == kMsgOpenPending) {
        std::wstring path = pendingOpenPath_;
        pendingOpenPath_.clear();
        if (!path.empty()) {
            OpenFile(path);
        }
        return 0;
    }
    if (msg == kMsgPdfBatchReady) {
        OnPdfBatchReady();
        return 0;
    }
    if (msg == kMsgMediaPlayPause) {
        HandleMediaPlayPause();
        return 0;
    }
    if (msg >= WM_BV_QUERY_LOADED && msg <= WM_BV_QUERY_VOICE_INDEX) {
        switch (msg) {
            case WM_BV_QUERY_LOADED:
                return hasDoc_ ? 1 : 0;
            case WM_BV_QUERY_TTS_STATE:
                return static_cast<LRESULT>(ttsState_);
            case WM_BV_QUERY_CHAPTER:
                return chapter_;
            case WM_BV_QUERY_CHAPTER_COUNT:
                return hasDoc_ ? static_cast<LRESULT>(doc_.chapters.size()) : 0;
            case WM_BV_QUERY_PERCENT:
                return CurrentPercent();
            case WM_BV_QUERY_UTTERANCE:
                return utterIdx_;
            case WM_BV_QUERY_UTTERANCE_COUNT:
                return static_cast<LRESULT>(utterances_.size());
            case WM_BV_QUERY_FONT_SIZE:
                return config_.fontSize;
            case WM_BV_QUERY_SIDEBAR:
                return config_.sidebarVisible ? 1 : 0;
            case WM_BV_QUERY_SCROLL:
                return static_cast<LRESULT>(std::lround(scrollY_));
            case WM_BV_QUERY_HOTKEY_OK:
                return (hotkeyToggleOk_ ? 1 : 0) | (hotkeyStopOk_ ? 2 : 0);
            case WM_BV_QUERY_MEDIA_KEY_OK:
                return mediaKeyHookOk_ ? 1 : 0;
            case WM_BV_QUERY_MARGIN_X:
                return config_.marginX;
            case WM_BV_QUERY_CONTENT_LEFT: {
                const ChapterLayout* lay = LayoutAt(chapter_);
                return (lay && lay->IsValid()) ? static_cast<LRESULT>(std::lround(lay->ContentLeft())) : -1;
            }
            case WM_BV_QUERY_IMAGE_COUNT: {
                if (!hasDoc_ || chapter_ < 0 || chapter_ >= static_cast<int>(doc_.chapters.size())) {
                    return 0;
                }
                int n = 0;
                for (const auto& b : doc_.chapters[static_cast<size_t>(chapter_)].blocks) {
                    if (b.style == BlockStyle::Image) {
                        ++n;
                    }
                }
                return n;
            }
            case WM_BV_QUERY_IMAGE_LOADED: {
                if (!hasDoc_ || chapter_ < 0 || chapter_ >= static_cast<int>(doc_.chapters.size())) {
                    return 0;
                }
                int n = 0;
                for (const auto& b : doc_.chapters[static_cast<size_t>(chapter_)].blocks) {
                    if (b.style == BlockStyle::Image && !b.imageBytes.empty() && b.imageWidth > 0 && b.imageHeight > 0) {
                        ++n;
                    }
                }
                return n;
            }
            case WM_BV_QUERY_IMAGE_CACHE:
                return static_cast<LRESULT>(imageCache_.size());
            case WM_BV_QUERY_LOADING:
                return (hasDoc_ && doc_.loading) ? 1 : 0;
            case WM_BV_QUERY_VOICE_COUNT:
                EnsureTts();
                return static_cast<LRESULT>(tts_.Voices().size());
            case WM_BV_QUERY_VOICE_INDEX:
                EnsureTts();
                return static_cast<LRESULT>(tts_.SelectedVoiceIndex());
            default:
                break;
        }
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

// ---------------------------------------------------------------------------
// 图形资源
// ---------------------------------------------------------------------------

void MainWindow::CreateGraphicResources() {
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory_.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                       reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()));
    CreateUiFormats();
    UINT dpi = 96;
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 != nullptr) {
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        auto fn = reinterpret_cast<GetDpiForWindowFn>(reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForWindow")));
        if (fn != nullptr) {
            dpi = fn(hwnd_);
        }
    }
    if (dpi == 0) {
        dpi = 96;
    }
    dpi_ = static_cast<float>(dpi);
    scale_ = dpi_ / 96.0f;
}

void MainWindow::CreateUiFormats() {
    if (!dwrite_) {
        return;
    }
    auto make = [&](float size, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT ha, DWRITE_PARAGRAPH_ALIGNMENT va,
                    bool wrap, bool trim, ComPtr<IDWriteTextFormat>& out) {
        out.Reset();
        HRESULT hr = dwrite_->CreateTextFormat(L"Microsoft YaHei", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                               DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", out.GetAddressOf());
        if (FAILED(hr) || !out) {
            return;
        }
        out->SetTextAlignment(ha);
        out->SetParagraphAlignment(va);
        out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (trim) {
            if (!ellipsis_) {
                dwrite_->CreateEllipsisTrimmingSign(out.Get(), &ellipsis_);
            }
            DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            out->SetTrimming(&trimming, ellipsis_.Get());
        }
    };

    make(14.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         true, fmtUi_);
    make(14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         true, fmtUiBold_);
    make(14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         false, fmtUiCenter_);
    make(12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         true, fmtSmall_);
    make(12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         false, fmtSmallRight_);
    make(12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         false, fmtSmallCenter_);
    make(13.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         true, fmtToc_);
    make(13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         true, fmtTocBold_);
    make(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         false, fmtSidebarHeader_);
    make(42.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, false,
         fmtWelcomeTitle_);
    make(15.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         false, fmtWelcomeSub_);
    make(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         false, fmtWelcomeSection_);
    make(15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         true, fmtRecentTitle_);
    make(12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         true, fmtRecentPath_);
    make(13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         false, fmtRecentPct_);
    make(12.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
         false, fmtHint_);
}

void MainWindow::CreateBrushes() {
    if (!rt_) {
        return;
    }
    auto make = [&](ComPtr<ID2D1SolidColorBrush>& b, UINT32 rgb, float a = 1.0f) {
        b.Reset();
        rt_->CreateSolidColorBrush(ColorOf(rgb, a), b.GetAddressOf());
    };
    make(brushBg_, kColPaper);
    make(brushSurface_, kColSurface);
    make(brushSidebar_, kColSidebar);
    make(brushBorder_, kColBorder);
    make(brushText_, kColText);
    make(brushMuted_, kColMuted);
    make(brushAccent_, kColAccent);
    make(brushAccentHover_, kColAccentHover);
    make(brushAccentSoft_, kColAccentSoft);
    make(brushCodeBg_, kColCodeBg);
    make(brushQuoteBar_, kColQuoteBar);
    make(brushQuoteText_, kColQuoteText);
    make(brushWhite_, 0xFFFFFF);
    make(brushHover_, kColHover);
    make(brushScrollThumb_, kColScrollThumb);
    make(brushScrollThumbHot_, kColScrollThumbHot);
}

bool MainWindow::EnsureRenderTarget() {
    if (hwndRt_) {
        rt_ = hwndRt_;
        return true;
    }
    if (!d2dFactory_ || clientPxW_ <= 0 || clientPxH_ <= 0) {
        return false;
    }
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
    props.dpiX = dpi_;
    props.dpiY = dpi_;
    D2D1_HWND_RENDER_TARGET_PROPERTIES hprops =
        D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(static_cast<UINT32>(clientPxW_), static_cast<UINT32>(clientPxH_)));
    HRESULT hr = d2dFactory_->CreateHwndRenderTarget(props, hprops, hwndRt_.GetAddressOf());
    if (FAILED(hr) || !hwndRt_) {
        hwndRt_.Reset();
        return false;
    }
    rt_ = hwndRt_;
    CreateBrushes();
    EnsureLogoBitmap();
    ApplyInkRendering();
    return true;
}

// 墨水屏只有很少灰阶：浅灰底与浅灰字会被面板抖动成噪点，所以墨水模式下
// 把正文压到纯黑、弱化文字加深、边框加深到可见，灰底一律拉白。
void MainWindow::ApplyInkPalette() {
    if (config_.inkMode <= 0) {
        kColSidebar = 0xF7F7F7;
        kColBorder = 0xE5E5E5;
        kColText = 0x1F1F1F;
        kColMuted = 0x7A7A7A;
        kColCodeBg = 0xF3F4F6;
        kColQuoteBar = 0xBDBDBD;
        kColQuoteText = 0x4B5563;
        kColHover = 0xF0F0F0;
        kColScrollThumb = 0xC4C4C4;
        kColScrollThumbHot = 0x9A9A9A;
        return;
    }
    kColSidebar = 0xFFFFFF;
    kColBorder = 0x9E9E9E;
    kColText = 0x000000;
    kColMuted = 0x555555;
    kColCodeBg = 0xFFFFFF;
    kColQuoteBar = 0x4A4A4A;
    kColQuoteText = 0x1A1A1A;
    kColHover = 0xE6E6E6;
    kColScrollThumb = 0x808080;
    kColScrollThumbHot = 0x4A4A4A;
}

// 墨水屏只有 1～16 级灰阶，ClearType 的子像素彩色边缘会变成灰噪，
// 所以墨水模式一律走灰度抗锯齿，并用自定义渲染参数抵消 DWrite 默认 gamma
// 造成的“笔画变细”。inkMode=3 更彻底：直接关掉抗锯齿，字形只有黑/白两级，
// 面板再怎么抖动也不会出现字边灰噪。
void MainWindow::ApplyInkRendering() {
    if (!rt_) {
        return;
    }
    if (config_.inkMode <= 0) {
        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        rt_->SetTextRenderingParams(nullptr);
        inkParams_.Reset();
        return;
    }
    // inkMode=3 曾试过 D2D 的 ALIASED（字形二值、无灰边），但 HWND 目标不支持，
    // EndDraw 会持续失败导致窗口不再重绘，所以 3 与 2 等价：灰度 + 强对比。
    if (dwrite_) {
        const FLOAT gamma = (config_.inkMode >= 2) ? 0.5f : 1.0f;
        const FLOAT enhancedContrast = (config_.inkMode >= 2) ? 1.0f : 0.5f;
        ComPtr<IDWriteRenderingParams> params;
        HRESULT hr = dwrite_->CreateCustomRenderingParams(gamma, enhancedContrast, 0.0f, DWRITE_PIXEL_GEOMETRY_RGB,
                                                          DWRITE_RENDERING_MODE_NATURAL, params.GetAddressOf());
        if (SUCCEEDED(hr) && params) {
            inkParams_ = params;
        }
    }
    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (inkParams_) {
        rt_->SetTextRenderingParams(inkParams_.Get());
    }
}

void MainWindow::EnsureLogoBitmap() {
    if (logoBitmap_ || !rt_) {
        return;
    }
    // 从内嵌 RCDATA 的 256x256 PNG 解码欢迎页 logo
    HRSRC res = FindResourceW(instance_, MAKEINTRESOURCEW(IDR_LOGO_PNG), RT_RCDATA);
    if (res == nullptr) {
        return;
    }
    const DWORD size = SizeofResource(instance_, res);
    HGLOBAL handle = LoadResource(instance_, res);
    const void* ptr = handle != nullptr ? LockResource(handle) : nullptr;
    if (ptr == nullptr || size == 0) {
        return;
    }
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        return;
    }
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(static_cast<BYTE*>(const_cast<void*>(ptr)), size))) {
        return;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder))) {
        return;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) {
        return;
    }
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0f,
                                     WICBitmapPaletteTypeCustom))) {
        return;
    }
    rt_->CreateBitmapFromWicBitmap(converter.Get(), nullptr, logoBitmap_.GetAddressOf());
}

ComPtr<ID2D1Bitmap> MainWindow::GetImageBitmap(const Block& block, const std::wstring& cacheKey) {
    if (!rt_ || block.imageBytes.empty() || cacheKey.empty()) {
        return nullptr;
    }
    auto it = imageCache_.find(cacheKey);
    if (it != imageCache_.end()) {
        return it->second;
    }
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        return nullptr;
    }
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(block.imageBytes.data()),
                                            static_cast<DWORD>(block.imageBytes.size())))) {
        return nullptr;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) {
        return nullptr;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) {
        return nullptr;
    }
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0f,
                                     WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }
    ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(rt_->CreateBitmapFromWicBitmap(converter.Get(), nullptr, bmp.GetAddressOf())) || !bmp) {
        return nullptr;
    }
    imageCache_[cacheKey] = bmp;
    return bmp;
}

void MainWindow::PaintImageBlock(const Block& block, const BlockLayout& bl, const std::wstring& cacheKey, float baseX,
                                 float contentW, float top) {
    if (!rt_) {
        return;
    }
    const float x = baseX + std::max(0.0f, (contentW - bl.imageW) * 0.5f);
    const D2D1_RECT_F rect = D2D1::RectF(x, top, x + bl.imageW, top + bl.imageH);
    ComPtr<ID2D1Bitmap> bmp = GetImageBitmap(block, cacheKey);
    if (bmp) {
        rt_->DrawBitmap(bmp.Get(), rect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        return;
    }
    // 缺失/无法解码的图片：绘制占位框并显示替代文字或提示。
    FillRoundRect(rect, 8.0f, brushCodeBg_.Get());
    DrawRoundRect(rect, 8.0f, brushBorder_.Get());
    std::wstring msg;
    if (!block.imageAlt.empty()) {
        msg = L"图片：" + block.imageAlt;
    } else if (!block.imageSrc.empty()) {
        msg = L"图片：" + block.imageSrc;
    } else {
        msg = L"图片无法显示";
    }
    DrawTextInRect(msg, D2D1::RectF(rect.left + 12.0f, rect.top, rect.right - 12.0f, rect.bottom), fmtSmallCenter_.Get(),
                   brushMuted_.Get());
}

void MainWindow::DiscardRenderTarget() {
    rt_.Reset();
    hwndRt_.Reset();
    logoBitmap_.Reset();
    imageCache_.clear();
    brushBg_.Reset();
    brushSurface_.Reset();
    brushSidebar_.Reset();
    brushBorder_.Reset();
    brushText_.Reset();
    brushMuted_.Reset();
    brushAccent_.Reset();
    brushAccentHover_.Reset();
    brushAccentSoft_.Reset();
    brushCodeBg_.Reset();
    brushQuoteBar_.Reset();
    brushQuoteText_.Reset();
    brushWhite_.Reset();
    brushHover_.Reset();
    brushScrollThumb_.Reset();
    brushScrollThumbHot_.Reset();
}

void MainWindow::UpdateDpi(UINT dpi, const RECT* suggested) {
    if (dpi == 0) {
        dpi = 96;
    }
    dpi_ = static_cast<float>(dpi);
    scale_ = dpi_ / 96.0f;
    if (hwndRt_) {
        hwndRt_->SetDpi(dpi_, dpi_);
        rt_ = hwndRt_;
        ApplyInkRendering();
    }
    if (suggested != nullptr) {
        SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    clientPxW_ = rc.right - rc.left;
    clientPxH_ = rc.bottom - rc.top;
    clientW_ = clientPxW_ / scale_;
    clientH_ = clientPxH_ / scale_;
    UpdateLayout();
    EnsureLayout();
    ClampScroll();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// 布局计算
// ---------------------------------------------------------------------------

void MainWindow::UpdateLayout() {
    clientW_ = std::max(1.0f, clientW_);
    clientH_ = std::max(1.0f, clientH_);
    topBarH_ = 52.0f;
    sidebarW_ = 276.0f;
    contentAreaX_ = (hasDoc_ && config_.sidebarVisible) ? sidebarW_ : 0.0f;
    contentAreaY_ = topBarH_;
    contentBottom_ = clientH_;
    contentAreaW_ = std::max(100.0f, clientW_ - contentAreaX_);
    contentAreaH_ = std::max(40.0f, contentBottom_ - contentAreaY_);
    BuildButtons();
    BuildTocRows();
    UpdateWelcomeLayout();
}

void MainWindow::BuildButtons() {
    buttons_.clear();
    const float btnH = 34.0f;
    const float gap = 4.0f;
    const float y = (topBarH_ - btnH) * 0.5f;
    const float left = 14.0f;
    const float right = 14.0f;

    float lx = left;
    auto addLeft = [&](int id, const std::wstring& label, float w, bool accent) {
        buttons_.push_back({id, label, D2D1::RectF(lx, y, lx + w, y + btnH), accent});
        lx += w + gap;
    };

    // 右侧按钮从右往左排布（“更多”已取消；“默认程序”“退出”按钮已去掉，分别走命令行与系统关闭）：
    //   A−  A+  边距▾  字体▾  语音▾  语速▾  ▶朗读  ■停止  全屏  帮助
    float rx = clientW_ - right;
    float rightStart = rx;
    auto addRight = [&](int id, const std::wstring& label, float w, bool accent) {
        rx -= w;
        buttons_.push_back({id, label, D2D1::RectF(rx, y, rx + w, y + btnH), accent});
        rightStart = rx;
        rx -= gap;
    };
    addRight(kCmdAbout, L"帮助", 48.0f, false);
    addRight(kCmdFullscreen, L"全屏", 48.0f, false);
    if (hasDoc_) {
        addRight(kCmdStopTts, L"■ 停止", 62.0f, false);
        std::wstring ttsLabel = L"▶ 朗读";
        if (ttsState_ == TtsState::Playing) {
            ttsLabel = L"Ⅱ 暂停";
        } else if (ttsState_ == TtsState::Paused) {
            ttsLabel = L"▶ 继续";
        }
        addRight(kCmdToggleTts, ttsLabel, 82.0f, true);
        addRight(kCmdRateMenu, L"语速 ▾", 60.0f, false);
        addRight(kCmdVoiceMenu, L"语音 ▾", 60.0f, false);
        addRight(kCmdFontMenu, L"字体 ▾", 60.0f, false);
        addRight(kCmdMarginMenu, L"边距 ▾", 60.0f, false);
        addRight(kCmdFontInc, L"A+", 36.0f, false);
        addRight(kCmdFontDec, L"A−", 36.0f, false);
    }

    // 左侧：目录、打开、最近；窗口足够宽时再追加“上一章 / 下一章”（窄窗口自动收起，避免与右侧按钮重叠）
    if (hasDoc_) {
        addLeft(kCmdToggleSidebar, L"目录", 48.0f, false);
    }
    addLeft(kCmdOpen, L"打开", 48.0f, false);
    addLeft(kCmdRecentMenu, L"最近 ▾", 64.0f, false);
    if (hasDoc_ && rightStart - lx >= 56.0f * 2 + gap + 8.0f) {
        addLeft(kCmdPrevChapter, L"上一章", 56.0f, false);
        addLeft(kCmdNextChapter, L"下一章", 56.0f, false);
    }
}

void MainWindow::UpdateWelcomeLayout() {
    welcomeOpenRect_ = {};
    recentRects_.clear();
    welcomeLogoRect_ = {};
    if (hasDoc_) {
        return;
    }
    const float cx = clientW_ * 0.5f;
    const float colW = std::min(640.0f, std::max(320.0f, clientW_ - 80.0f));
    const float colX = (clientW_ - colW) * 0.5f;
    const float availH = contentAreaH_;
    const int totalRecent = static_cast<int>(config_.recent.size());
    const int shownRecent = std::min(totalRecent, 5);
    float need = 76.0f + 14.0f + 58.0f + 38.0f + 46.0f + 30.0f;
    if (shownRecent > 0) {
        need += 30.0f + shownRecent * 60.0f;
    }
    float y = contentAreaY_ + std::max(20.0f, (availH - need) * 0.30f);
    welcomeLogoRect_ = D2D1::RectF(cx - 38.0f, y, cx + 38.0f, y + 76.0f);
    y += 76.0f + 14.0f;
    y += 58.0f + 38.0f;  // 标题 + 副标题 + 间距（副标题占 titleTop+58..88）
    welcomeOpenRect_ = D2D1::RectF(cx - 128.0f, y, cx + 128.0f, y + 46.0f);
    y += 46.0f + 30.0f;
    const float bottomLimit = clientH_ - 80.0f;
    if (shownRecent > 0) {
        y += 30.0f;  // 小标题
        for (int i = 0; i < shownRecent; ++i) {
            if (y + 56.0f > bottomLimit) {
                break;
            }
            recentRects_.push_back(D2D1::RectF(colX, y, colX + colW, y + 54.0f));
            y += 54.0f + 6.0f;
        }
    }
}

void MainWindow::BuildTocRows() {
    tocRows_.clear();
    tocContentHeight_ = 0.0f;
    if (!hasDoc_) {
        sidebarScroll_ = 0.0f;
        return;
    }
    const float rowH = 34.0f;
    float y = 0.0f;
    tocRows_.reserve(doc_.toc.size());
    for (int i = 0; i < static_cast<int>(doc_.toc.size()); ++i) {
        TocRow row;
        row.tocIndex = i;
        row.y = y;
        row.height = rowH;
        tocRows_.push_back(row);
        y += rowH;
    }
    tocContentHeight_ = y;
    const float viewH = std::max(10.0f, contentBottom_ - topBarH_ - 44.0f);
    sidebarScroll_ = std::clamp(sidebarScroll_, 0.0f, std::max(0.0f, tocContentHeight_ - viewH));
}

void MainWindow::ScrollTocToActive() {
    if (!hasDoc_ || tocRows_.empty()) {
        return;
    }
    const int active = ActiveTocIndex();
    if (active < 0 || active >= static_cast<int>(tocRows_.size())) {
        return;
    }
    const TocRow& row = tocRows_[static_cast<size_t>(active)];
    const float viewH = std::max(10.0f, contentBottom_ - topBarH_ - 44.0f);
    if (row.y < sidebarScroll_) {
        sidebarScroll_ = row.y;
    } else if (row.y + row.height > sidebarScroll_ + viewH) {
        sidebarScroll_ = row.y + row.height - viewH;
    }
    sidebarScroll_ = std::clamp(sidebarScroll_, 0.0f, std::max(0.0f, tocContentHeight_ - viewH));
}

void MainWindow::ClearLayouts() {
    chapterLayouts_.clear();
    docTotalHeight_ = 0.0f;
    builtLayoutValid_ = false;
    builtViewWidth_ = -1.0f;
    // 排版重建后旧的 IDWriteTextLayout 已释放，下划线标记作废。
    ulChapter_ = -1;
    ulBlock_ = -1;
    ulStart_ = 0;
    ulLen_ = 0;
}

const ChapterLayout* MainWindow::LayoutAt(int chapter) const {
    if (chapter < 0 || chapter >= static_cast<int>(chapterLayouts_.size())) {
        return nullptr;
    }
    return chapterLayouts_[static_cast<size_t>(chapter)].layout.get();
}

float MainWindow::ChapterTop(int chapter) const {
    if (chapter < 0) {
        return 0.0f;
    }
    if (chapter >= static_cast<int>(chapterLayouts_.size())) {
        return docTotalHeight_;
    }
    return chapterLayouts_[static_cast<size_t>(chapter)].top;
}

int MainWindow::ChapterAtGlobalY(float globalY) const {
    if (chapterLayouts_.empty()) {
        return 0;
    }
    if (globalY <= 0.0f) {
        return 0;
    }
    int lo = 0;
    int hi = static_cast<int>(chapterLayouts_.size()) - 1;
    int ans = 0;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (chapterLayouts_[static_cast<size_t>(mid)].top <= globalY + 0.01f) {
            ans = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return ans;
}

void MainWindow::SyncChapterFromScroll() {
    if (!hasDoc_ || doc_.chapters.empty() || chapterLayouts_.empty()) {
        return;
    }
    chapter_ = std::clamp(ChapterAtGlobalY(scrollY_), 0, static_cast<int>(doc_.chapters.size()) - 1);
}

void MainWindow::EnsureLayout() {
    if (!hasDoc_ || doc_.chapters.empty()) {
        return;
    }
    if (chapter_ < 0) {
        chapter_ = 0;
    }
    if (chapter_ >= static_cast<int>(doc_.chapters.size())) {
        chapter_ = static_cast<int>(doc_.chapters.size()) - 1;
    }
    ReaderTheme theme;
    theme.bodySize = static_cast<float>(config_.fontSize);
    theme.fontFamily = config_.fontFamily;
    theme.codeFamily = L"Consolas";
    theme.marginX = static_cast<float>(config_.marginX);
    theme.maxImageHeight = std::clamp(contentAreaH_ * 0.78f, 200.0f, 720.0f);

    const bool sameTheme = builtLayoutValid_ && builtViewWidth_ == contentAreaW_ && builtBodySize_ == theme.bodySize &&
                           builtMarginX_ == theme.marginX && builtMaxImageH_ == theme.maxImageHeight &&
                           builtFontFamily_ == theme.fontFamily && builtCodeFamily_ == theme.codeFamily;
    auto refreshTops = [&]() {
        float y = 0.0f;
        for (size_t i = 0; i < chapterLayouts_.size(); ++i) {
            ChapterSlot& slot = chapterLayouts_[i];
            slot.top = y;
            float h = 0.0f;
            if (slot.layout && slot.layout->IsValid()) {
                h = slot.layout->TotalHeight();
            } else if (i < doc_.chapters.size() && doc_.chapters[i].placeholder) {
                h = kPlaceholderChapterHeight;
            }
            y += h;
        }
        docTotalHeight_ = y;
    };
    if (!sameTheme) {
        // 全文连续滚动：一次性排好所有已加载章节，未解析的 PDF 页只占一个极小高度。
        chapterLayouts_.clear();
        chapterLayouts_.resize(doc_.chapters.size());
        for (int i = 0; i < static_cast<int>(doc_.chapters.size()); ++i) {
            if (doc_.chapters[static_cast<size_t>(i)].placeholder) {
                continue;
            }
            auto lay = std::make_unique<ChapterLayout>();
            lay->Build(doc_.chapters[static_cast<size_t>(i)], dwrite_.Get(), theme, contentAreaW_);
            chapterLayouts_[static_cast<size_t>(i)].layout = std::move(lay);
        }
        refreshTops();
        builtViewWidth_ = contentAreaW_;
        builtBodySize_ = theme.bodySize;
        builtMarginX_ = theme.marginX;
        builtMaxImageH_ = theme.maxImageHeight;
        builtFontFamily_ = theme.fontFamily;
        builtCodeFamily_ = theme.codeFamily;
        builtLayoutValid_ = true;
        return;
    }

    // 同一主题下：后台 PDF 分批到达时只补齐新增/新解析页面的排版，并重算各章起始位置。
    bool changed = false;
    if (chapterLayouts_.size() != doc_.chapters.size()) {
        chapterLayouts_.resize(doc_.chapters.size());
        changed = true;
    }
    for (int i = 0; i < static_cast<int>(doc_.chapters.size()); ++i) {
        ChapterSlot& slot = chapterLayouts_[static_cast<size_t>(i)];
        if (slot.layout != nullptr || doc_.chapters[static_cast<size_t>(i)].placeholder) {
            continue;
        }
        auto lay = std::make_unique<ChapterLayout>();
        lay->Build(doc_.chapters[static_cast<size_t>(i)], dwrite_.Get(), theme, contentAreaW_);
        slot.layout = std::move(lay);
        changed = true;
    }
    if (changed) {
        refreshTops();
    }
}

void MainWindow::RelayoutPreservingPosition() {
    if (!hasDoc_) {
        UpdateLayout();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    const int oldChapter = chapter_;
    const int topBlock = TopBlockIndex();
    ClearLayouts();
    UpdateLayout();
    EnsureLayout();
    if (oldChapter >= 0 && oldChapter < static_cast<int>(doc_.chapters.size())) {
        chapter_ = oldChapter;
        const ChapterLayout* lay = LayoutAt(oldChapter);
        float local = 0.0f;
        if (topBlock > 0 && lay && lay->IsValid() && topBlock < lay->BlockCount()) {
            local = std::max(0.0f, lay->BlockTop(topBlock) - 12.0f);
        }
        scrollY_ = ChapterTop(oldChapter) + local;
    }
    ClampScroll();
    if (oldChapter >= 0 && oldChapter < static_cast<int>(doc_.chapters.size())) {
        chapter_ = oldChapter;  // 内容短于视口时滚动无法表示章节，保留显式章节
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

float MainWindow::MaxScroll() const {
    if (!builtLayoutValid_ || chapterLayouts_.empty()) {
        return 0.0f;
    }
    return std::max(0.0f, docTotalHeight_ - contentAreaH_);
}

void MainWindow::ClampScroll() {
    scrollY_ = std::clamp(scrollY_, 0.0f, MaxScroll());
    SyncChapterFromScroll();
    const float viewH = std::max(10.0f, contentBottom_ - topBarH_ - 44.0f);
    sidebarScroll_ = std::clamp(sidebarScroll_, 0.0f, std::max(0.0f, tocContentHeight_ - viewH));
}

int MainWindow::TopBlockIndex() const {
    const ChapterLayout* lay = LayoutAt(chapter_);
    if (!hasDoc_ || !lay || !lay->IsValid() || doc_.chapters.empty()) {
        return 0;
    }
    const float localY = scrollY_ - ChapterTop(chapter_);
    int idx = lay->FirstVisibleBlock(localY);
    const int count = lay->BlockCount();
    if (count <= 0) {
        return 0;
    }
    return std::clamp(idx, 0, count - 1);
}

int MainWindow::CurrentPercent() const {
    if (!hasDoc_ || doc_.totalChars <= 0 || doc_.chapters.empty()) {
        return 0;
    }
    const int ch = std::clamp(chapter_, 0, static_cast<int>(doc_.chapters.size()) - 1);
    const Chapter& chapter = doc_.chapters[static_cast<size_t>(ch)];
    int charPos = chapter.docStart;
    const int blockIdx = TopBlockIndex();
    if (blockIdx >= 0 && blockIdx < static_cast<int>(chapter.blocks.size())) {
        charPos = chapter.blocks[static_cast<size_t>(blockIdx)].docStart;
    }
    if (builtLayoutValid_ && MaxScroll() > 0.0f && scrollY_ >= MaxScroll() - 1.5f) {
        charPos = doc_.totalChars;
    }
    const double ratio = static_cast<double>(charPos) / static_cast<double>(doc_.totalChars);
    return std::clamp(static_cast<int>(std::lround(ratio * 100.0)), 0, 100);
}

int MainWindow::ActiveTocIndex() const {
    if (!hasDoc_ || doc_.toc.empty()) {
        return -1;
    }
    const int topBlock = TopBlockIndex();
    int active = 0;
    for (int i = 0; i < static_cast<int>(doc_.toc.size()); ++i) {
        const TocEntry& e = doc_.toc[static_cast<size_t>(i)];
        if (e.chapter < chapter_ || (e.chapter == chapter_ && e.block <= topBlock)) {
            active = i;
        } else {
            break;
        }
    }
    return active;
}

D2D1_RECT_F MainWindow::ScrollbarThumbRect(bool& visible) const {
    visible = false;
    if (!hasDoc_ || !builtLayoutValid_ || chapterLayouts_.empty()) {
        return D2D1::RectF(0, 0, 0, 0);
    }
    const float total = docTotalHeight_;
    const float viewH = contentAreaH_;
    if (total <= viewH + 1.0f) {
        return D2D1::RectF(0, 0, 0, 0);
    }
    visible = true;
    const float trackX = contentAreaX_ + contentAreaW_ - 10.0f;
    const float trackTop = contentAreaY_ + 8.0f;
    const float trackH = std::max(20.0f, viewH - 16.0f);
    const float thumbH = std::max(40.0f, std::min(trackH, trackH * viewH / total));
    const float maxS = total - viewH;
    const float t = maxS > 0.0f ? std::clamp(scrollY_ / maxS, 0.0f, 1.0f) : 0.0f;
    const float thumbY = trackTop + (trackH - thumbH) * t;
    return D2D1::RectF(trackX, thumbY, trackX + 6.0f, thumbY + thumbH);
}

// ---------------------------------------------------------------------------
// 绘制
// ---------------------------------------------------------------------------

void MainWindow::DrawTextInRect(const std::wstring& text, const D2D1_RECT_F& rect, IDWriteTextFormat* format,
                                ID2D1Brush* brush, D2D1_DRAW_TEXT_OPTIONS options) {
    if (!rt_ || format == nullptr || brush == nullptr || text.empty()) {
        return;
    }
    rt_->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), format, rect, brush, options,
                   DWRITE_MEASURING_MODE_NATURAL);
}

void MainWindow::FillRoundRect(const D2D1_RECT_F& rect, float radius, ID2D1Brush* brush) {
    if (!rt_ || brush == nullptr || rect.right <= rect.left || rect.bottom <= rect.top) {
        return;
    }
    rt_->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brush);
}

void MainWindow::DrawRoundRect(const D2D1_RECT_F& rect, float radius, ID2D1Brush* brush, float strokeWidth) {
    if (!rt_ || brush == nullptr) {
        return;
    }
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brush, strokeWidth);
}

void MainWindow::Paint() {
    if (!EnsureRenderTarget()) {
        return;
    }
    if (!brushBg_ || !brushSurface_) {
        CreateBrushes();
    }
    // 让“正在朗读的句子”与当前状态一致（字体自带下划线，随文字在一起绘制）。
    SyncReadingUnderline();
    rt_->BeginDraw();
    rt_->SetTransform(D2D1::Matrix3x2F::Identity());
    rt_->Clear(ColorOf(kColPaper));

    PaintTopBar();
    if (hasDoc_) {
        if (config_.sidebarVisible) {
            PaintSidebar();
        }
        PaintContent();
    } else {
        PaintWelcome();
    }
    if (hasDoc_) {
        PaintScrollbar();
    }

    const HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        DiscardRenderTarget();
    }
}

void MainWindow::PaintTopBar() {
    rt_->FillRectangle(D2D1::RectF(0, 0, clientW_, topBarH_), brushSurface_.Get());
    rt_->FillRectangle(D2D1::RectF(0, topBarH_ - 1.0f, clientW_, topBarH_), brushBorder_.Get());

    // 工具栏只放按钮，不再显示文件标题（书名显示在窗口标题栏）
    for (const auto& b : buttons_) {
        const bool hovered = (hoverButtonId_ == b.id);
        const bool pressed = (pressedButtonId_ == b.id);
        if (b.accent) {
            ID2D1Brush* fill = (hovered || pressed) ? brushAccentHover_.Get() : brushAccent_.Get();
            FillRoundRect(b.rect, 8.0f, fill);
            DrawTextInRect(b.label, b.rect, fmtUiCenter_.Get(), brushWhite_.Get());
        } else {
            if (hovered || pressed) {
                FillRoundRect(b.rect, 8.0f, brushHover_.Get());
            }
            DrawTextInRect(b.label, b.rect, fmtUiCenter_.Get(), brushText_.Get());
        }
    }
}

void MainWindow::PaintSidebar() {
    rt_->FillRectangle(D2D1::RectF(0, topBarH_, sidebarW_, contentBottom_), brushSidebar_.Get());
    rt_->FillRectangle(D2D1::RectF(sidebarW_ - 1.0f, topBarH_, sidebarW_, contentBottom_), brushBorder_.Get());
    DrawTextInRect(L"目录", D2D1::RectF(20, topBarH_ + 10, sidebarW_ - 30, topBarH_ + 36), fmtSidebarHeader_.Get(),
                   brushMuted_.Get());

    const float listTop = topBarH_ + 44.0f;
    rt_->PushAxisAlignedClip(D2D1::RectF(0, listTop, sidebarW_ - 1.0f, contentBottom_), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const float baseY = listTop - sidebarScroll_;
    const int active = ActiveTocIndex();
    for (int i = 0; i < static_cast<int>(tocRows_.size()); ++i) {
        const TocRow& row = tocRows_[static_cast<size_t>(i)];
        const float top = baseY + row.y;
        if (top + row.height < listTop) {
            continue;
        }
        if (top > contentBottom_) {
            break;
        }
        const bool isActive = (row.tocIndex == active);
        const bool hover = (hoverTocRow_ == i);
        const D2D1_RECT_F rr = D2D1::RectF(10, top + 2, sidebarW_ - 14, top + row.height - 2);
        if (isActive) {
            FillRoundRect(rr, 6.0f, brushAccentSoft_.Get());
            rt_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(10, top + 9, 13, top + row.height - 9), 1.5f, 1.5f),
                                      brushAccent_.Get());
        } else if (hover) {
            FillRoundRect(rr, 6.0f, brushHover_.Get());
        }
        const TocEntry& e = doc_.toc[static_cast<size_t>(row.tocIndex)];
        const int level = std::clamp(e.level, 0, 4);
        const float tx = 24.0f + level * 14.0f;
        DrawTextInRect(e.title, D2D1::RectF(tx, top, sidebarW_ - 22.0f, top + row.height),
                       isActive ? fmtTocBold_.Get() : fmtToc_.Get(), isActive ? brushAccent_.Get() : brushText_.Get());
    }
    rt_->PopAxisAlignedClip();
}

void MainWindow::PaintContent() {
    EnsureLayout();
    if (!builtLayoutValid_ || chapterLayouts_.empty() || doc_.chapters.empty()) {
        return;
    }
    const D2D1_RECT_F viewRect =
        D2D1::RectF(contentAreaX_, contentAreaY_, contentAreaX_ + contentAreaW_, contentBottom_);
    rt_->PushAxisAlignedClip(viewRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    const float viewGlobalTop = scrollY_;
    const float viewGlobalBottom = scrollY_ + contentAreaH_;
    const int startChapter = std::clamp(ChapterAtGlobalY(viewGlobalTop), 0, static_cast<int>(doc_.chapters.size()) - 1);

    for (int ch = startChapter; ch < static_cast<int>(doc_.chapters.size()); ++ch) {
        const ChapterSlot& slot = chapterLayouts_[static_cast<size_t>(ch)];
        if (slot.top > viewGlobalBottom + 4.0f) {
            break;
        }
        const ChapterLayout* lay = slot.layout.get();
        if (!lay || !lay->IsValid()) {
            if (doc_.chapters[static_cast<size_t>(ch)].placeholder) {
                const float baseY = contentAreaY_ - viewGlobalTop + slot.top;
                if (baseY >= contentAreaY_ - 80.0f && baseY <= contentBottom_) {
                    DrawTextInRect(L"正在后台加载本页…",
                                   D2D1::RectF(contentAreaX_ + 40.0f, baseY + 36.0f,
                                               contentAreaX_ + contentAreaW_ - 40.0f, baseY + 72.0f),
                                   fmtWelcomeSub_.Get(), brushMuted_.Get());
                }
            }
            continue;
        }
        if (slot.top + lay->TotalHeight() < viewGlobalTop - 4.0f) {
            continue;
        }
        const Chapter& chapter = doc_.chapters[static_cast<size_t>(ch)];
        const float baseY = contentAreaY_ - viewGlobalTop + slot.top;
        const float baseX = contentAreaX_ + lay->ContentLeft();
        const float contentW = lay->ContentWidth();

        const int blockCount = lay->BlockCount();
        for (int i = 0; i < blockCount && i < static_cast<int>(chapter.blocks.size()); ++i) {
            const float top = baseY + lay->BlockTop(i);
            const float bottom = baseY + lay->BlockBottom(i);
            if (bottom < contentAreaY_ - 4.0f || top > contentBottom_ + 4.0f) {
                continue;
            }
            const Block& block = chapter.blocks[static_cast<size_t>(i)];
            const BlockLayout* bl = lay->GetBlock(i);
            const BlockDecoration deco = bl != nullptr ? bl->decoration : BlockDecoration::None;

            if (deco == BlockDecoration::CodeBox) {
                FillRoundRect(D2D1::RectF(baseX, top, baseX + contentW, bottom), 8.0f, brushCodeBg_.Get());
            } else if (deco == BlockDecoration::QuoteBar) {
                rt_->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(baseX + 1.0f, top + 3.0f, baseX + 4.5f, bottom - 3.0f), 1.5f, 1.5f),
                    brushQuoteBar_.Get());
            } else if (deco == BlockDecoration::RuleLine) {
                const float x1 = baseX + contentW * 0.22f;
                const float x2 = baseX + contentW * 0.78f;
                rt_->FillRectangle(D2D1::RectF(x1, top, x2, top + 1.0f), brushBorder_.Get());
            }

            if (bl != nullptr && bl->isImage) {
                std::wstring key = block.imageKey;
                if (key.empty()) {
                    key = doc_.path + L"|c" + std::to_wstring(ch) + L"|b" + std::to_wstring(i);
                }
                PaintImageBlock(block, *bl, key, baseX, contentW, top);
                continue;
            }

            if (bl != nullptr && bl->textLayout) {
                ID2D1Brush* textBrush = brushText_.Get();
                if (block.style == BlockStyle::Quote) {
                    textBrush = brushQuoteText_.Get();
                }
                const D2D1_POINT_2F origin = D2D1::Point2F(baseX + bl->indentX, top + bl->textOffsetY);
                rt_->DrawTextLayout(origin, bl->textLayout.Get(), textBrush,
                                    D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }

        if (chapter.blocks.empty()) {
            DrawTextInRect(L"（本章没有可显示的内容）",
                           D2D1::RectF(contentAreaX_, baseY + 40.0f, contentAreaX_ + contentAreaW_, baseY + 80.0f),
                           fmtWelcomeSub_.Get(), brushMuted_.Get());
        }
    }
    rt_->PopAxisAlignedClip();
}

void MainWindow::PaintWelcome() {
    const float cx = clientW_ * 0.5f;
    const D2D1_RECT_F logo = welcomeLogoRect_;
    if (logo.bottom > logo.top) {
        if (!logoBitmap_) {
            EnsureLogoBitmap();
        }
        if (logoBitmap_) {
            rt_->DrawBitmap(logoBitmap_.Get(), logo, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            // 兜底：资源解码失败时退回矢量绘制
            FillRoundRect(logo, 18.0f, brushAccent_.Get());
            FillRoundRect(D2D1::RectF(cx - 25.0f, logo.top + 19.0f, cx - 3.0f, logo.bottom - 23.0f), 3.0f,
                          brushWhite_.Get());
            FillRoundRect(D2D1::RectF(cx + 3.0f, logo.top + 19.0f, cx + 25.0f, logo.bottom - 23.0f), 3.0f,
                          brushWhite_.Get());
        }
    }

    const float titleTop = logo.bottom + 12.0f;
    DrawTextInRect(L"BookVoice", D2D1::RectF(cx - 320.0f, titleTop, cx + 320.0f, titleTop + 60.0f),
                   fmtWelcomeTitle_.Get(), brushText_.Get());
    DrawTextInRect(L"本地电子书朗读阅读器 · 支持 PDF / EPUB / TXT / Markdown",
                   D2D1::RectF(cx - 320.0f, titleTop + 58.0f, cx + 320.0f, titleTop + 88.0f), fmtWelcomeSub_.Get(),
                   brushMuted_.Get());

    // 打开按钮
    const bool openHover = (hoverWelcome_ == 0);
    if (welcomeOpenRect_.right > welcomeOpenRect_.left) {
        FillRoundRect(welcomeOpenRect_, 10.0f, openHover ? brushAccentHover_.Get() : brushAccent_.Get());
        DrawTextInRect(L"打开一本书    Ctrl+O", welcomeOpenRect_, fmtUiCenter_.Get(), brushWhite_.Get());
    }

    // 最近阅读
    if (!recentRects_.empty()) {
        const D2D1_RECT_F first = recentRects_.front();
        DrawTextInRect(L"最近阅读", D2D1::RectF(first.left + 4.0f, first.top - 30.0f, first.right, first.top - 6.0f),
                       fmtWelcomeSection_.Get(), brushMuted_.Get());
        for (int i = 0; i < static_cast<int>(recentRects_.size()) && i < static_cast<int>(config_.recent.size()); ++i) {
            const RecentEntry& entry = config_.recent[static_cast<size_t>(i)];
            const D2D1_RECT_F r = recentRects_[static_cast<size_t>(i)];
            const bool hover = (hoverWelcome_ == 1 + i);
            if (hover) {
                FillRoundRect(r, 10.0f, brushAccentSoft_.Get());
            } else {
                FillRoundRect(r, 10.0f, brushSurface_.Get());
            }
            DrawRoundRect(D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), 10.0f,
                          hover ? brushAccent_.Get() : brushBorder_.Get());
            const float padL = r.left + 16.0f;
            const float padR = r.right - 16.0f;
            DrawTextInRect(entry.title.empty() ? entry.path : entry.title,
                           D2D1::RectF(padL, r.top + 6.0f, padR - 60.0f, r.top + 29.0f), fmtRecentTitle_.Get(),
                           brushText_.Get());
            DrawTextInRect(entry.path, D2D1::RectF(padL, r.top + 28.0f, padR - 60.0f, r.bottom - 5.0f),
                           fmtRecentPath_.Get(), brushMuted_.Get());
            wchar_t pct[32]{};
            swprintf_s(pct, L"%d%%", std::clamp(entry.percent, 0, 100));
            DrawTextInRect(pct, D2D1::RectF(padR - 56.0f, r.top, padR, r.bottom), fmtRecentPct_.Get(), brushAccent_.Get());
        }
    }

    // 底部提示
    const float hint1 = clientH_ - 66.0f;
    DrawTextInRect(L"全局热键：Ctrl+Alt+Z 开始 / 暂停 / 继续朗读 · Ctrl+Alt+S 停止朗读",
                   D2D1::RectF(20.0f, hint1, clientW_ - 20.0f, hint1 + 24.0f), fmtHint_.Get(), brushMuted_.Get());
    DrawTextInRect(L"也可以把 PDF / EPUB / TXT / MD 文件直接拖进窗口", D2D1::RectF(20.0f, hint1 + 22.0f, clientW_ - 20.0f, hint1 + 46.0f),
                   fmtHint_.Get(), brushMuted_.Get());
}

void MainWindow::PaintScrollbar() {
    bool visible = false;
    const D2D1_RECT_F thumb = ScrollbarThumbRect(visible);
    if (!visible) {
        return;
    }
    const bool hot = hoverScrollbar_ || draggingScrollbar_;
    FillRoundRect(thumb, 3.0f, hot ? brushScrollThumbHot_.Get() : brushScrollThumb_.Get());
}

// ---------------------------------------------------------------------------
// 文档与阅读位置
// ---------------------------------------------------------------------------

void MainWindow::SetStatus(const std::wstring& message, UINT durationMs) {
    // 底部状态栏已移除：保留空实现，避免各处调用点改动。
    (void)message;
    (void)durationMs;
}

void MainWindow::UpdateWindowTitle() {
    std::wstring title = kAppName;
    if (hasDoc_) {
        title += L" - ";
        title += doc_.title;
    }
    SetWindowTextW(hwnd_, title.c_str());
}

void MainWindow::ShowOpenDialog() {
    std::vector<wchar_t> file(4096, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter =
        L"支持的电子书 (*.pdf;*.epub;*.txt;*.md)\0*.pdf;*.epub;*.txt;*.md\0"
        L"PDF 文件 (*.pdf)\0*.pdf\0"
        L"EPUB 电子书 (*.epub)\0*.epub\0"
        L"文本与 Markdown (*.txt;*.md)\0*.txt;*.md\0"
        L"所有文件 (*.*)\0*.*\0\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = file.data();
    ofn.nMaxFile = static_cast<DWORD>(file.size());
    ofn.lpstrTitle = L"打开电子书";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn)) {
        OpenFile(file.data());
    }
}

void MainWindow::OpenFile(const std::wstring& path) {
    if (path.empty()) {
        return;
    }
    if (hasDoc_) {
        SaveCurrentPosition();
    }
    StopReadingSilently();
    CancelPdfLoading();

    const SavedPosition pos = config_.GetPosition(path);
    HCURSOR oldCursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    Document newDoc;
    std::wstring error;
    bool ok = false;
    bool hasMore = false;
    std::unique_ptr<PdfProgressiveLoader> loader;
    if (ExtensionOfLower(path) == L".pdf" && FileExists(path)) {
        loader = std::make_unique<PdfProgressiveLoader>();
        const int focusPage = (pos.valid && pos.chapter >= 0) ? pos.chapter : -1;
        ok = loader->Begin(path, kPdfInitialPages, focusPage, newDoc, hasMore, error);
        if (!ok) {
            loader.reset();
        }
    } else {
        ok = LoadDocumentFile(path, newDoc, error);
    }
    SetCursor(oldCursor);
    if (!ok) {
        std::wstring msg = error.empty() ? L"无法解析该文件。" : error;
        MessageBoxW(hwnd_, msg.c_str(), L"BookVoice - 打开失败", MB_OK | MB_ICONERROR);
        SetStatus(L"打开失败：" + path, 4000);
        return;
    }

    newDoc.loading = hasMore && loader != nullptr;
    doc_ = std::move(newDoc);
    hasDoc_ = true;
    imageCache_.clear();
    utterances_ = BuildUtterances(doc_);
    ClearLayouts();
    chapter_ = 0;
    scrollY_ = 0.0f;
    sidebarScroll_ = 0.0f;

    int restoreBlock = 0;
    bool restored = false;
    if (pos.valid && pos.chapter >= 0 && pos.chapter < static_cast<int>(doc_.chapters.size())) {
        chapter_ = pos.chapter;
        restoreBlock = std::max(0, pos.block);
        restored = true;
    }

    UpdateWindowTitle();
    UpdateLayout();
    EnsureLayout();
    bool usedSavedScroll = false;
    const float maxScroll = MaxScroll();
    if (restored && pos.scroll >= 0 && !doc_.loading) {
        // 优先按连续滚动偏移精确恢复（同一排版下与上次关闭时位置一致）。
        // 后台还在补页时章节位置会移动，改用章节/段落定位，补页时再保持视口锚定。
        scrollY_ = std::clamp(static_cast<float>(pos.scroll), 0.0f, maxScroll);
        ClampScroll();
        usedSavedScroll = true;
    } else {
        const ChapterLayout* restoredLayout = LayoutAt(chapter_);
        if (restoredLayout && restoredLayout->IsValid() && chapter_ >= 0 &&
            chapter_ < static_cast<int>(doc_.chapters.size())) {
            float local = 0.0f;
            if (restoreBlock > 0 && restoreBlock < restoredLayout->BlockCount()) {
                local = std::max(0.0f, restoredLayout->BlockTop(restoreBlock) - 12.0f);
            }
            scrollY_ = ChapterTop(chapter_) + local;
        } else {
            scrollY_ = 0.0f;
        }
        ClampScroll();
    }
    if (restored && (!usedSavedScroll || MaxScroll() <= 0.0f) && chapter_ >= 0 &&
        chapter_ < static_cast<int>(doc_.chapters.size())) {
        chapter_ = pos.chapter;  // 内容短于视口时滚动无法表示章节，保留显式章节
    }
    ScrollTocToActive();

    const int pct = CurrentPercent();
    config_.AddRecent(doc_.path.empty() ? path : doc_.path, doc_.title, pct);
    config_.SetPosition(doc_.path.empty() ? path : doc_.path, chapter_, TopBlockIndex(),
                        static_cast<int>(std::lround(std::max(0.0f, scrollY_))));
    config_.Save();

    if (doc_.loading) {
        pdfLoader_ = std::move(loader);
        StartPdfBackgroundLoad();
    }

    std::wstring msg = L"已打开《" + doc_.title + L"》";
    if (restored && (chapter_ > 0 || restoreBlock > 0 || scrollY_ > 1.0f)) {
        msg += L"，已恢复上次阅读位置";
    }
    SetStatus(msg, 3500);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::StartPdfBackgroundLoad() {
    if (!pdfLoader_) {
        return;
    }
    HWND hwnd = hwnd_;
    pdfWorker_ = std::thread([this, hwnd]() {
        for (;;) {
            PdfPageBatch batch;
            if (!pdfLoader_->NextBatch(kPdfBgBatchPages, batch)) {
                break;
            }
            const bool done = batch.done;
            {
                std::lock_guard<std::mutex> lock(pdfBatchMutex_);
                pdfPendingBatches_.push_back(std::move(batch));
            }
            if (hwnd != nullptr) {
                PostMessageW(hwnd, kMsgPdfBatchReady, 0, 0);
            }
            if (done) {
                break;
            }
        }
    });
}

void MainWindow::OnPdfBatchReady() {
    if (!hasDoc_ || !doc_.loading) {
        std::lock_guard<std::mutex> lock(pdfBatchMutex_);
        pdfPendingBatches_.clear();
        return;
    }
    std::vector<PdfPageBatch> batches;
    {
        std::lock_guard<std::mutex> lock(pdfBatchMutex_);
        batches.swap(pdfPendingBatches_);
    }
    if (batches.empty()) {
        return;
    }

    // 记录当前朗读句与视口所在章节内的位置，补页/插入排版后保持不跳。
    int oldCh = -1;
    int oldBlock = -1;
    int oldStart = -1;
    if (ttsState_ != TtsState::Idle && utterIdx_ >= 0 && utterIdx_ < static_cast<int>(utterances_.size())) {
        const Utterance& u = utterances_[static_cast<size_t>(utterIdx_)];
        oldCh = u.chapter;
        oldBlock = u.block;
        oldStart = u.start;
    }
    const int keepChapter = std::clamp(chapter_, 0, static_cast<int>(doc_.chapters.size()) - 1);
    const float localY = scrollY_ - ChapterTop(keepChapter);

    bool changed = false;
    bool done = false;
    std::wstring firstError;
    for (auto& batch : batches) {
        if (ApplyPdfPageBatch(doc_, batch)) {
            changed = true;
        }
        if (!batch.error.empty() && firstError.empty()) {
            firstError = batch.error;
        }
        if (batch.done) {
            done = true;
        }
    }

    if (changed) {
        RecountDocumentChars(doc_);
        std::vector<Utterance> nextUtterances = BuildUtterances(doc_);
        if (oldCh >= 0) {
            int remapped = -1;
            for (int i = 0; i < static_cast<int>(nextUtterances.size()); ++i) {
                const Utterance& u = nextUtterances[static_cast<size_t>(i)];
                if (u.chapter == oldCh && u.block == oldBlock && u.start == oldStart) {
                    remapped = i;
                    break;
                }
            }
            utterIdx_ = remapped;
            if (remapped < 0) {
                StopReadingSilently();
            }
        }
        utterances_ = std::move(nextUtterances);
        EnsureLayout();
        if (keepChapter >= 0 && keepChapter < static_cast<int>(doc_.chapters.size())) {
            scrollY_ = ChapterTop(keepChapter) + std::max(0.0f, localY);
            ClampScroll();
            chapter_ = keepChapter;
        }
    }

    if (done) {
        doc_.loading = false;
        if (pdfWorker_.joinable()) {
            pdfWorker_.join();
        }
        pdfLoader_.reset();
        if (!firstError.empty()) {
            SetStatus(firstError, 3000);
        }
        if (hasDoc_) {
            const std::wstring& key = doc_.path;
            config_.SetPosition(key, chapter_, TopBlockIndex(),
                                static_cast<int>(std::lround(std::max(0.0f, scrollY_))));
            config_.UpdateRecentPercent(key, CurrentPercent());
            config_.Save();
        }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::CancelPdfLoading() {
    if (pdfLoader_) {
        pdfLoader_->Cancel();
    }
    if (pdfWorker_.joinable()) {
        pdfWorker_.join();
    }
    pdfLoader_.reset();
    {
        std::lock_guard<std::mutex> lock(pdfBatchMutex_);
        pdfPendingBatches_.clear();
    }
}

void MainWindow::CloseDocument() {
    CancelPdfLoading();
    SaveCurrentPosition();
    StopReadingSilently();
    hasDoc_ = false;
    doc_ = Document();
    utterances_.clear();
    tocRows_.clear();
    tocContentHeight_ = 0.0f;
    ClearLayouts();
    chapter_ = 0;
    scrollY_ = 0.0f;
    config_.Save();
    UpdateWindowTitle();
    UpdateLayout();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::SaveCurrentPosition() {
    if (!hasDoc_) {
        return;
    }
    const std::wstring& key = doc_.path;
    if (key.empty()) {
        return;
    }
    config_.SetPosition(key, chapter_, TopBlockIndex(),
                        static_cast<int>(std::lround(std::max(0.0f, scrollY_))));
    config_.UpdateRecentPercent(key, CurrentPercent());
}

void MainWindow::SwitchChapter(int chapter, int block, bool stopReading) {
    if (!hasDoc_ || doc_.chapters.empty()) {
        return;
    }
    if (stopReading) {
        StopReadingSilently();
    }
    EnsureLayout();
    const int targetChapter = std::clamp(chapter, 0, static_cast<int>(doc_.chapters.size()) - 1);
    const ChapterLayout* lay = LayoutAt(targetChapter);
    float local = 0.0f;
    if (lay && lay->IsValid() && block > 0 && block < lay->BlockCount()) {
        local = std::max(0.0f, lay->BlockTop(block) - 14.0f);
    }
    chapter_ = targetChapter;
    scrollY_ = ChapterTop(targetChapter) + local;
    ClampScroll();
    chapter_ = targetChapter;  // 章节切换/跳转时以目标章节为准（内容短于视口、滚动被夹到 0 时也正确）
    ScrollTocToActive();
    if (hasDoc_) {
        config_.SetPosition(doc_.path, chapter_, TopBlockIndex(),
                        static_cast<int>(std::lround(std::max(0.0f, scrollY_))));
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::JumpToToc(int tocIndex) {
    if (!hasDoc_ || tocIndex < 0 || tocIndex >= static_cast<int>(doc_.toc.size())) {
        return;
    }
    const TocEntry e = doc_.toc[static_cast<size_t>(tocIndex)];
    SwitchChapter(e.chapter, e.block, true);
    SetStatus(L"已跳转到：" + e.title, 2200);
}

void MainWindow::PrevChapter() {
    if (!hasDoc_ || chapter_ <= 0) {
        return;
    }
    SwitchChapter(chapter_ - 1, 0, true);
    SetStatus(L"上一章", 1200);
}

void MainWindow::NextChapter() {
    if (!hasDoc_ || chapter_ + 1 >= static_cast<int>(doc_.chapters.size())) {
        return;
    }
    SwitchChapter(chapter_ + 1, 0, true);
    SetStatus(L"下一章", 1200);
}

// ---------------------------------------------------------------------------
// 朗读
// ---------------------------------------------------------------------------

bool MainWindow::EnsureTts() {
    if (tts_.IsReady()) {
        return true;
    }
    if (!ttsTried_) {
        ttsTried_ = true;
        std::wstring err;
        if (!tts_.Init(&err)) {
            ttsInitError_ = err.empty() ? L"语音引擎初始化失败。" : err;
            return false;
        }
        if (!config_.voiceTokenId.empty()) {
            tts_.SelectVoiceByTokenId(config_.voiceTokenId);
        }
        tts_.SetRate(config_.rate);
    }
    return tts_.IsReady();
}

int MainWindow::AutoVoiceIndex() const {
    const auto& voices = tts_.Voices();
    int firstChinese = -1;
    for (int i = 0; i < static_cast<int>(voices.size()); ++i) {
        const VoiceInfo& v = voices[static_cast<size_t>(i)];
        if (!VoiceLanguageIsChinese(v.language, v.name)) {
            continue;
        }
        if (_wcsicmp(v.gender.c_str(), L"Male") == 0) {
            return i;
        }
        if (firstChinese < 0) {
            firstChinese = i;
        }
    }
    if (firstChinese >= 0) {
        return firstChinese;
    }
    return voices.empty() ? -1 : 0;
}

void MainWindow::ToggleReading() {
    if (!hasDoc_) {
        SetStatus(L"请先打开一本书", 2000);
        return;
    }
    if (ttsState_ == TtsState::Playing) {
        PauseReading();
    } else if (ttsState_ == TtsState::Paused) {
        ResumeReading();
    } else {
        StartReadingFromCurrentPosition();
    }
}

void MainWindow::TogglePlaybackFromUi() {
    ToggleReading();
}

void MainWindow::StartReadingFromCurrentPosition() {
    if (!hasDoc_) {
        return;
    }
    if (utterances_.empty()) {
        SetStatus(L"本书没有可朗读的文字", 2500);
        return;
    }
    if (doc_.loading && chapter_ >= 0 && chapter_ < static_cast<int>(doc_.chapters.size()) &&
        doc_.chapters[static_cast<size_t>(chapter_)].placeholder) {
        SetStatus(L"本页正在后台加载，请稍候再朗读", 2500);
        return;
    }
    if (!EnsureTts()) {
        MessageBoxW(hwnd_, ttsInitError_.c_str(), L"语音引擎不可用", MB_OK | MB_ICONERROR);
        return;
    }
    int targetDocStart = 0;
    const int blockIdx = TopBlockIndex();
    if (!doc_.chapters.empty()) {
        const Chapter& ch = doc_.chapters[static_cast<size_t>(std::clamp(chapter_, 0, static_cast<int>(doc_.chapters.size()) - 1))];
        if (blockIdx >= 0 && blockIdx < static_cast<int>(ch.blocks.size())) {
            targetDocStart = ch.blocks[static_cast<size_t>(blockIdx)].docStart;
        } else {
            targetDocStart = ch.docStart;
        }
    }
    int lo = 0;
    int hi = static_cast<int>(utterances_.size());
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        const Utterance& u = utterances_[static_cast<size_t>(mid)];
        if (u.docStart + u.len <= targetDocStart) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo >= static_cast<int>(utterances_.size())) {
        lo = 0;
        SetStatus(L"已到末尾，从头开始朗读", 2500);
    }
    StartUtterance(lo);
}

void MainWindow::StartReadingFrom(int chapter, int block, int offset) {
    if (!hasDoc_ || utterances_.empty()) {
        return;
    }
    if (chapter < 0 || chapter >= static_cast<int>(doc_.chapters.size())) {
        return;
    }
    const Chapter& ch = doc_.chapters[static_cast<size_t>(chapter)];
    if (block < 0 || block >= static_cast<int>(ch.blocks.size())) {
        return;
    }
    StopReadingSilently();
    if (!EnsureTts()) {
        MessageBoxW(hwnd_, ttsInitError_.c_str(), L"语音引擎不可用", MB_OK | MB_ICONERROR);
        return;
    }
    const int target = ch.blocks[static_cast<size_t>(block)].docStart + std::max(0, offset);
    int lo = 0;
    int hi = static_cast<int>(utterances_.size());
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        const Utterance& u = utterances_[static_cast<size_t>(mid)];
        if (u.docStart + u.len <= target) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo >= static_cast<int>(utterances_.size())) {
        lo = static_cast<int>(utterances_.size()) - 1;
    }
    StartUtterance(lo);
}

void MainWindow::StartUtterance(int index) {
    if (index < 0 || index >= static_cast<int>(utterances_.size())) {
        FinishReading();
        return;
    }
    if (!EnsureTts()) {
        ttsState_ = TtsState::Idle;
        utterIdx_ = -1;
        MessageBoxW(hwnd_, ttsInitError_.c_str(), L"语音引擎不可用", MB_OK | MB_ICONERROR);
        return;
    }
    const Utterance& u = utterances_[static_cast<size_t>(index)];
    if (u.chapter != chapter_) {
        // 连续滚动模式下不切章重建布局，由 ScrollToHighlight 把视口滚到当前句所在位置。
        // 若该章尚未进入视口，ClampScroll/SyncChapterFromScroll 会自动同步当前章节。
    }
    if (u.chapter < 0 || u.chapter >= static_cast<int>(doc_.chapters.size())) {
        FinishReading();
        return;
    }
    const Chapter& ch = doc_.chapters[static_cast<size_t>(u.chapter)];
    if (u.block < 0 || u.block >= static_cast<int>(ch.blocks.size())) {
        FinishReading();
        return;
    }
    const Block& block = ch.blocks[static_cast<size_t>(u.block)];
    const std::wstring text = block.plain.substr(static_cast<size_t>(u.start), static_cast<size_t>(u.len));
    std::wstring err;
    if (!tts_.Speak(text, &err)) {
        ttsState_ = TtsState::Idle;
        utterIdx_ = -1;
        KillTimer(hwnd_, kTimerTtsPoll);
        std::wstring msg = err.empty() ? L"朗读失败。" : err;
        MessageBoxW(hwnd_, msg.c_str(), L"BookVoice - 朗读失败", MB_OK | MB_ICONERROR);
        UpdateLayout();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    utterIdx_ = index;
    ttsState_ = TtsState::Playing;
    SetTimer(hwnd_, kTimerTtsPoll, 100, nullptr);
    if (u.chapter >= 0 && u.chapter < static_cast<int>(doc_.chapters.size())) {
        chapter_ = u.chapter;
    }
    ScrollToHighlight();
    UpdateLayout();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::PollUtterance() {
    // 暂停时保留轮询定时器（不能 KillTimer），否则继续朗读后没有定时器推动下一句，
    // 当前句读完就会停住；只有真正空闲时才停掉定时器。
    if (ttsState_ == TtsState::Paused) {
        return;
    }
    if (ttsState_ != TtsState::Playing) {
        KillTimer(hwnd_, kTimerTtsPoll);
        return;
    }
    if (!tts_.IsUtteranceDone()) {
        return;
    }
    const int next = utterIdx_ + 1;
    if (next < static_cast<int>(utterances_.size())) {
        StartUtterance(next);
    } else {
        FinishReading();
    }
}

void MainWindow::PauseReading() {
    if (ttsState_ != TtsState::Playing) {
        return;
    }
    tts_.Pause();
    ttsState_ = TtsState::Paused;
    UpdateLayout();
    InvalidateRect(hwnd_, nullptr, FALSE);
    SetStatus(L"已暂停朗读，按 Ctrl+Alt+Z 继续", 2600);
}

void MainWindow::ResumeReading() {
    if (ttsState_ != TtsState::Paused) {
        return;
    }
    tts_.Resume();
    ttsState_ = TtsState::Playing;
    // 恢复朗读时确保轮询定时器在运行，当前句读完后才能自动接下一句。
    SetTimer(hwnd_, kTimerTtsPoll, 100, nullptr);
    UpdateLayout();
    InvalidateRect(hwnd_, nullptr, FALSE);
    SetStatus(L"继续朗读", 1500);
}

void MainWindow::StopReading() {
    if (ttsState_ == TtsState::Idle) {
        return;
    }
    StopReadingSilently();
    SetStatus(L"已停止朗读", 2000);
}

void MainWindow::StopReadingSilently() {
    if (ttsState_ != TtsState::Idle || utterIdx_ >= 0) {
        tts_.Stop();
        ttsState_ = TtsState::Idle;
        utterIdx_ = -1;
        if (hwnd_ != nullptr) {
            KillTimer(hwnd_, kTimerTtsPoll);
            UpdateLayout();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
}

void MainWindow::FinishReading() {
    ttsState_ = TtsState::Idle;
    utterIdx_ = -1;
    if (hwnd_ != nullptr) {
        KillTimer(hwnd_, kTimerTtsPoll);
        UpdateLayout();
        InvalidateRect(hwnd_, nullptr, FALSE);
        SetStatus(L"朗读完成", 3000);
    }
}

void MainWindow::ScrollToHighlight() {
    if (!builtLayoutValid_ || utterIdx_ < 0 || utterIdx_ >= static_cast<int>(utterances_.size())) {
        return;
    }
    const Utterance& u = utterances_[static_cast<size_t>(utterIdx_)];
    const ChapterLayout* lay = LayoutAt(u.chapter);
    if (!lay || !lay->IsValid()) {
        return;
    }
    std::vector<D2D1_RECT_F> rects;
    lay->RangeRects(u.block, u.start, u.len, rects);
    if (rects.empty()) {
        return;
    }
    float top = rects.front().top;
    float bottom = rects.front().bottom;
    for (const auto& r : rects) {
        top = std::min(top, r.top);
        bottom = std::max(bottom, r.bottom);
    }
    const float chapterTop = ChapterTop(u.chapter);
    const float globalTop = chapterTop + top;
    const float globalBottom = chapterTop + bottom;
    const float viewH = contentAreaH_;
    const float marginTop = 60.0f;
    const float marginBottom = 84.0f;
    if (globalTop - scrollY_ < marginTop || globalBottom - scrollY_ > viewH - marginBottom) {
        scrollY_ = globalTop - viewH * 0.30f;
        ClampScroll();
    }
}

void MainWindow::SyncReadingUnderline() {
    int ch = -1;
    int block = -1;
    int start = 0;
    int len = 0;
    if (hasDoc_ && ttsState_ != TtsState::Idle && utterIdx_ >= 0 &&
        utterIdx_ < static_cast<int>(utterances_.size())) {
        const Utterance& u = utterances_[static_cast<size_t>(utterIdx_)];
        ch = u.chapter;
        block = u.block;
        start = u.start;
        len = u.len;
    }
    if (ch == ulChapter_ && block == ulBlock_ && start == ulStart_ && len == ulLen_) {
        return;
    }
    auto layoutOf = [this](int chapter) -> ChapterLayout* {
        if (chapter < 0 || chapter >= static_cast<int>(chapterLayouts_.size())) {
            return nullptr;
        }
        return chapterLayouts_[static_cast<size_t>(chapter)].layout.get();
    };
    if (ulChapter_ >= 0 && ulLen_ > 0) {
        if (ChapterLayout* old = layoutOf(ulChapter_)) {
            old->SetUnderline(ulBlock_, ulStart_, ulLen_, false);
        }
    }
    ulChapter_ = -1;
    ulBlock_ = -1;
    ulStart_ = 0;
    ulLen_ = 0;
    if (ch >= 0 && len > 0) {
        if (ChapterLayout* lay = layoutOf(ch)) {
            lay->SetUnderline(block, start, len, true);
            ulChapter_ = ch;
            ulBlock_ = block;
            ulStart_ = start;
            ulLen_ = len;
        }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::SetRate(int rate) {
    config_.rate = std::clamp(rate, -10, 10);
    tts_.SetRate(config_.rate);
    config_.Save();
    for (int i = 0; i < static_cast<int>(std::size(kRateValues)); ++i) {
        if (kRateValues[i] == config_.rate) {
            SetStatus(std::wstring(L"语速：") + kRateLabels[i], 2000);
            return;
        }
    }
    SetStatus(L"语速已调整", 2000);
}

// ---------------------------------------------------------------------------
// 菜单与命令
// ---------------------------------------------------------------------------

void MainWindow::ChangeFontSize(int delta) {
    if (!hasDoc_) {
        return;
    }
    const int next = std::clamp(config_.fontSize + delta, 14, 36);
    if (next == config_.fontSize) {
        SetStatus(delta > 0 ? L"字号已是最大" : L"字号已是最小", 1500);
        return;
    }
    config_.fontSize = next;
    config_.Save();
    RelayoutPreservingPosition();
    SetStatus(L"字号：" + std::to_wstring(next), 1500);
}

void MainWindow::ChangeFontFamily(const std::wstring& family) {
    if (!hasDoc_) {
        return;
    }
    if (config_.fontFamily == family) {
        return;
    }
    config_.fontFamily = family;
    config_.Save();
    RelayoutPreservingPosition();
    for (const auto& item : kFontFamilies) {
        if (family == item[0]) {
            SetStatus(std::wstring(L"字体：") + item[1], 1800);
            return;
        }
    }
    SetStatus(L"字体已切换", 1800);
}

void MainWindow::SetMarginX(int margin) {
    margin = std::clamp(margin, 8, 600);
    const bool changed = (margin != config_.marginX);
    if (changed) {
        config_.marginX = margin;
        config_.Save();
        if (hasDoc_) {
            RelayoutPreservingPosition();
        }
    }
    std::wstring msg = L"左右留白：" + std::to_wstring(margin);
    for (const auto& p : kMarginPresets) {
        if (p.dip == margin) {
            msg = std::wstring(L"左右留白：") + p.label + L"（" + std::to_wstring(margin) + L"）";
            break;
        }
    }
    SetStatus(msg, 1800);
}

void MainWindow::ToggleSidebar() {
    if (!hasDoc_) {
        return;
    }
    config_.sidebarVisible = !config_.sidebarVisible;
    config_.Save();
    RelayoutPreservingPosition();
}

void MainWindow::ToggleFullscreen() {
    if (!fullscreen_) {
        savedStyle_ = GetWindowLongPtrW(hwnd_, GWL_STYLE);
        GetWindowRect(hwnd_, &savedRect_);
        HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);
        SetWindowLongPtrW(hwnd_, GWL_STYLE,
                          savedStyle_ & ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU));
        SetWindowPos(hwnd_, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        fullscreen_ = true;
    } else {
        SetWindowLongPtrW(hwnd_, GWL_STYLE, savedStyle_);
        SetWindowPos(hwnd_, nullptr, savedRect_.left, savedRect_.top, savedRect_.right - savedRect_.left,
                     savedRect_.bottom - savedRect_.top, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOOWNERZORDER);
        fullscreen_ = false;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::ShowButtonMenu(int buttonId) {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }

    if (buttonId == kCmdVoiceMenu) {
        // 朗读语音列表
        const bool ttsOk = EnsureTts();
        if (ttsOk) {
            AppendMenuW(menu, MF_STRING | (config_.voiceTokenId.empty() ? MF_CHECKED : 0), kCmdVoiceBase,
                        L"自动（优先中文男声）");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            const auto& voices = tts_.Voices();
            for (int i = 0; i < static_cast<int>(voices.size()) && i < 64; ++i) {
                const UINT flags =
                    MF_STRING | (config_.voiceTokenId == voices[static_cast<size_t>(i)].tokenId ? MF_CHECKED : 0);
                AppendMenuW(menu, flags, static_cast<UINT_PTR>(kCmdVoiceBase + 1 + i),
                            voices[static_cast<size_t>(i)].label.c_str());
            }
        } else {
            AppendMenuW(menu, MF_STRING | MF_GRAYED, kCmdVoiceBase, L"语音引擎不可用");
        }
    } else if (buttonId == kCmdRateMenu) {
        for (int i = 0; i < static_cast<int>(std::size(kRateValues)); ++i) {
            const UINT flags = MF_STRING | (config_.rate == kRateValues[i] ? MF_CHECKED : 0);
            AppendMenuW(menu, flags, static_cast<UINT_PTR>(kCmdRateBase + i), kRateLabels[i]);
        }
    } else if (buttonId == kCmdFontMenu) {
        for (int i = 0; i < static_cast<int>(sizeof(kFontFamilies) / sizeof(kFontFamilies[0])); ++i) {
            const UINT flags = MF_STRING | (config_.fontFamily == kFontFamilies[i][0] ? MF_CHECKED : 0);
            AppendMenuW(menu, flags, static_cast<UINT_PTR>(kCmdFontBase + i), kFontFamilies[i][1]);
        }
    } else if (buttonId == kCmdMarginMenu) {
        for (int i = 0; i < static_cast<int>(sizeof(kMarginPresets) / sizeof(kMarginPresets[0])); ++i) {
            const UINT flags = MF_STRING | (config_.marginX == kMarginPresets[i].dip ? MF_CHECKED : 0);
            const std::wstring label =
                std::wstring(kMarginPresets[i].label) + L"（" + std::to_wstring(kMarginPresets[i].dip) + L"）";
            AppendMenuW(menu, flags, static_cast<UINT_PTR>(kCmdMarginBase + i), label.c_str());
        }
    } else if (buttonId == kCmdRecentMenu) {
        const int shown = std::min(static_cast<int>(config_.recent.size()), kMaxRecent);
        if (shown <= 0) {
            AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"暂无最近文件");
        }
        for (int i = 0; i < shown; ++i) {
            const RecentEntry& entry = config_.recent[static_cast<size_t>(i)];
            const std::wstring fileName = FileNameOf(entry.path);
            std::wstring label = entry.title.empty() ? fileName : entry.title;
            if (!fileName.empty() && ToLower(fileName) != ToLower(label)) {
                label += L"  —  " + fileName;
            }
            if (entry.percent > 0) {
                label += L"（" + std::to_wstring(entry.percent) + L"%）";
            }
            label = EscapeMenuLabel(std::move(label));
            AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(kCmdRecentBase + i), label.c_str());
        }
    } else {
        DestroyMenu(menu);
        return;  // 其他命令不弹菜单（帮助/全屏等直接上工具栏，默认程序与退出不再放按钮）
    }

    // 菜单锚点：对应工具栏按钮的左下角
    POINT pt{};
    for (const auto& b : buttons_) {
        if (b.id == buttonId) {
            pt.x = static_cast<LONG>((b.rect.left) * scale_);
            pt.y = static_cast<LONG>((b.rect.bottom + 4.0f) * scale_);
            break;
        }
    }
    if (pt.x == 0 && pt.y == 0) {
        pt.x = clientPxW_ - 60;
        pt.y = static_cast<LONG>(topBarH_ * scale_);
    }
    ClientToScreen(hwnd_, &pt);
    SetForegroundWindow(hwnd_);
    const int cmd = static_cast<int>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                                                    pt.x, pt.y, 0, hwnd_, nullptr));
    DestroyMenu(menu);
    if (cmd != 0) {
        ExecuteCommand(cmd);
    }
}

void MainWindow::ShowContextMenu(int clientX, int clientY) {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }
    if (ctxChapter_ >= 0 && ctxBlock_ >= 0) {
        AppendMenuW(menu, MF_STRING, kCmdReadFromHere, L"从这里开始朗读");
    }
    if (ttsState_ == TtsState::Playing) {
        AppendMenuW(menu, MF_STRING, kCmdPauseResume, L"暂停朗读");
    } else if (ttsState_ == TtsState::Paused) {
        AppendMenuW(menu, MF_STRING, kCmdPauseResume, L"继续朗读");
    }
    if (ttsState_ != TtsState::Idle) {
        AppendMenuW(menu, MF_STRING, kCmdStopTts2, L"停止朗读");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdCopyBlock, L"复制本段文字");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdFontInc, L"放大字号");
    AppendMenuW(menu, MF_STRING, kCmdFontDec, L"缩小字号");

    POINT pt{clientX, clientY};
    ClientToScreen(hwnd_, &pt);
    SetForegroundWindow(hwnd_);
    const int cmd = static_cast<int>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                                                    pt.x, pt.y, 0, hwnd_, nullptr));
    DestroyMenu(menu);
    if (cmd != 0) {
        ExecuteCommand(cmd);
    }
}

void MainWindow::ShowAboutDialog() {
    std::wstring text;
    text += L"BookVoice 电子书朗读阅读器\r\n\r\n";
    text += L"支持格式：PDF、EPUB、TXT、Markdown\r\n\r\n";
    text += L"快捷键：\r\n";
    text += L"  Ctrl+Alt+Z（全局）      开始 / 暂停 / 继续朗读\r\n";
    text += L"  Ctrl+Alt+S（全局）      停止朗读\r\n";
    text += L"  Ctrl+O                  打开文件\r\n";
    text += L"  Ctrl+Alt+Z               开始 / 暂停 / 继续朗读（全局）\r\n";
    text += L"  Ctrl+Alt+S               停止朗读（全局）\r\n";
    text += L"  媒体播放/暂停键          开始 / 暂停 / 继续朗读（全局）\r\n";
    text += L"  Space                   开始 / 暂停 / 继续朗读\r\n";
    text += L"  Tab                     显示 / 隐藏目录\r\n";
    text += L"  双击正文                从该处开始朗读\r\n";
    text += L"  右键正文                其他朗读操作\r\n";
    text += L"  ← / →                   上一章 / 下一章\r\n";
    text += L"  PgUp / PgDn、↑ / ↓      翻页与滚动\r\n";
    text += L"  Ctrl+滚轮、Ctrl + / -   调整字号\r\n";
    text += L"  F11 / Esc               全屏 / 退出全屏\r\n";
    text += L"  Ctrl+Home / Ctrl+End    跳到全书开头 / 结尾\r\n\r\n";
    text += L"全局热键状态：";
    text += hotkeyToggleOk_ ? L"Ctrl+Alt+Z 已注册" : L"Ctrl+Alt+Z 注册失败（可能被占用）";
    text += L"；";
    text += hotkeyStopOk_ ? L"Ctrl+Alt+S 已注册" : L"Ctrl+Alt+S 注册失败（可能被占用）";
    text += L"；媒体键钩子";
    text += mediaKeyHookOk_ ? L"已安装" : L"安装失败";
    MessageBoxW(hwnd_, text.c_str(), L"BookVoice - 帮助", MB_OK | MB_ICONINFORMATION);
}

void MainWindow::HandleMediaPlayPause() {
    // 键盘可能同时触发低级钩子与 WM_APPCOMMAND，短时间内去重。
    const ULONGLONG now = GetTickCount64();
    if (lastMediaToggleTick_ != 0 && now - lastMediaToggleTick_ < 250) {
        return;
    }
    lastMediaToggleTick_ = now;
    ToggleReading();
}

// 墨水屏清残影全部在后台完成：翻页（PgDn/PgUp 或滚轮滚满一屏）后自动发一次
// DDC/CI 全刷命令，界面上不提供手动按钮，也不弹提示。
void MainWindow::RefreshEink() {
    if (!config_.einkRefresh) {
        return;
    }
    bv::RefreshEinkDisplay();
}

void MainWindow::ExecuteCommand(int id) {
    switch (id) {
        case kCmdOpen:
            ShowOpenDialog();
            return;
        case kCmdToggleSidebar:
            ToggleSidebar();
            return;
        case kCmdFontDec:
            ChangeFontSize(-2);
            return;
        case kCmdFontInc:
            ChangeFontSize(2);
            return;
        case kCmdToggleTts:
            TogglePlaybackFromUi();
            return;
        case kCmdStopTts:
        case kCmdStopTts2:
            StopReading();
            return;
        case kCmdMarginMenu:
        case kCmdRateMenu:
        case kCmdVoiceMenu:
        case kCmdFontMenu:
        case kCmdRecentMenu:
            ShowButtonMenu(id);
            return;
        case kCmdPrevChapter:
            PrevChapter();
            return;
        case kCmdNextChapter:
            NextChapter();
            return;
        case kCmdFullscreen:
            ToggleFullscreen();
            return;
        case kCmdExit:
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            return;
        case kCmdReadFromHere:
            if (ctxChapter_ >= 0 && ctxBlock_ >= 0) {
                StartReadingFrom(ctxChapter_, ctxBlock_, ctxOffset_);
            }
            return;
        case kCmdPauseResume:
            if (ttsState_ == TtsState::Paused) {
                ResumeReading();
            } else if (ttsState_ == TtsState::Playing) {
                PauseReading();
            }
            return;
        case kCmdCopyBlock: {
            if (!hasDoc_ || ctxChapter_ < 0 || ctxChapter_ >= static_cast<int>(doc_.chapters.size())) {
                return;
            }
            const Chapter& ch = doc_.chapters[static_cast<size_t>(ctxChapter_)];
            if (ctxBlock_ < 0 || ctxBlock_ >= static_cast<int>(ch.blocks.size())) {
                return;
            }
            const std::wstring& text = ch.blocks[static_cast<size_t>(ctxBlock_)].plain;
            if (text.empty()) {
                return;
            }
            if (OpenClipboard(hwnd_)) {
                EmptyClipboard();
                const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
                HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
                if (mem != nullptr) {
                    void* dst = GlobalLock(mem);
                    if (dst != nullptr) {
                        memcpy(dst, text.c_str(), bytes);
                        GlobalUnlock(mem);
                        if (SetClipboardData(CF_UNICODETEXT, mem) == nullptr) {
                            GlobalFree(mem);
                        } else {
                            SetStatus(L"已复制本段文字", 1800);
                        }
                    } else {
                        GlobalFree(mem);
                    }
                }
                CloseClipboard();
            }
            return;
        }
        case kCmdAbout:
            ShowAboutDialog();
            return;
        case kCmdRegisterDefault: {
            wchar_t exeBuf[MAX_PATH * 4]{};
            const DWORD n = GetModuleFileNameW(nullptr, exeBuf, ARRAYSIZE(exeBuf));
            const std::wstring exePath(exeBuf, n);
            std::wstring err;
            if (!RegisterFileAssociations(exePath, &err)) {
                MessageBoxW(hwnd_, (L"注册文件关联失败：" + err).c_str(), L"BookVoice", MB_OK | MB_ICONERROR);
                return;
            }
            if (!OpenDefaultAppsSettings()) {
                MessageBoxW(hwnd_,
                            L"已注册为 PDF / EPUB / TXT / Markdown 的可选打开程序。\r\n"
                            L"无法自动打开 Windows 设置，请手动到：设置 → 应用 → 默认应用 → 按文件类型选择 BookVoice。",
                            L"BookVoice", MB_OK | MB_ICONINFORMATION);
            }
            SetStatus(L"已注册文件关联：请在 Windows 设置中按文件类型把默认程序设为 BookVoice", 6000);
            return;
        }
        default:
            break;
    }

    // 语音菜单占用 2000..2064（2000 自动，2001 起依次为各语音），不与语速/字体命令区间重叠。
    if (id >= kCmdVoiceBase && id < kCmdVoiceBase + 1 + 64) {
        if (!EnsureTts()) {
            return;
        }
        const int voiceIdx = id - kCmdVoiceBase - 1;
        if (voiceIdx < 0) {
            const int autoIdx = AutoVoiceIndex();
            if (autoIdx >= 0) {
                tts_.SelectVoiceByIndex(autoIdx);
            }
            config_.voiceTokenId.clear();
            config_.Save();
            SetStatus(L"朗读语音：自动（优先中文男声）", 2200);
        } else if (voiceIdx < static_cast<int>(tts_.Voices().size())) {
            if (tts_.SelectVoiceByIndex(voiceIdx)) {
                config_.voiceTokenId = tts_.Voices()[static_cast<size_t>(voiceIdx)].tokenId;
                config_.Save();
                SetStatus(L"朗读语音：" + tts_.Voices()[static_cast<size_t>(voiceIdx)].label, 2600);
            }
        }
        return;
    }
    if (id >= kCmdRateBase && id < kCmdRateBase + static_cast<int>(std::size(kRateValues))) {
        SetRate(kRateValues[id - kCmdRateBase]);
        return;
    }
    if (id >= kCmdFontBase && id < kCmdFontBase + static_cast<int>(sizeof(kFontFamilies) / sizeof(kFontFamilies[0]))) {
        ChangeFontFamily(kFontFamilies[id - kCmdFontBase][0]);
        return;
    }
    if (id >= kCmdMarginBase && id < kCmdMarginBase + static_cast<int>(sizeof(kMarginPresets) / sizeof(kMarginPresets[0]))) {
        SetMarginX(kMarginPresets[id - kCmdMarginBase].dip);
        return;
    }
    if (id >= kCmdRecentBase && id < kCmdRecentBase + 64) {
        const int idx = id - kCmdRecentBase;
        if (idx >= 0 && idx < static_cast<int>(config_.recent.size())) {
            OpenFile(config_.recent[static_cast<size_t>(idx)].path);
        }
        return;
    }
}

// ---------------------------------------------------------------------------
// 输入处理
// ---------------------------------------------------------------------------

D2D1_POINT_2F MainWindow::ToDip(LPARAM lParam) const {
    return D2D1::Point2F(GET_X_LPARAM(lParam) / scale_, GET_Y_LPARAM(lParam) / scale_);
}

int MainWindow::ButtonAt(D2D1_POINT_2F p) const {
    for (const auto& b : buttons_) {
        if (PointInRectF(b.rect, p)) {
            return b.id;
        }
    }
    return 0;
}

int MainWindow::TocRowAt(D2D1_POINT_2F p) const {
    if (!hasDoc_ || !config_.sidebarVisible) {
        return -1;
    }
    const float listTop = topBarH_ + 44.0f;
    if (p.x < 0.0f || p.x >= sidebarW_ || p.y < listTop || p.y >= contentBottom_) {
        return -1;
    }
    const float listY = p.y - listTop + sidebarScroll_;
    for (int i = 0; i < static_cast<int>(tocRows_.size()); ++i) {
        const TocRow& row = tocRows_[static_cast<size_t>(i)];
        if (listY >= row.y && listY < row.y + row.height) {
            return i;
        }
    }
    return -1;
}

int MainWindow::WelcomeHit(D2D1_POINT_2F p) const {
    if (hasDoc_) {
        return -1;
    }
    if (PointInRectF(welcomeOpenRect_, p)) {
        return 0;
    }
    for (int i = 0; i < static_cast<int>(recentRects_.size()); ++i) {
        if (PointInRectF(recentRects_[static_cast<size_t>(i)], p)) {
            return 1 + i;
        }
    }
    return -1;
}

bool MainWindow::InContent(D2D1_POINT_2F p) const {
    return hasDoc_ && p.x >= contentAreaX_ && p.x < contentAreaX_ + contentAreaW_ && p.y >= contentAreaY_ &&
           p.y < contentBottom_;
}

void MainWindow::UpdateHover(D2D1_POINT_2F p) {
    const int newBtn = ButtonAt(p);
    const int newToc = hasDoc_ ? TocRowAt(p) : -1;
    const int newWelcome = hasDoc_ ? -1 : WelcomeHit(p);

    bool newScrollbarHover = false;
    if (hasDoc_) {
        bool visible = false;
        const D2D1_RECT_F thumb = ScrollbarThumbRect(visible);
        if (visible && p.x >= contentAreaX_ + contentAreaW_ - 16.0f && p.x <= contentAreaX_ + contentAreaW_ &&
            p.y >= contentAreaY_ && p.y <= contentBottom_ && p.y >= thumb.top - 10.0f && p.y <= thumb.bottom + 10.0f) {
            newScrollbarHover = true;
        }
    }

    if (newBtn != hoverButtonId_ || newToc != hoverTocRow_ || newWelcome != hoverWelcome_ ||
        newScrollbarHover != hoverScrollbar_) {
        hoverButtonId_ = newBtn;
        hoverTocRow_ = newToc;
        hoverWelcome_ = newWelcome;
        hoverScrollbar_ = newScrollbarHover;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void MainWindow::OnMouseMove(LPARAM lParam) {
    const D2D1_POINT_2F p = ToDip(lParam);
    if (!mouseTracking_) {
        TRACKMOUSEEVENT tme{};
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd_;
        TrackMouseEvent(&tme);
        mouseTracking_ = true;
    }
    if (draggingScrollbar_) {
        bool visible = false;
        ScrollbarThumbRect(visible);
        const float trackTop = contentAreaY_ + 8.0f;
        const float trackH = std::max(20.0f, contentAreaH_ - 16.0f);
        float thumbH = 0.0f;
        if (builtLayoutValid_ && !chapterLayouts_.empty()) {
            const float total = docTotalHeight_;
            thumbH = std::max(40.0f, std::min(trackH, trackH * contentAreaH_ / std::max(1.0f, total)));
        }
        const float denom = std::max(1.0f, trackH - thumbH);
        const float newThumbTop = p.y - dragOffsetY_;
        const float t = std::clamp((newThumbTop - trackTop) / denom, 0.0f, 1.0f);
        scrollY_ = t * MaxScroll();
        ClampScroll();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    UpdateHover(p);
}

void MainWindow::OnLButtonDown(LPARAM lParam) {
    const D2D1_POINT_2F p = ToDip(lParam);
    SetFocus(hwnd_);
    pressedButtonId_ = ButtonAt(p);
    if (pressedButtonId_ != 0) {
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (hasDoc_) {
        bool visible = false;
        const D2D1_RECT_F thumb = ScrollbarThumbRect(visible);
        const float right = contentAreaX_ + contentAreaW_;
        if (visible && p.x >= right - 18.0f && p.x <= right && p.y >= contentAreaY_ && p.y <= contentBottom_) {
            if (p.y >= thumb.top - 4.0f && p.y <= thumb.bottom + 4.0f) {
                draggingScrollbar_ = true;
                dragOffsetY_ = p.y - thumb.top;
                SetCapture(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return;
            }
            // 点击轨道空白处：向上/下翻一屏
            if (p.y < thumb.top) {
                scrollY_ -= contentAreaH_ * 0.9f;
            } else {
                scrollY_ += contentAreaH_ * 0.9f;
            }
            ClampScroll();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
}

void MainWindow::OnLButtonUp(LPARAM lParam) {
    const D2D1_POINT_2F p = ToDip(lParam);
    if (draggingScrollbar_) {
        draggingScrollbar_ = false;
        ReleaseCapture();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    const int pressed = pressedButtonId_;
    pressedButtonId_ = 0;
    const int btn = ButtonAt(p);
    if (pressed != 0) {
        InvalidateRect(hwnd_, nullptr, FALSE);
        if (btn == pressed) {
            ExecuteCommand(btn);
        }
        return;
    }
    if (hasDoc_) {
        const int row = TocRowAt(p);
        if (row >= 0) {
            JumpToToc(tocRows_[static_cast<size_t>(row)].tocIndex);
        }
        return;
    }
    const int hit = WelcomeHit(p);
    if (hit == 0) {
        ShowOpenDialog();
    } else if (hit >= 1) {
        const int idx = hit - 1;
        if (idx >= 0 && idx < static_cast<int>(config_.recent.size())) {
            OpenFile(config_.recent[static_cast<size_t>(idx)].path);
        }
    }
}

void MainWindow::OnLButtonDblClk(LPARAM lParam) {
    const D2D1_POINT_2F p = ToDip(lParam);
    if (!hasDoc_ || !InContent(p) || !builtLayoutValid_ || chapterLayouts_.empty()) {
        return;
    }
    const float globalY = scrollY_ + (p.y - contentAreaY_);
    const int ch = std::clamp(ChapterAtGlobalY(globalY), 0, static_cast<int>(doc_.chapters.size()) - 1);
    const ChapterLayout* lay = LayoutAt(ch);
    if (!lay || !lay->IsValid()) {
        return;
    }
    int blockIdx = -1;
    int offset = 0;
    const float viewX = p.x - contentAreaX_;
    const float viewY = p.y - contentAreaY_;
    const float localScroll = scrollY_ - ChapterTop(ch);
    if (lay->HitTest(doc_.chapters[static_cast<size_t>(ch)], viewX, viewY, localScroll, blockIdx, offset)) {
        StartReadingFrom(ch, blockIdx, offset);
    }
}

void MainWindow::OnRButtonUp(LPARAM lParam) {
    const D2D1_POINT_2F p = ToDip(lParam);
    if (!hasDoc_ || !InContent(p) || !builtLayoutValid_ || chapterLayouts_.empty()) {
        return;
    }
    const float globalY = scrollY_ + (p.y - contentAreaY_);
    const int ch = std::clamp(ChapterAtGlobalY(globalY), 0, static_cast<int>(doc_.chapters.size()) - 1);
    const ChapterLayout* lay = LayoutAt(ch);
    int blockIdx = -1;
    int offset = 0;
    const float viewX = p.x - contentAreaX_;
    const float viewY = p.y - contentAreaY_;
    const float localScroll = scrollY_ - ChapterTop(ch);
    if (lay && lay->IsValid() &&
        lay->HitTest(doc_.chapters[static_cast<size_t>(ch)], viewX, viewY, localScroll, blockIdx, offset)) {
        ctxChapter_ = ch;
        ctxBlock_ = blockIdx;
        ctxOffset_ = offset;
    } else {
        ctxChapter_ = ch;
        ctxBlock_ = -1;
        ctxOffset_ = 0;
    }
    ShowContextMenu(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
}

void MainWindow::OnMouseWheel(WPARAM wParam, LPARAM lParam) {
    if (!hasDoc_) {
        return;
    }
    POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    ScreenToClient(hwnd_, &pt);
    const D2D1_POINT_2F p{pt.x / scale_, pt.y / scale_};
    const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
    if (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) {
        ChangeFontSize(delta > 0 ? 2 : -2);
        return;
    }
    const float steps = static_cast<float>(delta) / 120.0f;
    if (config_.sidebarVisible && p.x < sidebarW_ && p.y >= topBarH_ && p.y < contentBottom_) {
        const float viewH = std::max(10.0f, contentBottom_ - topBarH_ - 44.0f);
        sidebarScroll_ = std::clamp(sidebarScroll_ - steps * 108.0f, 0.0f, std::max(0.0f, tocContentHeight_ - viewH));
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    scrollY_ -= steps * 108.0f;
    ClampScroll();
    InvalidateRect(hwnd_, nullptr, FALSE);
    // 滚轮累计滚动满一屏，按“翻页”处理，让墨水屏全刷一次
    if (config_.einkRefresh) {
        einkScrollAccum_ += std::fabs(steps) * 108.0f;
        if (einkScrollAccum_ >= std::max(160.0f, contentAreaH_ * 0.86f)) {
            einkScrollAccum_ = 0.0f;
            RefreshEink();
        }
    }
}

bool MainWindow::OnKeyDown(WPARAM key) {
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    switch (key) {
        case VK_F11:
            ToggleFullscreen();
            return true;
        case VK_ESCAPE:
            if (fullscreen_) {
                ToggleFullscreen();
                return true;
            }
            return false;
        case VK_F1:
            ShowAboutDialog();
            return true;
        case 'O':
            if (ctrl) {
                ShowOpenDialog();
                return true;
            }
            return false;
        case 'S':
            if (ctrl && hasDoc_) {
                SaveCurrentPosition();
                config_.Save();
                SetStatus(L"已保存当前阅读进度", 1800);
                return true;
            }
            return false;
        case VK_TAB:
            if (hasDoc_) {
                ToggleSidebar();
                return true;
            }
            return false;
        case VK_SPACE:
            if (hasDoc_ && !ctrl) {
                ToggleReading();
                return true;
            }
            return false;
        case VK_LEFT:
            if (hasDoc_ && !ctrl) {
                PrevChapter();
                return true;
            }
            return false;
        case VK_RIGHT:
            if (hasDoc_ && !ctrl) {
                NextChapter();
                return true;
            }
            return false;
        case VK_PRIOR:
            if (hasDoc_) {
                scrollY_ -= contentAreaH_ * 0.86f;
                ClampScroll();
                InvalidateRect(hwnd_, nullptr, FALSE);
                RefreshEink();
                return true;
            }
            return false;
        case VK_NEXT:
            if (hasDoc_) {
                scrollY_ += contentAreaH_ * 0.86f;
                ClampScroll();
                InvalidateRect(hwnd_, nullptr, FALSE);
                RefreshEink();
                return true;
            }
            return false;
        case VK_HOME:
            if (hasDoc_) {
                if (ctrl) {
                    SwitchChapter(0, 0, true);
                } else {
                    scrollY_ = 0.0f;
                    ClampScroll();
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return true;
            }
            return false;
        case VK_END:
            if (hasDoc_) {
                if (ctrl) {
                    SwitchChapter(static_cast<int>(doc_.chapters.size()) - 1, 0, true);
                } else {
                    scrollY_ = MaxScroll();
                    ClampScroll();
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return true;
            }
            return false;
        case VK_UP:
            if (hasDoc_) {
                scrollY_ -= 64.0f;
                ClampScroll();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return true;
            }
            return false;
        case VK_DOWN:
            if (hasDoc_) {
                scrollY_ += 64.0f;
                ClampScroll();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return true;
            }
            return false;
        case VK_OEM_PLUS:
        case VK_ADD:
            if (ctrl && hasDoc_) {
                ChangeFontSize(2);
                return true;
            }
            return false;
        case VK_OEM_MINUS:
        case VK_SUBTRACT:
            if (ctrl && hasDoc_) {
                ChangeFontSize(-2);
                return true;
            }
            return false;
        default:
            return false;
    }
}

}  // namespace bv