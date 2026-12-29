#include <windows.h>
#include <objbase.h>
#include <process.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include "browser.h"
#include "clients.h"
#include "json.h"
#include "launch.h"
#include "media.h"
#include "runtime.h"
#include "serverlist.h"
#include "version.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>

namespace saol {
namespace {

template<class Result>
struct Job {
    std::atomic_bool cancelled{false};
    std::shared_ptr<const Result> result;

    void publish(Result value)
    {
        std::atomic_store(&result, std::make_shared<const Result>(std::move(value)));
    }
};

template<class Task>
unsigned __stdcall runJob(void* data)
{
    std::unique_ptr<Task> context(static_cast<Task*>(data));
    context->second(*context->first);
    return 0;
}

template<class Result, class Work>
std::shared_ptr<Job<Result>> startJob(Work work)
{
    auto job = std::make_shared<Job<Result>>();
    using Task = std::pair<std::shared_ptr<Job<Result>>, Work>;
    auto* task = new Task(job, std::move(work));
    const auto thread = _beginthreadex(nullptr, 0, runJob<Task>, task, 0, nullptr);
    if (!thread) {
        delete task;
        throw std::runtime_error("Could not start a background task.");
    }
    CloseHandle(reinterpret_cast<HANDLE>(thread));
    return job;
}

template<class Result>
void cancelJob(std::shared_ptr<Job<Result>>& job)
{
    if (job) {
        job->cancelled.store(true);
        job.reset();
    }
}

std::string readable(std::string_view bytes)
{
    auto text = widen(bytes);
    if (text.empty() && !bytes.empty())
        text = widen(bytes, CP_ACP);
    for (auto& c : text) {
        if (c < 0x20 || c == 0x7f)
            c = L' ';
    }
    return utf8(text);
}

std::string quote(std::string_view text)
{
    std::string value(1, '"');
    for (unsigned char c : text) {
        if (c == '"' || c == '\\') {
            value += '\\';
            value += c;
        } else if (c < 32) {
            constexpr char hex[] = "0123456789abcdef";
            value += "\\u00";
            value += hex[c >> 4];
            value += hex[c & 15];
        } else {
            value += c;
        }
    }
    return value + '"';
}

std::string quote(std::wstring_view text) { return quote(utf8(text)); }
std::string boolean(bool value) { return value ? "true" : "false"; }

std::string object(std::initializer_list<std::pair<std::string_view, std::string>> fields)
{
    std::string result = "{";
    for (const auto& field : fields) {
        if (result.size() > 1)
            result += ',';
        result += quote(field.first) + ':' + field.second;
    }
    return result + '}';
}

template<class Range, class Convert>
std::string array(const Range& range, Convert convert)
{
    std::string result = "[";
    for (const auto& value : range) {
        if (result.size() > 1)
            result += ',';
        result += convert(value);
    }
    return result + ']';
}

const json::Value* member(const json::Value& value, std::string_view key)
{
    if (const auto* fields = std::get_if<json::Object>(&value)) {
        const auto entry = fields->find(key);
        if (entry != fields->end())
            return &entry->second;
    }
    return nullptr;
}

std::string_view field(const json::Value& value, std::string_view key)
{
    const auto* item = member(value, key);
    const auto* text = item ? std::get_if<std::string>(item) : nullptr;
    return text ? std::string_view(*text) : std::string_view();
}

std::optional<Version> versionFrom(std::string_view value)
{
    if (value == "R3")
        return Version::R3;
    if (value == "R5")
        return Version::R5;
    if (value == "DL")
        return Version::DL;
    return std::nullopt;
}

constexpr std::array<std::string_view, 3> themes{"dark", "light", "system"};
constexpr std::array<std::string_view, 3> pages{"favorites", "internet", "recent"};

bool validNickname(std::string_view value)
{
    constexpr std::string_view allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789[]()$@._=";
    return value.size() >= 3 && value.size() <= 24 && value.find_first_not_of(allowed) == std::string_view::npos;
}

std::string versionText(const Server& row, const Details* details)
{
    auto version = readable(reportedVersion(row, details));
    if (version.compare(0, 4, "omp ") == 0)
        version.replace(0, 4, "open.mp ");
    else if (row.openMp && version.compare(0, 7, "open.mp") != 0)
        version = version.empty() ? "open.mp" : "open.mp " + version;
    return version;
}

std::string rowJson(const Server& row)
{
    const auto info = row.info ? &*row.info : nullptr;
    return object({
        {"id", quote(row.address.str())},
        {"name", quote(info ? readable(info->name) : "")},
        {"mode", quote(info ? readable(info->mode) : "")},
        {"language", quote(info ? readable(info->language) : "")},
        {"players", info ? std::to_string(info->players) : "null"},
        {"capacity", info ? std::to_string(info->capacity) : "null"},
        {"ping", row.ping ? std::to_string(*row.ping) : "null"},
        {"password", boolean(info && info->password)},
        {"logo", boolean(row.extras && !row.extras->logo.empty())},
        {"version", quote(versionText(row, nullptr))},
        {"dl", boolean(isDLVersion(row.version))},
        {"openMp", boolean(row.openMp)},
        {"partner", boolean(row.partner)},
        {"verified", boolean(row.verified)}
    });
}

struct BrowseResult {
    std::vector<Server> rows;
    std::string status;
    bool done = false, error = false;
};

struct View {
    BrowseResult data;
    std::shared_ptr<Job<BrowseResult>> job;
    std::shared_ptr<const BrowseResult> last;
    bool visited = false;
};

struct Change {
    Version version;
    std::wstring folder;
    std::optional<Address> server;
    std::optional<Version> preferred;
};

struct Logo {
    std::string id, url;
};

struct LogoJob {
    Logo logo;
    std::shared_ptr<Job<std::string>> job;
};

struct ClientSetupUpdate {
    ClientProgress progress;
    bool done = false, error = false, cancelled = false;
};

class Launcher {
public:
    Launcher(HINSTANCE instance, std::wstring initialFolder)
        : instance_(instance), browser_(instance, [this](std::string message) { command(message); },
                                        [this](UINT event) { return windowEvent(event); })
    {
        settings_ = loadSettings();
        if (!initialFolder.empty())
            settings_.gtaFolder = std::move(initialFolder);
    }
    ~Launcher();
    int run(int show);

private:
    HINSTANCE instance_;
    Browser browser_;
    Settings settings_;
    std::array<View, 3> views_;
    int page_ = 0;
    bool ready_ = false, light_ = false, joinPending_ = false;
    std::optional<Address> selected_, playing_;
    std::shared_ptr<Job<Details>> detailJob_;
    std::shared_ptr<const Details> details_;
    std::shared_ptr<Job<std::wstring>> statusJob_, switchJob_, playJob_;
    std::optional<Change> change_;
    std::shared_ptr<Job<ClientSetupUpdate>> clientJob_;
    std::shared_ptr<const ClientSetupUpdate> lastClientUpdate_;
    std::wstring clientStatus_, elevationFolder_;
    std::shared_ptr<Job<std::string>> bannerJob_;
    std::string bannerUrl_, bannerFallback_;
    std::optional<Address> bannerOwner_;
    std::vector<LogoJob> logoJobs_;
    std::deque<Logo> logoQueue_;
    std::deque<std::string> logoOrder_;
    std::map<std::string, std::shared_ptr<const std::string>, std::less<>> logos_;

    bool busy() const { return switchJob_ || playJob_ || clientJob_; }
    void send(std::string_view type, std::string payload) const;
    void settings(bool inputs = false) const;
    void notify(std::string_view message, bool error = false, bool join = false) const;
    bool windowEvent(UINT event);
    void updateTheme();
    const Server* server(Address address) const;
    void browse(int page);
    void sendList(int page) const;
    void select(std::optional<Address> address);
    void sendDetails() const;
    void updateBanner();
    void loadLogos(const json::Value& message);
    void poll();
    void refreshStatus(std::wstring folder);
    void add(Address address);
    void favorite();
    void folderPicker() const;
    void restartElevated();
    void actionError(const std::wstring& message, const std::wstring& folder, bool join);
    void switchVersion(std::optional<Address> address, std::optional<Version> preferred, std::wstring folder);
    void prepareJoin();
    void sendClients(bool open, std::optional<Version> requested = {}) const;
    void startClientSetup(std::optional<Version> version, std::wstring folder);
    void pollClientSetup();
    void play(std::string_view nickname, std::string_view password);
    void command(std::string_view input);
};

Launcher::~Launcher()
{
    for (auto& view : views_)
        cancelJob(view.job);
    cancelJob(detailJob_);
    cancelJob(statusJob_);
    cancelJob(clientJob_);
    cancelJob(bannerJob_);
    for (auto& logo : logoJobs_)
        cancelJob(logo.job);
}

int Launcher::run(int show)
{
    const auto root = appFolder();
    const auto fixed = fixedRuntime(root, true);
    const auto profile = (root / (fixed.empty() ? L"webview" : L"webview-109-profile")).wstring();
    light_ = settings_.theme == Theme::Light || (settings_.theme == Theme::System && windowsUsesLightTheme());
    browser_.setLight(light_);
    if (!browser_.open(show, profile, fixed.wstring(), widen(resource(instance_, 2))))
        return 1;
    SetTimer(browser_.window(), 1, 110, nullptr);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

void Launcher::send(std::string_view type, std::string payload) const
{
    if (ready_)
        browser_.publish(object({{"type", quote(type)}, {"value", std::move(payload)}}));
}

void Launcher::settings(bool inputs) const
{
    send("settings", object({
        {"version", quote(COREMP_VERSION)},
        {"nickname", inputs ? quote(settings_.nickname) : "null"},
        {"folder", inputs ? quote(settings_.gtaFolder) : "null"},
        {"manifestUrl", inputs ? quote(settings_.manifestUrl) : "null"},
        {"theme", quote(themes[static_cast<size_t>(settings_.theme)])},
        {"light", boolean(light_)},
        {"defaultVersion", quote(versionId(settings_.version))},
        {"splashBranding", boolean(settings_.splashBranding)},
        {"chatEnabled", boolean(settings_.chat.enabled)},
        {"chatTimestamps", boolean(settings_.chat.timestamps)},
        {"chatTypingBackground", boolean(settings_.chat.backgroundWhileTyping)},
        {"draggable", boolean(browser_.draggable())}
    }));
}

void Launcher::notify(std::string_view message, bool error, bool join) const
{
    send("notice", object({{"message", quote(message)}, {"error", boolean(error)}, {"join", boolean(join)}}));
}

bool Launcher::windowEvent(UINT event)
{
    try {
        if (event == WM_CLOSE && busy()) {
            notify("Wait for client setup or the game launch to finish before closing Core Multiplayer.", true);
            return true;
        }
        if (event == WM_TIMER && ready_)
            poll();
        if (event == WM_THEMECHANGED || event == WM_SETTINGCHANGE)
            updateTheme();
    } catch (const std::exception& error) {
        notify(readable(error.what()), true);
    }
    return false;
}

void Launcher::updateTheme()
{
    const bool next = settings_.theme == Theme::Light || (settings_.theme == Theme::System && windowsUsesLightTheme());
    if (next != light_) {
        light_ = next;
        browser_.setLight(light_);
        settings();
        updateBanner();
    }
}

const Server* Launcher::server(Address address) const
{
    const auto& rows = views_[page_].data.rows;
    const auto found = std::find_if(rows.begin(), rows.end(), [&](const Server& row) { return row.address == address; });
    return found == rows.end() ? nullptr : &*found;
}

void Launcher::browse(int page)
{
    auto& view = views_[page];
    cancelJob(view.job);
    view.last.reset();
    view.visited = true;
    const bool internet = page == 1;
    std::vector<Server> initial;
    if (internet) {
        initial = view.data.rows;
    } else {
        for (auto address : page == 0 ? settings_.favorites : settings_.recent)
            initial.push_back({address, {}, {}});
    }
    view.data = {initial, internet ? "Loading the open.mp server list…" : "Querying servers…"};
    view.job = startJob<BrowseResult>([internet, rows = std::move(initial)](Job<BrowseResult>& job) mutable {
        bool downloaded = !internet;
        try {
            if (internet) {
                rows = downloadServerList(job.cancelled);
                downloaded = true;
            }
            if (job.cancelled.load())
                return;
            for (auto& row : rows)
                row.ping.reset();
            const auto size = std::to_string(rows.size());
            if (!rows.empty())
                job.publish({rows, "Querying " + size + " servers…"});
            queryServers(rows, job.cancelled, [&](size_t, size_t end) {
                if (end < rows.size())
                    job.publish({rows, "Queried " + std::to_string(end) + " of " + size + " servers…"});
            });
            if (!job.cancelled.load()) {
                const auto replied = std::count_if(rows.begin(), rows.end(), [](const Server& row) {
                    return row.ping.has_value();
                });
                job.publish({std::move(rows), size + " servers · " + std::to_string(replied) + " ping replies", true});
            }
        } catch (const std::exception& error) {
            if (!job.cancelled.load()) {
                const auto prefix = downloaded ? "Server queries failed. " : "Could not load the open.mp list. ";
                job.publish({std::move(rows), prefix + readable(error.what()), true, true});
            }
        }
    });
    sendList(page);
}

void Launcher::sendList(int page) const
{
    const auto& data = views_[page].data;
    send("list", object({
        {"page", quote(pages[page])}, {"status", quote(data.status)},
        {"loading", boolean(!data.done)}, {"error", boolean(data.error)},
        {"rows", array(data.rows, rowJson)}
    }));
}

void Launcher::select(std::optional<Address> address)
{
    if (address && !server(*address))
        address.reset();
    if (selected_ == address)
        return;
    selected_ = address;
    joinPending_ = false;
    details_.reset();
    cancelJob(detailJob_);
    if (address) {
        detailJob_ = startJob<Details>([address = *address](Job<Details>& job) {
            try {
                job.publish(queryDetails(address, job.cancelled));
            } catch (const std::exception&) {
                job.publish({});
            }
        });
    }
    sendDetails();
    updateBanner();
}

void Launcher::sendDetails() const
{
    const auto row = selected_ ? server(*selected_) : nullptr;
    if (!row) {
        send("detail", "null");
        return;
    }
    const auto saved = loadServerSettings(row->address);
    const bool dl = isDLVersion(reportedVersion(*row, details_.get()));
    const auto extra = details_ && details_->extras ? &*details_->extras : row->extras ? &*row->extras : nullptr;
    std::wstring website;
    if (details_ && details_->rules) {
        for (const auto& rule : *details_->rules) {
            if (rule.first == "weburl")
                website = serverLink(rule.second);
        }
    }
    const auto player = [](const Player& p) {
        return object({{"name", quote(readable(p.name))}, {"score", std::to_string(p.score)}});
    };
    const auto rule = [](const Rule& r) {
        return object({{"name", quote(readable(r.first))}, {"value", quote(readable(r.second))}});
    };
    send("detail", object({
        {"id", quote(row->address.str())},
        {"server", rowJson(*row)},
        {"favorite", boolean(std::find(settings_.favorites.begin(), settings_.favorites.end(), row->address) != settings_.favorites.end())},
        {"version", quote(versionText(*row, details_.get()))},
        {"client", dl || saved.version ? quote(versionId(serverVersion(dl, saved.version, settings_.version))) : "null"},
        {"dl", boolean(dl)},
        {"website", quote(website)},
        {"discord", quote(extra ? serverLink(extra->discord, true) : L"")},
        {"loading", boolean(detailJob_ != nullptr)},
        {"players", details_ && details_->players ? array(*details_->players, player) : "null"},
        {"rules", details_ && details_->rules ? array(*details_->rules, rule) : "null"}
    }));
}

void Launcher::updateBanner()
{
    const auto row = selected_ ? server(*selected_) : nullptr;
    const auto extra = details_ && details_->extras ? &*details_->extras : row && row->extras ? &*row->extras : nullptr;
    auto primary = extra ? (light_ ? extra->lightBanner : extra->darkBanner) : "";
    auto fallback = extra ? (light_ ? extra->darkBanner : extra->lightBanner) : "";
    if (primary.empty())
        primary.swap(fallback);
    if (primary == fallback)
        fallback.clear();
    if (selected_ == bannerOwner_ && primary == bannerUrl_ && fallback == bannerFallback_)
        return;
    bannerOwner_ = selected_;
    bannerUrl_ = primary;
    bannerFallback_ = fallback;
    cancelJob(bannerJob_);
    send("banner", quote(""));
    if (!primary.empty()) {
        bannerJob_ = startJob<std::string>([primary, fallback](Job<std::string>& job) {
            try {
                auto image = loadImage(primary, true, job.cancelled);
                if (image.empty() && !fallback.empty() && !job.cancelled.load())
                    image = loadImage(fallback, true, job.cancelled);
                job.publish(dataUrl(image, "image/png"));
            } catch (const std::exception&) {
                job.publish({});
            }
        });
    }
}

void Launcher::loadLogos(const json::Value& message)
{
    const auto item = member(message, "ids");
    const auto ids = item ? std::get_if<json::Array>(item) : nullptr;
    if (!ids || ids->size() > 40)
        return;
    for (const auto& id : *ids) {
        const auto text = std::get_if<std::string>(&id);
        const auto address = text ? parseAddress(*text) : std::nullopt;
        const auto row = address ? server(*address) : nullptr;
        if (!row || !row->extras || row->extras->logo.empty()) {
            if (text)
                send("logo", object({{"id", quote(*text)}, {"image", quote("")}}));
            continue;
        }
        const auto& url = row->extras->logo;
        if (const auto cached = logos_.find(url); cached != logos_.end()) {
            send("logo", object({{"id", quote(*text)}, {"image", quote(*cached->second)}}));
        } else if (logoQueue_.size() < 120) {
            logoQueue_.push_back({*text, url});
        } else {
            send("logo", object({{"id", quote(*text)}, {"image", quote("")}}));
        }
    }
}

void Launcher::poll()
{
    pollClientSetup();
    for (int i = 0; i < static_cast<int>(views_.size()); ++i) {
        auto& view = views_[i];
        if (!view.job)
            continue;
        const auto result = std::atomic_load(&view.job->result);
        if (!result || result == view.last)
            continue;
        view.last = result;
        view.data = *result;
        sendList(i);
        if (result->done)
            cancelJob(view.job);
        if (page_ == i && selected_) {
            if (!server(*selected_))
                select(std::nullopt);
            else {
                sendDetails();
                updateBanner();
            }
        }
    }
    if (detailJob_) {
        if (const auto data = std::atomic_load(&detailJob_->result)) {
            details_ = data;
            detailJob_.reset();
            sendDetails();
            updateBanner();
            if (std::exchange(joinPending_, false))
                prepareJoin();
        }
    }
    if (bannerJob_) {
        if (const auto image = std::atomic_load(&bannerJob_->result)) {
            send("banner", quote(*image));
            bannerJob_.reset();
        }
    }
    for (auto it = logoJobs_.begin(); it != logoJobs_.end();) {
        const auto image = std::atomic_load(&it->job->result);
        if (!image) {
            ++it;
            continue;
        }
        logos_[it->logo.url] = image;
        logoOrder_.push_back(it->logo.url);
        if (logoOrder_.size() > 160) {
            logos_.erase(logoOrder_.front());
            logoOrder_.pop_front();
        }
        send("logo", object({{"id", quote(it->logo.id)}, {"image", quote(*image)}}));
        it = logoJobs_.erase(it);
    }
    size_t remaining = logoQueue_.size();
    while (!logoQueue_.empty() && remaining-- && logoJobs_.size() < 3) {
        auto logo = std::move(logoQueue_.front());
        logoQueue_.pop_front();
        if (const auto cached = logos_.find(logo.url); cached != logos_.end()) {
            send("logo", object({{"id", quote(logo.id)}, {"image", quote(*cached->second)}}));
        } else if (std::any_of(logoJobs_.begin(), logoJobs_.end(), [&](const LogoJob& job) { return job.logo.url == logo.url; })) {
            logoQueue_.push_back(std::move(logo));
        } else {
            auto job = startJob<std::string>([url = logo.url](Job<std::string>& work) {
                try {
                    work.publish(dataUrl(loadImage(url, false, work.cancelled), "image/png"));
                } catch (const std::exception&) {
                    work.publish({});
                }
            });
            logoJobs_.push_back({std::move(logo), std::move(job)});
        }
    }
    if (statusJob_) {
        if (const auto status = std::atomic_load(&statusJob_->result)) {
            clientStatus_ = *status;
            send("clientStatus", quote(clientStatus_));
            statusJob_.reset();
        }
    }
    if (switchJob_) {
        if (const auto error = std::atomic_load(&switchJob_->result)) {
            const auto change = std::move(*change_);
            change_.reset();
            switchJob_.reset();
            send("busy", boolean(false));
            refreshStatus(change.folder);
            if (error->empty()) {
                bool saved = true;
                if (change.server) {
                    auto settings = loadServerSettings(*change.server);
                    settings.version = change.preferred;
                    saved = saveServerSettings(*change.server, settings);
                } else {
                    auto settings = settings_;
                    settings.gtaFolder = change.folder;
                    settings.version = change.version;
                    saved = saveSettings(settings);
                    if (saved)
                        settings_ = std::move(settings);
                }
                notify("Switched to " + utf8(versionLabel(change.version)) +
                       (saved ? "" : ". Could not save the new preference."), !saved);
            } else {
                actionError(*error, change.folder, change.server.has_value());
            }
            settings();
            sendDetails();
        }
    }
    if (playJob_) {
        if (const auto error = std::atomic_load(&playJob_->result)) {
            const auto address = *playing_;
            playing_.reset();
            playJob_.reset();
            send("busy", boolean(false));
            refreshStatus(settings_.gtaFolder);
            if (!error->empty()) {
                actionError(*error, settings_.gtaFolder, true);
                return;
            }
            send("joined", quote(address.str()));
            auto& recent = settings_.recent;
            recent.erase(std::remove(recent.begin(), recent.end(), address), recent.end());
            recent.insert(recent.begin(), address);
            if (recent.size() > 40)
                recent.resize(40);
            if (!saveRecent(recent))
                notify("GTA started, but the recent server could not be saved.", true);
            if (views_[2].visited)
                browse(2);
        }
    }
}

void Launcher::refreshStatus(std::wstring folder)
{
    cancelJob(statusJob_);
    send("clientStatus", quote("Checking samp.dll in GTA folder…"));
    statusJob_ = startJob<std::wstring>([folder = std::move(folder)](Job<std::wstring>& job) {
        try {
            job.publish(clientStatus(folder));
        } catch (const std::exception&) {
            job.publish(L"samp.dll in GTA folder: unavailable");
        }
    });
}

void Launcher::add(Address address)
{
    auto favorites = settings_.favorites;
    if (std::find(favorites.begin(), favorites.end(), address) == favorites.end()) {
        favorites.push_back(address);
        if (!saveFavorites(favorites)) {
            notify("Could not save the favorite.", true);
            return;
        }
        settings_.favorites = std::move(favorites);
    }
    page_ = 0;
    browse(0);
    send("added", quote(address.str()));
    select(address);
}

void Launcher::favorite()
{
    if (!selected_)
        return;
    auto favorites = settings_.favorites;
    const auto found = std::find(favorites.begin(), favorites.end(), *selected_);
    if (found == favorites.end())
        favorites.push_back(*selected_);
    else
        favorites.erase(found);
    if (!saveFavorites(favorites)) {
        notify("Could not update the favorites list.", true);
        return;
    }
    settings_.favorites = std::move(favorites);
    sendDetails();
    if (views_[0].visited)
        browse(0);
}

void Launcher::folderPicker() const
{
    IFileOpenDialog* raw = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw)))) {
        notify("Could not open the folder picker. Enter the GTA folder directly.", true);
        return;
    }
    const auto release = [](IUnknown* object) { object->Release(); };
    const std::unique_ptr<IFileOpenDialog, decltype(release)> picker(raw, release);
    picker->SetTitle(L"Choose the GTA San Andreas folder");
    FILEOPENDIALOGOPTIONS options{};
    if (SUCCEEDED(picker->GetOptions(&options)))
        picker->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    IShellItem* current = nullptr;
    if (!settings_.gtaFolder.empty() &&
        SUCCEEDED(SHCreateItemFromParsingName(settings_.gtaFolder.c_str(), nullptr, IID_PPV_ARGS(&current)))) {
        picker->SetFolder(current);
        current->Release();
    }
    if (SUCCEEDED(picker->Show(browser_.window()))) {
        IShellItem* result = nullptr;
        if (SUCCEEDED(picker->GetResult(&result))) {
            const std::unique_ptr<IShellItem, decltype(release)> folder(result, release);
            PWSTR path = nullptr;
            if (SUCCEEDED(folder->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> text(path, CoTaskMemFree);
                send("folder", quote(text.get()));
            }
        }
    }
}

void Launcher::restartElevated()
{
    std::wstring exe(32768, L'\0');
    const auto size = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!size || size >= exe.size()) {
        notify("Could not find Core Multiplayer to restart it.", true);
        return;
    }
    exe.resize(size);
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_FLAG_NO_UI;
    request.hwnd = browser_.window();
    request.lpVerb = L"runas";
    request.lpFile = exe.c_str();
    std::wstring parameters;
    if (!elevationFolder_.empty() && elevationFolder_.find(L'"') == std::wstring::npos) {
        parameters = L"--gta-folder \"" + elevationFolder_ + L"\\.\"";
        request.lpParameters = parameters.c_str();
    }
    request.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&request))
        browser_.windowCommand("close");
    else if (GetLastError() != ERROR_CANCELLED)
        notify("Could not restart Core Multiplayer as administrator.", true);
}

void Launcher::actionError(const std::wstring& message, const std::wstring& folder, bool join)
{
    notify(utf8(message), true, join);
    if (message == gtaWriteAccess && !IsUserAnAdmin()) {
        elevationFolder_ = folder;
        send("elevate", quote(message));
    }
}

void Launcher::switchVersion(std::optional<Address> address, std::optional<Version> preferred, std::wstring folder)
{
    if (busy() || (address && selected_ != address) || (!address && !preferred))
        return;
    const auto row = address ? server(*address) : nullptr;
    if (row && isDLVersion(reportedVersion(*row, details_.get())))
        return;
    const auto version = preferred.value_or(settings_.version);
    if (!clientInstalled(version)) {
        sendClients(true, version);
        return;
    }
    cancelJob(statusJob_);
    auto job = startJob<std::wstring>([version, folder](Job<std::wstring>& work) {
        try {
            work.publish(switchGameClient(version, folder));
        } catch (const std::exception& error) {
            work.publish(L"Could not switch clients. " + widen(readable(error.what())));
        }
    });
    change_ = Change{version, std::move(folder), address, preferred};
    switchJob_ = std::move(job);
    send("busy", boolean(true));
    send("clientStatus", quote(L"Switching samp.dll to " + std::wstring(versionLabel(version)) + L"…"));
    notify("Switching to " + utf8(versionLabel(version)) + "…");
}

void Launcher::prepareJoin()
{
    const auto row = selected_ ? server(*selected_) : nullptr;
    if (!row || busy())
        return;
    if (detailJob_) {
        joinPending_ = true;
        return;
    }
    const auto saved = loadServerSettings(row->address);
    const bool dl = isDLVersion(reportedVersion(*row, details_.get()));
    const auto version = serverVersion(dl, saved.version, settings_.version);
    if (!clientInstalled(version)) {
        sendClients(true, version);
        return;
    }
    const bool locked = row->info ? row->info->password : !saved.password.empty();
    send("join", object({
        {"id", quote(row->address.str())},
        {"name", quote(row->info && !row->info->name.empty() ? readable(row->info->name) : row->address.str())},
        {"nickname", quote(settings_.nickname)},
        {"locked", boolean(locked)}, {"password", quote(locked ? saved.password : L"")},
        {"client", quote(versionId(version))}, {"dl", boolean(dl)}
    }));
}

void Launcher::play(std::string_view nickname, std::string_view password)
{
    const auto row = selected_ ? server(*selected_) : nullptr;
    if (!row || busy() || detailJob_)
        return;
    auto saved = loadServerSettings(row->address);
    const bool dl = isDLVersion(reportedVersion(*row, details_.get()));
    const auto version = serverVersion(dl, saved.version, settings_.version);
    if (!clientInstalled(version)) {
        sendClients(true, version);
        return;
    }
    if (!validNickname(nickname)) {
        notify("Use 3–24 characters: letters, numbers or []()$@._=.", true, true);
        return;
    }
    const bool locked = row->info ? row->info->password : !saved.password.empty();
    if (locked && password.empty()) {
        notify("Enter the server password.", true, true);
        return;
    }
    if (password.size() > 1020 || password.find('\0') != std::string_view::npos) {
        notify("The server password is too long or contains an invalid character.", true, true);
        return;
    }
    const auto secret = locked ? widen(password) : L"";
    const auto selected = row->address;
    const auto name = widen(nickname);
    auto job = startJob<std::wstring>([selected, version, folder = settings_.gtaFolder, name, secret](Job<std::wstring>& work) {
        try {
            work.publish(launchGame(selected, version, folder, name, secret));
        } catch (const std::exception& error) {
            work.publish(L"Could not start GTA. " + widen(readable(error.what())));
        }
    });
    settings_.nickname = name;
    if (!saveSettings(settings_))
        notify("Could not save your nickname.", true);
    if (locked && secret != saved.password) {
        saved.password = secret;
        if (!saveServerSettings(selected, saved))
            notify("Could not save the server password.", true);
    }
    playJob_ = std::move(job);
    playing_ = selected;
    send("nickname", quote(name));
    send("busy", boolean(true));
}

void Launcher::sendClients(bool open, std::optional<Version> requested) const
{
    send("clients", object({
        {"open", boolean(open)},
        {"requested", requested ? quote(versionId(*requested)) : "null"},
        {"folder", quote(settings_.gtaFolder)},
        {"r3", boolean(clientInstalled(Version::R3))},
        {"r5", boolean(clientInstalled(Version::R5))},
        {"dl", boolean(clientInstalled(Version::DL))},
        {"download", boolean(!settings_.manifestUrl.empty() && validManifestUrl(settings_.manifestUrl))}
    }));
}

void Launcher::startClientSetup(std::optional<Version> version, std::wstring folder)
{
    if (busy())
        return;
    clientJob_ = startJob<ClientSetupUpdate>([version, folder = std::move(folder), url = settings_.manifestUrl]
                                           (Job<ClientSetupUpdate>& job) {
        ClientProgress last;
        const auto update = [&](ClientProgress progress) {
            if (progress.percent != last.percent || progress.message != last.message) {
                last = std::move(progress);
                job.publish({last});
            }
        };
        try {
            const auto error = version ? downloadClient(*version, url, job.cancelled, update) : importClient(folder, update);
            const bool cancelled = version && job.cancelled.load();
            const auto message = !error.empty() ? error : cancelled ? L"Download paused. Select Download to resume."
                                                                 : L"Client installed.";
            job.publish({{message, error.empty() && !cancelled ? 100u : last.percent}, true, !error.empty(), cancelled});
        } catch (const std::exception& error) {
            const bool cancelled = version && job.cancelled.load();
            job.publish({{cancelled ? L"Download paused. Select Download to resume." : widen(readable(error.what())),
                          last.percent}, true, !cancelled, cancelled});
        }
    });
    send("busy", boolean(true));
    send("clientSetup", object({
        {"message", quote(version ? L"Preparing the client download…" : L"Checking your SA-MP installation…")},
        {"percent", "0"}, {"done", boolean(false)}, {"error", boolean(false)}, {"cancel", boolean(version.has_value())}
    }));
}

void Launcher::pollClientSetup()
{
    if (!clientJob_)
        return;
    auto update = std::atomic_load(&clientJob_->result);
    if (!update || update == lastClientUpdate_)
        return;
    lastClientUpdate_ = update;
    send("clientSetup", object({
        {"message", quote(update->progress.message)}, {"percent", std::to_string(update->progress.percent)},
        {"done", boolean(update->done)}, {"error", boolean(update->error)}, {"cancel", "null"}
    }));
    if (!update->done)
        return;
    clientJob_.reset();
    lastClientUpdate_.reset();
    sendClients(false);
    send("busy", boolean(false));
    if (!update->error && !update->cancelled)
        refreshStatus(settings_.gtaFolder);
}

void Launcher::command(std::string_view input)
{
    try {
        const auto message = json::Parser(input).parse();
        const auto action = field(message, "action");
        const auto value = field(message, "value");
        if (action == "ready" && !ready_) {
            ready_ = true;
            settings(true);
            browse(0);
            refreshStatus(settings_.gtaFolder);
            sendClients(!clientInstalled(Version::R3) && !clientInstalled(Version::R5));
        } else if (action == "window") {
            browser_.windowCommand(value);
        } else if (action == "page") {
            const auto it = std::find(pages.begin(), pages.end(), value);
            if (it == pages.end())
                return;
            select(std::nullopt);
            page_ = static_cast<int>(it - pages.begin());
            if (views_[page_].visited)
                sendList(page_);
            else
                browse(page_);
        } else if (action == "select") {
            select(parseAddress(value));
        } else if (action == "refresh") {
            const auto address = selected_;
            select(std::nullopt);
            browse(page_);
            select(address);
        } else if (action == "add") {
            if (const auto address = parseAddress(value))
                add(*address);
            else
                send("addError", quote("Enter an IPv4 address and port, such as 192.168.1.10:7777."));
        } else if (action == "logos") {
            loadLogos(message);
        } else if (action == "theme") {
            const auto it = std::find(themes.begin(), themes.end(), value);
            if (it != themes.end()) {
                settings_.theme = static_cast<Theme>(it - themes.begin());
                updateTheme();
                settings();
                if (!saveTheme(settings_.theme))
                    notify("Could not save the theme preference.", true);
            }
        } else if (action == "splashBranding" && (value == "on" || value == "off")) {
            const bool enabled = value == "on";
            if (saveSplashBranding(enabled))
                settings_.splashBranding = enabled;
            else
                notify("Could not save the splash preference.", true);
            settings();
        } else if ((value == "on" || value == "off") &&
                   (action == "chatEnabled" || action == "chatTimestamps" || action == "chatTypingBackground")) {
            auto chat = settings_.chat;
            const bool enabled = value == "on";
            if (action == "chatEnabled")
                chat.enabled = enabled;
            else if (action == "chatTimestamps")
                chat.timestamps = enabled;
            else
                chat.backgroundWhileTyping = enabled;
            if (saveChatSettings(chat))
                settings_.chat = chat;
            else
                notify("Could not save the chat preferences.", true);
            settings();
        } else if (action == "browseFolder" && !busy()) {
            folderPicker();
        } else if (action == "folderStatus" && !busy()) {
            if (value.find('\0') == std::string_view::npos && value.size() <= 32767)
                refreshStatus(widen(value));
        } else if (action == "save" && !busy()) {
            const auto nickname = field(message, "nickname");
            const auto folder = field(message, "folder");
            if (!validNickname(nickname)) {
                notify("Use 3–24 characters: letters, numbers or []()$@._=.", true);
                return;
            }
            if (folder.find('\0') != std::string_view::npos || folder.size() > 32767)
                return;
            auto updated = settings_;
            updated.nickname = widen(nickname);
            updated.gtaFolder = widen(folder);
            if (saveSettings(updated)) {
                settings_ = std::move(updated);
                settings(true);
                refreshStatus(settings_.gtaFolder);
                notify("Settings saved.");
            } else {
                notify("Could not save the launcher settings.", true);
            }
        } else if (action == "showClients") {
            sendClients(true);
        } else if (action == "importClient") {
            if (value.size() <= 32767 && value.find('\0') == std::string_view::npos)
                startClientSetup(std::nullopt, value.empty() ? settings_.gtaFolder : widen(value));
        } else if (action == "downloadClient") {
            if (const auto version = versionFrom(value))
                startClientSetup(version, {});
        } else if (action == "pauseClient" && clientJob_) {
            clientJob_->cancelled.store(true);
        } else if (action == "saveManifest" && !busy()) {
            const auto url = widen(value);
            if ((!value.empty() && url.empty()) || !validManifestUrl(url)) {
                notify("Enter an HTTPS client manifest URL.", true);
            } else if (saveManifestUrl(url)) {
                settings_.manifestUrl = url;
                sendClients(false);
                notify("Client manifest URL saved.");
            } else {
                notify("Could not save the client manifest URL.", true);
            }
        } else if (action == "defaultVersion") {
            const auto folder = field(message, "folder");
            if (folder.find('\0') == std::string_view::npos && folder.size() <= 32767)
                switchVersion(std::nullopt, versionFrom(value), widen(folder));
        } else if (action == "elevate" && !busy() && !IsUserAnAdmin()) {
            restartElevated();
        } else if (selected_ && field(message, "id") == selected_->str()) {
            if (action == "favorite")
                favorite();
            else if (action == "prepareJoin")
                prepareJoin();
            else if (action == "join")
                play(field(message, "nickname"), field(message, "password"));
            else if (action == "serverVersion" && (value == "default" || versionFrom(value)))
                switchVersion(selected_, versionFrom(value), settings_.gtaFolder);
            else if (action == "website" || action == "discord") {
                const auto row = server(*selected_);
                std::wstring link;
                if (action == "website" && details_ && details_->rules) {
                    for (const auto& rule : *details_->rules) {
                        if (rule.first == "weburl")
                            link = serverLink(rule.second);
                    }
                } else if (action == "discord") {
                    const auto extras = details_ && details_->extras ? &*details_->extras :
                                        row && row->extras ? &*row->extras : nullptr;
                    if (extras)
                        link = serverLink(extras->discord, true);
                }
                if (!link.empty() && reinterpret_cast<INT_PTR>(ShellExecuteW(browser_.window(), L"open", link.c_str(),
                                              nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                    notify("Could not open the link in your browser.", true);
            }
        }
    } catch (const std::exception& error) {
        notify(readable(error.what()), true);
    }
}

std::optional<int> setupCommand(std::wstring& initialFolder)
{
    int count = 0;
    std::unique_ptr<wchar_t*, decltype(&LocalFree)> args(CommandLineToArgvW(GetCommandLineW(), &count), LocalFree);
    if (!args || count < 2)
        return std::nullopt;
    const auto argv = args.get();
    const std::wstring_view command = argv[1];
    if (command == L"--prepare-webview" && count == 2) {
        try {
            fixedRuntime(appFolder(), false);
            return 0;
        } catch (const std::exception& error) {
            MessageBoxW(nullptr, widen(readable(error.what())).c_str(), L"Core Multiplayer Setup", MB_OK | MB_ICONERROR);
            return 2;
        }
    }
    try {
        if (command == L"--remove-client" && count == 3) {
            const auto error = removeInstalledClient(argv[2]);
            return error.empty() ? 0 : error == gtaWriteAccess ? 3 : 2;
        }
        if (command == L"--gta-folder" && count == 3) {
            initialFolder = argv[2];
            if (initialFolder.size() >= 2 && initialFolder.compare(initialFolder.size() - 2, 2, L"\\.") == 0)
                initialFolder.resize(initialFolder.size() - 2);
        }
    } catch (const std::exception&) {
        return 2;
    }
    return std::nullopt;
}

}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    std::wstring initialFolder;
    if (const auto result = saol::setupCommand(initialFolder))
        return *result;
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(com))
        return 1;
    int result = 1;
    try {
        saol::Launcher launcher(instance, std::move(initialFolder));
        result = launcher.run(show);
    } catch (const std::exception& error) {
        MessageBoxW(nullptr, saol::widen(error.what()).c_str(), L"Core Multiplayer", MB_OK | MB_ICONERROR);
    }
    CoUninitialize();
    return result;
}
