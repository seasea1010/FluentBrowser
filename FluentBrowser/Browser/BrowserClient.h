#pragma once
#include "include/cef_client.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_display_handler.h"
#include "include/cef_load_handler.h"
#include "include/cef_download_handler.h"
#include "include/cef_keyboard_handler.h"
#include "include/cef_context_menu_handler.h"
#include "include/cef_request_handler.h"
#include <functional>
#include <mutex>
#include <string>

// One BrowserClient per tab. UI callbacks are invoked on CEF threads;
// MainWindow implementations must marshal to DispatcherQueue and must not
// capture raw MainWindow/TabState pointers (weak_ptr only).
struct BrowserCallbacks
{
    std::function<void(const std::wstring& url)> OnAddress;
    std::function<void(const std::wstring& title)> OnTitle;
    std::function<void(bool loading, bool canBack, bool canForward)> OnLoading;
    std::function<void()> OnBrowserCreated;
    std::function<void()> OnBrowserClosed;
    std::function<void(const std::wstring& url)> OnPopup; // open as new tab
    std::function<void(const std::wstring& name, int percent, bool complete, bool canceled)> OnDownload;
    std::function<void(const std::string& action)> OnShortcut; // "newtab","closetab","focusbar","reload","find","nexttab","prevtab"
};

class BrowserClient : public CefClient,
    public CefLifeSpanHandler, public CefDisplayHandler, public CefLoadHandler,
    public CefDownloadHandler, public CefKeyboardHandler, public CefContextMenuHandler,
    public CefRequestHandler
{
public:
    explicit BrowserClient(BrowserCallbacks cb) : callbacks_(std::move(cb)) {}
    CefRefPtr<CefBrowser> Browser() const
    {
        std::lock_guard<std::mutex> lock(browserMutex_);
        return browser_;
    }

    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
    CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
    CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
    CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
    CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override { return this; }
    CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }

    // LifeSpan
    bool OnBeforePopup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int popup_id,
        const CefString& target_url, const CefString& target_frame_name,
        CefLifeSpanHandler::WindowOpenDisposition target_disposition, bool user_gesture,
        const CefPopupFeatures& popupFeatures, CefWindowInfo& windowInfo,
        CefRefPtr<CefClient>& client, CefBrowserSettings& settings,
        CefRefPtr<CefDictionaryValue>& extra_info, bool* no_javascript_access) override;
    void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
    bool DoClose(CefRefPtr<CefBrowser> browser) override;
    void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;
    // Display
    void OnAddressChange(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, const CefString& url) override;
    void OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString& title) override;
    // Load
    void OnLoadingStateChange(CefRefPtr<CefBrowser> browser, bool isLoading, bool canGoBack, bool canGoForward) override;
    void OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode errorCode, const CefString& errorText, const CefString& failedUrl) override;
    // Request
    bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
        CefRefPtr<CefRequest> request, bool user_gesture, bool is_redirect) override;
    void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status,
        int error_code, const CefString& error_string) override;
    // Download (CEF 131 signatures: OnBeforeDownload returns bool)
    bool CanDownload(CefRefPtr<CefBrowser> browser, const CefString& url, const CefString& request_method) override;
    bool OnBeforeDownload(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> download_item,
        const CefString& suggested_name, CefRefPtr<CefBeforeDownloadCallback> callback) override;
    void OnDownloadUpdated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> download_item,
        CefRefPtr<CefDownloadItemCallback> callback) override;
    // Keyboard
    bool OnKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event, CefEventHandle os_event) override;
    // Context menu: do nothing -> CEF default menu is used.
    void OnBeforeContextMenu(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
        CefRefPtr<CefContextMenuParams> params, CefRefPtr<CefMenuModel> model) override;

private:
    BrowserCallbacks callbacks_;
    mutable std::mutex browserMutex_;
    CefRefPtr<CefBrowser> browser_;
    IMPLEMENT_REFCOUNTING(BrowserClient);
    DISALLOW_COPY_AND_ASSIGN(BrowserClient);
};
