#include "vim_config.h"

#include <fstream>
#include <set>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace freeide::vim {
const std::vector<ActionInfo>& Actions() {
    static const std::vector<ActionInfo> actions = {
        {"left", "Move left", "h"}, {"down", "Move down", "j"},
        {"up", "Move up", "k"}, {"right", "Move right", "l"},
        {"line_start", "Line start", "0"}, {"first_nonblank", "First nonblank", "^"},
        {"line_end", "Line end", "$"}, {"word", "Next word", "w"},
        {"back_word", "Previous word", "b"}, {"end_word", "Word end", "e"},
        {"first_line", "First / numbered line", "gg"}, {"last_line", "Last / numbered line", "G"},
        {"insert", "Insert before", "i"}, {"append", "Insert after", "a"},
        {"insert_start", "Insert at first nonblank", "I"}, {"append_end", "Insert at line end", "A"},
        {"open_below", "Open line below", "o"}, {"open_above", "Open line above", "O"},
        {"delete_char", "Delete characters", "x"}, {"delete", "Delete operator (repeat for lines)", "d"},
        {"yank", "Yank operator (repeat for lines)", "y"}, {"paste", "Paste after", "p"},
        {"undo", "Undo", "u"}, {"redo", "Redo", "<C-r>"}, {"visual", "Character Visual mode", "v"}
    };
    return actions;
}
Config Config::Defaults() {
    Config result;
    for (const auto& action : Actions()) result.keys.emplace(action.id, action.key);
    return result;
}
std::string Config::Validate() const {
    if (keys.size() != Actions().size()) return "Every action must have exactly one binding.";
    std::set<std::string> used;
    for (const auto& action : Actions()) {
        const auto found = keys.find(action.id);
        if (found == keys.end()) return std::string("Missing action: ") + action.id;
        const auto& key = found->second;
        const bool single = key.size() == 1 && key[0] >= 33 && key[0] <= 126;
        const bool twice = key.size() == 2 && key[0] == key[1] && key[0] >= 33 && key[0] <= 126;
        if (!single && !twice && key != "<C-r>") return "Use one printable ASCII key, a repeated key (gg), or <C-r>.";
        if ((key[0] >= '1' && key[0] <= '9') || (key == "0" && std::string(action.id) != "line_start"))
            return "Digits 1–9 are reserved for counts; 0 is reserved for line start.";
        if (std::string(action.id) == "line_start" && key != "0") return "Line start must remain 0 (count grammar).";
        if ((std::string(action.id) == "delete" || std::string(action.id) == "yank") && !single)
            return "Delete and yank operators require a single printable key.";
        if (!used.insert(key).second) return "Duplicate binding: " + key;
    }
    for (const auto& a : used) for (const auto& b : used)
        if (a != b && b.starts_with(a)) return "Binding prefix conflict: " + a + " / " + b;
    // Operator doubling must not collide with an explicit sequence.
    for (const char* id : {"delete", "yank"}) {
        const auto& key = keys.at(id);
        if (used.contains(key + key)) return "Binding conflicts with doubled operator: " + key + key;
    }
    return {};
}
ConfigStore::ConfigStore(std::filesystem::path directory) : directory_(std::move(directory)) { Reload(); }
std::uint64_t ConfigStore::Subscribe(std::weak_ptr<void> owner, std::function<void()> changed) {
    const auto id = ++next_observer_; observers_.emplace(id, Observer{std::move(owner), std::move(changed)}); return id;
}
void ConfigStore::Unsubscribe(std::uint64_t id) { observers_.erase(id); }
void ConfigStore::Publish(Config config) {
    config_ = std::move(config); ++revision_;
    // Save/reload recursion is rejected while notifying, and callbacks can safely unsubscribe.
    notifying_ = true;
    const auto observers = observers_;
    for (const auto& [id, observer] : observers) {
        if (!observers_.contains(id)) continue;
        if (observer.owner.expired()) { observers_.erase(id); continue; }
        try { observer.changed(); } catch (...) { /* A live editor failure cannot undo a successful disk save. */ }
    }
    notifying_ = false;
}
bool ConfigStore::Reload() {
    if (notifying_) { error_ = "Cannot reload Vim configuration during change notification."; return false; }
    error_.clear();
    try {
        const auto file = directory_ / "vim.conf";
        if (!std::filesystem::exists(file)) { Publish(Config::Defaults()); return true; }
        std::ifstream input(file, std::ios::binary);
        if (!input) throw std::runtime_error("Cannot open Vim configuration.");
        Config parsed = Config::Defaults();
        std::string line;
        if (!std::getline(input, line) || line != "freeide-vim=1") throw std::runtime_error("Unsupported Vim configuration format.");
        std::set<std::string> seen;
        while (std::getline(input, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto split = line.find('=');
            if (split == std::string::npos) throw std::runtime_error("Malformed Vim configuration line.");
            const auto id = line.substr(0, split), value = line.substr(split + 1);
            if (!seen.insert(id).second) throw std::runtime_error("Repeated Vim configuration entry.");
            if (id == "enabled") {
                if (value != "0" && value != "1") throw std::runtime_error("Invalid enabled value.");
                parsed.enabled = value == "1";
            } else if (parsed.keys.contains(id)) parsed.keys[id] = value;
            else throw std::runtime_error("Unknown Vim action: " + id);
        }
        if (input.bad()) throw std::runtime_error("Cannot read Vim configuration.");
        if (auto error = parsed.Validate(); !error.empty()) throw std::runtime_error(error);
        Publish(std::move(parsed)); return true;
    } catch (const std::exception& error) { error_ = error.what(); return false; }
}
bool ConfigStore::Save(const Config& config) {
    if (notifying_) { error_ = "Cannot save Vim configuration during change notification."; return false; }
    error_ = config.Validate();
    if (!error_.empty()) return false;
    try {
        std::filesystem::create_directories(directory_);
        const auto target = directory_ / "vim.conf";
        const auto temporary = directory_ / "vim.conf.tmp";
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output) throw std::runtime_error("Cannot create temporary Vim configuration.");
            output << "freeide-vim=1\nenabled=" << (config.enabled ? '1' : '0') << '\n';
            for (const auto& [id, key] : config.keys) output << id << '=' << key << '\n';
            output.flush();
            if (!output) throw std::runtime_error("Cannot write Vim configuration.");
            output.close();
            if (!output) throw std::runtime_error("Cannot close Vim configuration.");
        }
#ifdef _WIN32
        if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Cannot atomically replace Vim configuration (Windows error " + std::to_string(GetLastError()) + ").");
#else
        std::filesystem::rename(temporary, target);
#endif
        Publish(config); return true;
    } catch (const std::exception& error) { error_ = error.what(); return false; }
}
std::shared_ptr<ConfigStore> SharedStore(const std::filesystem::path& directory) {
    static std::map<std::filesystem::path, std::weak_ptr<ConfigStore>> stores;
    const auto path = std::filesystem::absolute(directory).lexically_normal();
    if (auto store = stores[path].lock()) return store;
    auto store = std::make_shared<ConfigStore>(path); stores[path] = store; return store;
}
} // namespace freeide::vim
