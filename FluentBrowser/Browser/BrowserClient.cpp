#include "pch.h"
#include "BrowserClient.h"
#include "CefHost.h"
#include "include/cef_download_handler.h"
#include "include/cef_frame.h"
#include "include/wrapper/cef_helpers.h"
#include <shlobj.h>
#include <knownfolders.h>

namespace
{
    std::string HtmlEscape(std::string s)
    {
        std::string out;
        for (char c : s)
        {
            switch (c)
            {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out += c; break;
            }
        }
        return out;
    }
    std::string PercentEncode(std::string const& s)
    {
        static const char* hex = "0123456789ABCDEF";
        std::string out;
        for (unsigned char c : s)
        {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                c == '-' || c == '_' || c == '.' || c == '~')
                out += (char)c;
            else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
        }
        return out;
    }
    std::wstring SanitizeFileName(std::wstring name)
    {
        // File name only: strip any directory components (path traversal) and
        // characters Windows forbids in file names.
        name = std::filesystem::path(name).filename().wstring();
        for (auto& c : name)
            if (c < 32 || wcschr(L"<>:/\\|?*", c)) c = L'_';
        while (!name.empty() && (name.back() == L'.' || name.back() == L' ')) name.pop_back();
        if (name.empty()) name = L"download";
        return name;
    }
}

bool BrowserClient::OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int,
    const CefString& target_url, const CefString&, CefLifeSpanHandler::WindowOpenDisposition, bool,
    const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>&, CefBrowserSettings&,
    CefRefPtr<CefDictionaryValue>&, bool*)
{
    // Open popups (target=_blank, window.open, context menu) as a new tab.
    // Without this, CEF creates a separate popup window sharing this client,
    // OnAfterCreated overwrites browser_, and the original tab is orphaned.
    if (callbacks_.OnPopup) callbacks_.OnPopup(target_url.ToWString());
    return true; // cancel the popup browser
}
void BrowserClient::OnAfterCreated(CefRefPtr<CefBrowser> browser)
{
    if (browser->IsPopup()) return; // DevTools etc. must not hijack the tab
    {
        std::lock_guard<std::mutex> lock(browserMutex_);
        browser_ = browser;
    }
    FluentBrowserCef::BrowserCreated();
    if (callbacks_.OnBrowserCreated) callbacks_.OnBrowserCreated();
}
bool BrowserClient::DoClose(CefRefPtr<CefBrowser>)
{
    // Return true: we manage closing ourselves. Returning false makes CEF send
    // WM_CLOSE to the top-level owner window, closing the whole app when a
    // single tab (or JS window.close()) is closed.
    return true;
}
void BrowserClient::OnBeforeClose(CefRefPtr<CefBrowser> browser)
{
    if (browser->IsPopup()) return;
    {
        std::lock_guard<std::mutex> lock(browserMutex_);
        browser_ = nullptr;
    }
    FluentBrowserCef::BrowserClosed();
    if (callbacks_.OnBrowserClosed) callbacks_.OnBrowserClosed();
}
void BrowserClient::OnAddressChange(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, const CefString& url)
{
    if (frame && frame->IsMain() && callbacks_.OnAddress) callbacks_.OnAddress(url.ToWString());
}
void BrowserClient::OnTitleChange(CefRefPtr<CefBrowser>, const CefString& title)
{
    if (callbacks_.OnTitle) callbacks_.OnTitle(title.ToWString());
}
void BrowserClient::OnLoadingStateChange(CefRefPtr<CefBrowser>, bool isLoading, bool canGoBack, bool canGoForward)
{
    if (callbacks_.OnLoading) callbacks_.OnLoading(isLoading, canGoBack, canGoForward);
}
void BrowserClient::OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, ErrorCode errorCode, const CefString& errorText, const CefString& failedUrl)
{
    if (!frame || !frame->IsMain()) return;
    if (errorCode == ERR_ABORTED) return; // user stopped / navigation superseded
    std::string url = failedUrl.ToString();
    if (url.rfind("data:", 0) == 0) return; // never recurse into our own error page
    std::string html = "<html><head><meta charset='utf-8'><title>ページを開けません</title></head>"
        "<body style='font-family:sans-serif;padding:32px'>"
        "<h2>ページを開けませんでした</h2><p>" + HtmlEscape(url) + "</p><p>" +
        HtmlEscape(errorText.ToString()) + "</p></body></html>";
    frame->LoadURL("data:text/html;charset=utf-8," + PercentEncode(html));
}
void BrowserClient::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus,
    int, const CefString&)
{
    // Renderer crashed: reload instead of leaving a permanently blank tab.
    if (browser && !browser->IsPopup()) browser->Reload();
}
bool BrowserClient::CanDownload(CefRefPtr<CefBrowser>, const CefString&, const CefString&) { return true; }
bool BrowserClient::OnBeforeDownload(CefRefPtr<CefBrowser>, CefRefPtr<CefDownloadItem>,
    const CefString& suggested_name, CefRefPtr<CefBeforeDownloadCallback> callback)
{
    std::wstring name = SanitizeFileName(suggested_name.ToWString());
    std::filesystem::path dir;
    PWSTR known = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &known)) && known)
    {
        dir = known;
        CoTaskMemFree(known);
    }
    else
    {
        wchar_t path[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, 0, path)))
            dir = std::filesystem::path(path) / L"Downloads";
        else
            dir = FluentBrowserCef::LocalAppDataDir();
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::path target = dir / name;
    // Never silently overwrite an existing file: name (1).ext, name (2).ext, ...
    if (std::filesystem::exists(target))
    {
        auto stem = target.stem().wstring();
        auto ext = target.extension().wstring();
        for (int i = 1; i < 1000; ++i)
        {
            auto cand = dir / (stem + L" (" + std::to_wstring(i) + L")" + ext);
            if (!std::filesystem::exists(cand)) { target = cand; break; }
        }
    }
    callback->Continue(target.wstring(), false); // no save-as dialog in v0.1
    if (callbacks_.OnDownload) callbacks_.OnDownload(target.filename().wstring(), 0, false, false);
    return true; // callback executed: continue the download (CEF 131)
}
void BrowserClient::OnDownloadUpdated(CefRefPtr<CefBrowser>, CefRefPtr<CefDownloadItem> item, CefRefPtr<CefDownloadItemCallback>)
{
    if (!item || !callbacks_.OnDownload) return;
    callbacks_.OnDownload(item->GetSuggestedFileName().ToWString(),
        item->GetPercentComplete(), item->IsComplete(), item->IsCanceled());
}
bool BrowserClient::OnKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& e, CefEventHandle)
{
    if (e.type != KEYEVENT_RAWKEYDOWN) return false;
    bool ctrl = (e.modifiers & EVENTFLAG_CONTROL_DOWN) != 0;
    bool shift = (e.modifiers & EVENTFLAG_SHIFT_DOWN) != 0;
    bool alt = (e.modifiers & EVENTFLAG_ALT_DOWN) != 0;
    auto fire = [&](const char* a) { if (callbacks_.OnShortcut) callbacks_.OnShortcut(a); return true; };
    if (e.windows_key_code == VK_F12 && !ctrl && !alt)
    {
        auto host = browser->GetHost();
        if (host->HasDevTools()) host->CloseDevTools();
        else host->ShowDevTools(CefWindowInfo{}, nullptr, CefBrowserSettings{}, CefPoint{});
        return true;
    }
    if (!ctrl || alt) return false;
    if (e.windows_key_code == VK_TAB) return fire(shift ? "prevtab" : "nexttab");
    if (shift) return false; // Ctrl+Shift+T/W/... are different commands; don't misfire
    switch (e.windows_key_code)
    {
    case 'T': return fire("newtab");
    case 'W': return fire("closetab");
    case 'L': return fire("focusbar");
    case 'R': return fire("reload");
    case 'F': return fire("find");
    default: return false;
    }
}
void BrowserClient::OnBeforeContextMenu(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefContextMenuParams>, CefRefPtr<CefMenuModel>)
{
    // Intentionally empty: keep CEF's default context menu.
}

bool BrowserClient::OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
    CefRefPtr<CefRequest> request, bool, bool)
{
    // chrome://settings renders in CEF but its controls are wired to Chrome
    // profile services CEF does not provide, so clicks do nothing. Route it
    // to our own Fluent settings dialog instead.
    if (frame && frame->IsMain() && request)
    {
        std::wstring url = request->GetURL().ToWString();
        if (url.rfind(L"chrome://settings", 0) == 0)
        {
            if (callbacks_.OnShortcut) callbacks_.OnShortcut("settings");
            return true;
        }
    }
    return false;
}
