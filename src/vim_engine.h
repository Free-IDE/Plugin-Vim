#pragma once

#include "vim_config.h"
#include <freeide_editor.h>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>

namespace freeide::vim {
enum class Mode { Normal, Insert, Visual };
class VimEngine {
public:
    explicit VimEngine(std::shared_ptr<ConfigStore> config);
    ~VimEngine();
    VimEngine(const VimEngine&) = delete;
    VimEngine& operator=(const VimEngine&) = delete;
    void Attach(std::shared_ptr<plugins::EditorSession> session);
    void Detach() noexcept;
    bool HandleKey(const huxerui::KeyEvent& event);
    std::string Status() const;
    Mode CurrentMode() const { return mode_; }
private:
    std::shared_ptr<ConfigStore> config_;
    std::shared_ptr<plugins::EditorSession> session_;
    std::shared_ptr<int> status_lifetime_;
    std::uint64_t config_subscription_ = 0;
    std::uint64_t revision_ = std::numeric_limits<std::uint64_t>::max();
    Mode mode_ = Mode::Normal;
    plugins::EditorPosition anchor_;
    plugins::EditorPosition visual_cursor_;
    std::size_t count_ = 0;
    std::size_t operator_count_ = 1;
    bool operator_explicit_count_ = false;
    std::string pending_operator_;
    std::string sequence_;
    std::string register_;
    bool linewise_ = false;
    std::string message_;
    void SyncConfig();
    void ResetPending();
    void SetMode(Mode mode);
    void PublishMode();
    void SetEnabledFromStatus(bool enabled);
    void Execute(const std::string& action, std::size_t count, bool explicit_count);
};
} // namespace freeide::vim
