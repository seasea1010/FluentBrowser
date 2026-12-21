#include "pch.h"
#include <exception>
#include "App.xaml.h"
#include "MainWindow.xaml.h"
#include "Browser/CefHost.h"
using namespace winrt;
using namespace Microsoft::UI::Xaml;

namespace winrt::FluentBrowser::implementation
{
    App::App()
    {
        InitializeComponent();
        UnhandledException({ this, &App::OnUnhandledException });
#if defined _DEBUG && !defined DISABLE_XAML_GENERATED_BREAK_ON_UNHANDLED_EXCEPTION
        if (IsDebuggerPresent()) { auto e = DebugSettings(); e.IsBindingTracingEnabled(true); }
#endif
    }
    void App::OnUnhandledException(IInspectable const&, UnhandledExceptionEventArgs const& e)
    {
        // Never swallow silently: a silent exit with no window is undebuggable
        // (that is exactly what happened on first real-device launch).
        auto msg = e.Message();
        if (!msg.empty())
            MessageBoxW(nullptr, msg.c_str(), L"FluentBrowser - unhandled exception", MB_OK | MB_ICONERROR);
        e.Handled(true);
    }
    void App::OnLaunched(LaunchActivatedEventArgs const&)
    {
        // CEF was initialized in wWinMain (subprocess check must happen there).
        window = make<MainWindow>();
        window.Activate();
    }
}

// Entry point. CEF subprocess handling MUST run before WinUI starts:
// same-exe pattern - CEF relaunches this exe with --type=... for its
// renderer/GPU/utility processes; CefExecuteProcess handles those and
// returns >= 0, in which case we exit immediately.
namespace
{
    LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep)
    {
        wchar_t path[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", path, MAX_PATH);
        if (n > 0 && n < MAX_PATH)
        {
            std::wstring file = std::wstring(path) + L"\\FluentBrowser\\crash.log";
            FILE* f = nullptr;
            if (_wfopen_s(&f, file.c_str(), L"a") == 0 && f)
            {
                MEMORY_BASIC_INFORMATION mbi{};
                char mod[MAX_PATH] = "?";
                if (VirtualQuery(ep->ExceptionRecord->ExceptionAddress, &mbi, sizeof(mbi)))
                    GetModuleFileNameA((HMODULE)mbi.AllocationBase, mod, MAX_PATH);
                fprintf(f, "exception code=0x%08lX address=%p module=%s offset=0x%llX thread=%lu\n",
                    ep->ExceptionRecord->ExceptionCode,
                    ep->ExceptionRecord->ExceptionAddress, mod,
                    (unsigned long long)((char*)ep->ExceptionRecord->ExceptionAddress - (char*)mbi.AllocationBase),
                    GetCurrentThreadId());
                fclose(f);
            }
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
}
int __stdcall wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    if (!wcsstr(GetCommandLineW(), L"--type=")) SetUnhandledExceptionFilter(CrashFilter);
    int subprocess = FluentBrowserCef::HandleSubprocessIfNeeded(instance);
    if (subprocess >= 0) return subprocess;
    // Single instance: a second process would fight over the same CEF
    // cache_path/profile and fail initialization.
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"FluentBrowser.SingleInstance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        MessageBoxW(nullptr, L"FluentBrowser は既に起動しています。", L"FluentBrowser", MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    if (!FluentBrowserCef::InitializeCef(instance))
    {
        MessageBoxW(nullptr,
            L"CEF initialization failed. Check that icudtl.dat, resources.pak and locales\\ "
            L"are next to FluentBrowser.exe, and see %LOCALAPPDATA%\\FluentBrowser\\cef.log.",
            L"FluentBrowser", MB_OK | MB_ICONERROR);
        return 1;
    }
    try
    {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        ::winrt::Microsoft::UI::Xaml::Application::Start([](auto&&)
        {
            ::winrt::make<::winrt::FluentBrowser::implementation::App>();
        });
    }
    catch (winrt::hresult_error const& ex)
    {
        MessageBoxW(nullptr, ex.message().c_str(), L"FluentBrowser - startup error", MB_OK | MB_ICONERROR);
        return 1;
    }
    catch (std::exception const& ex)
    {
        MessageBoxA(nullptr, ex.what(), "FluentBrowser - startup error", MB_OK | MB_ICONERROR);
        return 1;
    }
    FluentBrowserCef::ShutdownCef();
    return 0;
}

// C++/WinRT generated component source. No .targets file adds it to the build,
// but it is required at link time: module.g.cpp defines WINRT_GetActivationFactory
// / WINRT_CanUnloadNow, which the WinAppSDK 1.7 XAML compiler's XamlTypeInfo.g.cpp
// references (VSDesigner block). Included here (same pattern as MainWindow.g.cpp
// in MainWindow.xaml.cpp) so no explicit ClCompile item for a not-yet-generated
// file is needed. (There is no App.g.cpp: App is a XAML-only class, not a winmd
// runtime class, so no winrt_make_FluentBrowser_App exists. XamlMetaDataProvider's
// factory comes from the targets-compiled XamlMetaDataProvider.cpp under -opt.)
#if __has_include("module.g.cpp")
#include "module.g.cpp"
#endif
