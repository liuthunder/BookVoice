#include <windows.h>

#include <objbase.h>
#include <shellapi.h>

#include <string>

#include "app.h"

namespace {

std::wstring ExtractFileArg() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) {
        return L"";
    }
    std::wstring result;
    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr || argv[i][0] == L'\0') {
            continue;
        }
        if (argv[i][0] == L'-' || argv[i][0] == L'/') {
            continue;  // 忽略选项参数
        }
        result = argv[i];
        break;
    }
    LocalFree(argv);
    return result;
}

}  // namespace

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE /*prevInstance*/, PWSTR /*cmdLine*/, int /*showCmd*/) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool comOk = SUCCEEDED(hrCo);

    const std::wstring file = ExtractFileArg();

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