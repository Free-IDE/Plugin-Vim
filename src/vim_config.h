#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace freeide::vim {
struct ActionInfo { const char* id; const char* label; const char* key; };
const std::vector<ActionInfo>& Actions();
struct Config {
    bool enabled = true;
    std::map<std::string, std::string> keys;
    static Config Defaults();
    std::string Validate() const;
    bool operator==(const Config&) const = default;
};

// UI-thread-owned, shared by settings pages and all editors in one activation.
class ConfigStore {
public:
    explicit ConfigStore(std::filesystem::path directory);
    const Config& Current() const { return config_; }
    std::uint64_t Revision() const { return revision_; }
    const std::string& Error() const { return error_; }
    bool Save(const Config& config);
    bool Reload();
    std::uint64_t Subscribe(std::weak_ptr<void> owner, std::function<void()> changed);
    void Unsubscribe(std::uint64_t id);
private:
    struct Observer { std::weak_ptr<void> owner; std::function<void()> changed; };
    std::map<std::uint64_t, Observer> observers_;
    std::uint64_t next_observer_ = 0;
    bool notifying_ = false;
    void Publish(Config config);
    std::filesystem::path directory_;
    Config config_ = Config::Defaults();
    std::uint64_t revision_ = 0;
    std::string error_;
};
std::shared_ptr<ConfigStore> SharedStore(const std::filesystem::path& directory);
} // namespace freeide::vim
