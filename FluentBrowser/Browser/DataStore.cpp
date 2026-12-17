#include "pch.h"
#include "DataStore.h"
#include "CefHost.h"
#include <fstream>
#include <sstream>
using namespace winrt;
using namespace Windows::Data::Json;

std::wstring AppSettingsData::SearchUrlFor(const std::wstring& q) const
{
    // Percent-encode the UTF-8 bytes (encoding wchar code points directly
    // turned Japanese queries into %3042-style garbage).
    int n = WideCharToMultiByte(CP_UTF8, 0, q.data(), (int)q.size(), nullptr, 0, nullptr, nullptr);
    std::string utf8(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, q.data(), (int)q.size(), utf8.data(), n, nullptr, nullptr);
    std::wstring enc;
    for (unsigned char c : utf8)
    {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~')
            enc += (wchar_t)c;
        else if (c == ' ') enc += L"+";
        else { wchar_t buf[8]; swprintf_s(buf, L"%%%02X", (unsigned int)c); enc += buf; }
    }
    if (SearchEngine == L"Bing") return L"https://www.bing.com/search?q=" + enc;
    if (SearchEngine == L"DuckDuckGo") return L"https://duckduckgo.com/?q=" + enc;
    return L"https://www.google.com/search?q=" + enc;
}
std::wstring DataStore::FilePath() const
{
    return (std::filesystem::path(FluentBrowserCef::LocalAppDataDir()) / L"data.json").wstring();
}
static JsonArray EntriesToJson(const std::vector<EntryItem>& v)
{
    JsonArray arr;
    for (auto& e : v) { JsonObject o; o.SetNamedValue(L"title", JsonValue::CreateStringValue(e.Title)); o.SetNamedValue(L"url", JsonValue::CreateStringValue(e.Url)); arr.Append(o); }
    return arr;
}
static std::vector<EntryItem> EntriesFromJson(JsonObject const& root, wchar_t const* key)
{
    std::vector<EntryItem> out;
    auto v = root.GetNamedValue(key, nullptr);
    if (!v || v.ValueType() != JsonValueType::Array) return out;
    for (auto item : v.GetArray())
    {
        if (!item || item.ValueType() != JsonValueType::Object) continue; // hand-edited/corrupt entries
        auto o = item.GetObject();
        std::wstring url = std::wstring(o.GetNamedString(L"url", L""));
        if (url.empty()) continue;
        out.push_back({ std::wstring(o.GetNamedString(L"title", L"")), url });
    }
    return out;
}
void DataStore::Load()
{
    try { LoadImpl(); }
    catch (...) { /* corrupt data.json must never crash startup; defaults stay */ }
}
void DataStore::LoadImpl()
{
    std::ifstream in(FilePath(), std::ios::binary);
    if (!in) return;
    std::stringstream ss; ss << in.rdbuf();
    std::string bytes = ss.str();
    if (bytes.size() >= 3 && (unsigned char)bytes[0] == 0xEF && (unsigned char)bytes[1] == 0xBB && (unsigned char)bytes[2] == 0xBF)
        bytes.erase(0, 3); // UTF-8 BOM breaks TryParse
    JsonObject root;
    // Decode UTF-8 file bytes to a wide string for JsonObject::TryParse.
    int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    std::wstring wide(n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), wide.data(), n);
    if (JsonObject::TryParse(hstring(wide), root))
    {
        auto sv = root.GetNamedValue(L"settings", nullptr);
        if (sv && sv.ValueType() == JsonValueType::Object)
        {
            auto s = sv.GetObject();
            Settings.SearchEngine = s.GetNamedString(L"searchEngine", Settings.SearchEngine);
            Settings.Homepage = s.GetNamedString(L"homepage", Settings.Homepage);
            Settings.Theme = s.GetNamedString(L"theme", Settings.Theme);
        }
        if (Settings.Homepage.empty()) Settings.Homepage = L"https://www.google.com/";
        Bookmarks = EntriesFromJson(root, L"bookmarks");
        History = EntriesFromJson(root, L"history");
        if (History.size() > 500) History.resize(500);
    }
    else if (!bytes.empty())
    {
        // Preserve the corrupt file instead of silently overwriting it (and
        // losing all history/bookmarks) on the next Save.
        std::error_code ec;
        std::filesystem::rename(FilePath(), FilePath() + L".bak", ec);
    }
}
void DataStore::Save() const
{
    std::error_code ec; std::filesystem::create_directories(FluentBrowserCef::LocalAppDataDir(), ec);
    JsonObject root; JsonObject s;
    s.SetNamedValue(L"searchEngine", JsonValue::CreateStringValue(Settings.SearchEngine));
    s.SetNamedValue(L"homepage", JsonValue::CreateStringValue(Settings.Homepage));
    s.SetNamedValue(L"theme", JsonValue::CreateStringValue(Settings.Theme));
    root.SetNamedValue(L"settings", s);
    root.SetNamedValue(L"bookmarks", EntriesToJson(Bookmarks));
    root.SetNamedValue(L"history", EntriesToJson(History));
    std::wstring wide = root.Stringify().c_str();
    int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), (int)wide.size(), nullptr, 0, nullptr, nullptr);
    std::string bytes(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, wide.data(), (int)wide.size(), bytes.data(), n, nullptr, nullptr);
    // Atomic save: write temp file, then replace. A crash mid-write must not
    // truncate data.json.
    std::wstring tmp = FilePath() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << bytes;
        out.flush();
        if (!out) return;
    }
    MoveFileExW(tmp.c_str(), FilePath().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}
void DataStore::AddHistory(const std::wstring& title, const std::wstring& url)
{
    if (url.empty() || url.rfind(L"data:", 0) == 0) return;
    History.erase(std::remove_if(History.begin(), History.end(), [&](EntryItem& e){ return e.Url == url; }), History.end());
    History.insert(History.begin(), { title.empty() ? url : title, url });
    if (History.size() > 500) History.resize(500);
    Save();
}
bool DataStore::IsBookmarked(const std::wstring& url) const
{
    return std::any_of(Bookmarks.begin(), Bookmarks.end(), [&](EntryItem const& e){ return e.Url == url; });
}
bool DataStore::ToggleBookmark(const std::wstring& title, const std::wstring& url)
{
    if (IsBookmarked(url)) { Bookmarks.erase(std::remove_if(Bookmarks.begin(), Bookmarks.end(), [&](EntryItem& e){ return e.Url == url; }), Bookmarks.end()); Save(); return false; }
    Bookmarks.push_back({ title.empty() ? url : title, url }); Save(); return true;
}
