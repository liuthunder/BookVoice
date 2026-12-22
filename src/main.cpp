#include <windows.h>

#include <objbase.h>
#include <shellapi.h>

#include <string>
#include <vector>

#include "app.h"
#include "file_assoc.h"

namespace {

struct CliOptions {
    std::wstring file;
    bool registerAssoc = false;  // --register：注册为可选打开程序后退出
    bool defaultApps = false;    // --default-apps：注册并打开 Windows 默认应用设置页
    bool help = false;           // --help / -h
};

std::wstring GetExecutablePath() {
    std::vector<wchar_t> buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) {
            return L"";
        }
        if (n < buf.size() - 1) {
            return std::wstring(buf.data(), n);
        }
        buf.resize(buf.size() * 2);
    }
}

CliOptions ParseCommandLine() {
    CliOptions opts;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) {
        return opts;
    }
    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr) {
            continue;
        }
        const std::wstring a = argv[i];
        if (a.empty()) {
            continue;
        }
        if (a == L"--open" || a == L"-o") {
            if (i + 1 < argc && argv[i + 1] != nullptr && argv[i + 1][0] != L'\0') {
                opts.file = argv[++i];
            }
            continue;
        }
        if (a == L"--register") {
            opts.registerAssoc = true;
            continue;
        }
        if (a == L"--default-apps" || a == L"--set-default") {
            opts.registerAssoc = true;
            opts.defaultApps = true;
            continue;
        }
        if (a == L"--help" || a == L"-h" || a == L"/?") {
            opts.help = true;
            continue;
        }
        if (a[0] == L'-' || a[0] == L'/') {
            continue;  // 忽略其他选项参数
        }
        if (opts.file.empty()) {
            opts.file = a;  // 位置参数：直接打开该文件
        }
    }
    LocalFree(argv);
    return opts;
}

void ShowCliHelp() {
    const std::wstring text =
        L"用法：\r\n"
        L"  BookVoice.exe [文件]            打开指定文件（没有文件时打开上一次阅读的文件）\r\n"
        L"  BookVoice.exe --open <文件>     同上，显式指定文件\r\n"
        L"  BookVoice.exe --register        注册为 PDF/EPUB/TXT/MD 的可选打开程序\r\n"
        L"  BookVoice.exe --default-apps    注册并打开 Windows“默认应用”设置页，把 BookVoice 设为默认\r\n"
        L"  BookVoice.exe --help            显示本帮助\r\n\r\n"
        L"也可以直接把 PDF / EPUB / TXT / MD 文件拖进 BookVoice 窗口打开。";
    MessageBoxW(nullptr, text.c_str(), L"BookVoice 命令行用法", MB_OK | MB_ICONINFORMATION);
}

}  // namespace

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE /*prevInstance*/, PWSTR /*cmdLine*/, int /*showCmd*/) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool comOk = SUCCEEDED(hrCo);

    const CliOptions opts = ParseCommandLine();
    const std::wstring file = opts.file;

    if (opts.help) {
        ShowCliHelp();
        if (comOk) {
            CoUninitialize();
        }
        return 0;
    }

    // 文件关联注册（--register / --default-apps）：写入 HKCU，不启动主窗口。
    if (opts.registerAssoc) {
        const std::wstring exePath = GetExecutablePath();
        std::wstring err;
        if (!bv::RegisterFileAssociations(exePath, &err)) {
            MessageBoxW(nullptr, (L"注册文件关联失败：" + err).c_str(), L"BookVoice", MB_OK | MB_ICONERROR);
            if (comOk) {
                CoUninitialize();
            }
            return 1;
        }
        if (opts.defaultApps) {
            if (!bv::OpenDefaultAppsSettings()) {
                MessageBoxW(nullptr, L"已注册文件关联，但无法打开 Windows“默认应用”设置页。\r\n请手动打开 设置 → 应用 → 默认应用 → 按文件类型选择 BookVoice。",
                            L"BookVoice", MB_OK | MB_ICONINFORMATION);
            }
        }
        if (comOk) {
            CoUninitialize();
        }
        return 0;
    }

    // 单实例：第二次启动时把文件路径转发给已运行的主窗口。
    // 自动化测试可通过环境变量 BOOKVOICE_NO_SINGLE_INSTANCE=1 启动独立实例。
    bool allowMultiInstance = false;
    {
        wchar_t flag[16]{};
        const DWORD n = GetEnvironmentVariableW(L"BOOKVOICE_NO_SINGLE_INSTANCE", flag, ARRAYSIZE(flag));
        allowMultiInstance = (n > 0 && flag[0] != L'\0' && flag[0] != L'0');
    }
    HANDLE mutex = nullptr;
    const bool alreadyRunning =
        !allowMultiInstance && (mutex = CreateMutexW(nullptr, TRUE, L"Local\\BookVoiceSingleInstance")) != nullptr &&
        GetLastError() == ERROR_ALREADY_EXISTS;
    if (alreadyRunning) {
        HWND existing = nullptr;
        for (int i = 0; i < 40 && existing == nullptr; ++i) {
            existing = FindWindowW(bv::kMainWindowClass, nullptr);
            if (existing == nullptr) {
                Sleep(50);
            }
        }
        if (existing != nullptr) {
            if (!file.empty()) {
                COPYDATASTRUCT cds{};
                cds.dwData = bv::kCopyDataOpenFile;
                cds.cbData = static_cast<DWORD>((file.size() + 1) * sizeof(wchar_t));
                cds.lpData = const_cast<wchar_t*>(file.c_str());
                DWORD_PTR result = 0;
                SendMessageTimeoutW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds), SMTO_ABORTIFHUNG, 5000,
                                    &result);
            }
            if (IsIconic(existing)) {
                ShowWindow(existing, SW_RESTORE);
            }
            SetForegroundWindow(existing);
        }
        if (mutex != nullptr) {
            CloseHandle(mutex);
        }
        if (comOk) {
            CoUninitialize();
        }
        return 0;
    }

    if (!bv::MainWindow::RegisterWindowClass(instance)) {
        if (mutex != nullptr) {
            CloseHandle(mutex);
        }
        if (comOk) {
            CoUninitialize();
        }
        MessageBoxW(nullptr, L"注册窗口类失败。", L"BookVoice", MB_OK | MB_ICONERROR);
        return 1;
    }

    int exitCode = 0;
    {
        bv::MainWindow window(instance);
        if (!window.Create(file)) {
            MessageBoxW(nullptr, L"创建主窗口失败。", L"BookVoice", MB_OK | MB_ICONERROR);
            exitCode = 1;
        } else {
            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            exitCode = static_cast<int>(msg.wParam);
        }
    }

    if (mutex != nullptr) {
        CloseHandle(mutex);
    }
    if (comOk) {
        CoUninitialize();
    }
    return exitCode;
}