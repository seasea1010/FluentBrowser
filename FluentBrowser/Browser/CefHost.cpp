#include "pch.h"
#include "CefHost.h"
#include "BrowserClient.h"
#include "include/cef_app.h"
#include "include/cef_browser_process_handler.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_helpers.h"
#include <atomic>

namespace
{
    bool g_initialized = false;
    std::atomic<int> g_browserCount{ 0 };

    class SimpleApp : public CefApp, public CefBrowserProcessHandler
    {
    public:
        SimpleApp() = default; // DISALLOW_COPY_AND_ASSIGN suppresses the implicit default ctor
        CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
        // Chrome runtime creates browsers from Chrome UI (internal pages);
        // it needs a default client or those paths crash/hang.
        CefRefPtr<CefClient> GetDefaultClient() override
        {
            return new BrowserClient(BrowserCallbacks{});
        }
        void OnBeforeCommandLineProcessing(const CefString& process_type,
            CefRefPtr<CefCommandLine> command_line) override
        {
            if (process_type.empty()) // browser process only
            {
                // Japanese locale is also set via CefSettings.locale.
                command_line->AppendSwitchWithValue("lang", "ja");
                // Startup speed: skip first-run/component-update/default-apps work.
                command_line->AppendSwitch("no-first-run");
                command_line->AppendSwitch("disable-component-update");
                command_line->AppendSwitch("disable-default-apps");
                // Extensions and sync stay enabled: chrome:// internal pages
                // (settings, extensions, ...) must be fully interactive.
                command_line->AppendSwitch("disable-background-networking");
                command_line->AppendSwitchWithValue("disable-features",
                    "Translate,OptimizationHints,MediaRouter,AutofillServerCommunication");
                // Thorium-style performance tuning (no Thorium CEF build exists).
                command_line->AppendSwitch("enable-gpu-rasterization");
                command_line->AppendSwitchWithValue("num-raster-threads", "4");
                command_line->AppendSwitchWithValue("enable-features",
                    "ParallelDownloading,CanvasOopRasterization,BackForwardCache,ThrottleDisplayNoneAndVisibilityHiddenCrossOriginIframes");
            }
        }
        IMPLEMENT_REFCOUNTING(SimpleApp);
        DISALLOW_COPY_AND_ASSIGN(SimpleApp);
    };

    LRESULT CALLBACK HostWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (msg == WM_SIZE)
        {
            if (HWND child = GetWindow(hwnd, GW_CHILD))
                SetWindowPos(child, nullptr, 0, 0, LOWORD(lp), HIWORD(lp), SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        if (msg == WM_SETFOCUS)
        {
            // Forward focus to the CEF child so keyboard input reaches the page
            // after tab switches without requiring a click.
            if (HWND child = GetWindow(hwnd, GW_CHILD)) SetFocus(child);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

namespace FluentBrowserCef
{
    std::wstring LocalAppDataDir()
    {
        wchar_t buf[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
        std::wstring base = (n > 0 && n < MAX_PATH) ? buf : L".";
        return (std::filesystem::path(base) / L"FluentBrowser").wstring();
    }

    int HandleSubprocessIfNeeded(HINSTANCE instance)
    {
        CefMainArgs mainArgs(instance);
        auto app = CefRefPtr<SimpleApp>(new SimpleApp());
        return CefExecuteProcess(mainArgs, app, nullptr);
    }

    bool InitializeCef(HINSTANCE instance)
    {
        if (g_initialized) return true;
        std::filesystem::path dir = LocalAppDataDir();
        std::error_code ec;
        std::filesystem::create_directories(dir / L"Cache158", ec);

        CefMainArgs mainArgs(instance);
        auto app = CefRefPtr<SimpleApp>(new SimpleApp());
        CefSettings settings;
        settings.no_sandbox = true; // portable/unpackaged dev build: no CEF sandbox helper setup; documented in README
        settings.multi_threaded_message_loop = true; // CEF runs its own UI thread; we marshal back via DispatcherQueue
        settings.external_message_pump = false;
        settings.chrome_runtime = true; // proper Chrome bootstrap (switch in callback is too late)
        CefString(&settings.cache_path) = (dir / L"Cache158").wstring();
        CefString(&settings.root_cache_path) = (dir / L"Cache158").wstring();
        CefString(&settings.log_file) = (dir / L"cef.log").wstring();
        settings.log_severity = LOGSEVERITY_VERBOSE; // temporary: pinpoint startup hang // keep cef.log for crash diagnosis
        CefString(&settings.locale) = "ja";
        // locale only localizes CEF UI; web content needs Accept-Language too.
        CefString(&settings.accept_language_list) = "ja-JP,ja,en-US,en";
        g_initialized = CefInitialize(mainArgs, settings, app, nullptr);
        return g_initialized;
    }

    void BrowserCreated() { ++g_browserCount; }
    void BrowserClosed() { --g_browserCount; }
    void ShutdownCef()
    {
        if (!g_initialized) return;
        // Browsers close asynchronously (multi_threaded_message_loop runs the
        // CEF UI thread separately); wait briefly for every OnBeforeClose.
        for (int i = 0; i < 1000 && g_browserCount.load() > 0; ++i) Sleep(10);
        CefShutdown();
        g_initialized = false;
    }
    bool IsCefInitialized() { return g_initialized; }

    HWND CreateHostWindow(HWND parent)
    {
        static const wchar_t* kClass = L"FluentBrowserCefHostWnd";
        static bool registered = false;
        if (!registered)
        {
            WNDCLASSEXW wc{ sizeof(wc) };
            wc.lpfnWndProc = HostWndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = kClass;
            wc.style = CS_HREDRAW | CS_VREDRAW;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
            if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                return nullptr;
            registered = true;
        }
        return CreateWindowExW(0, kClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
            0, 0, 0, 0, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    }
}
