#include "vim_engine.h"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <vector>

namespace freeide::vim {
namespace {
using Position = plugins::EditorPosition;
using Range = plugins::EditorRange;
constexpr std::size_t MaxCount = 10000;
std::size_t Multiply(std::size_t a, std::size_t b) { return std::min(MaxCount, a * b); }
bool Mark(char32_t c) {
    return (c >= 0x300 && c <= 0x36f) || (c >= 0x1ab0 && c <= 0x1aff) ||
        (c >= 0x1dc0 && c <= 0x1dff) || (c >= 0x20d0 && c <= 0x20ff) ||
        (c >= 0xfe20 && c <= 0xfe2f) || (c >= 0xfe00 && c <= 0xfe0f) ||
        (c >= 0xe0100 && c <= 0xe01ef) || (c >= 0x1f3fb && c <= 0x1f3ff);
}
struct Boundary { std::size_t byte, offset; char32_t code; };
// Lightweight, independent UTF-8/UTF-16 indexing. The host guarantees valid UTF-8.
struct Document {
    std::string text;
    std::vector<Boundary> boundaries;
    std::vector<std::size_t> lines{0};
    std::vector<std::size_t> line_ends;
    std::size_t length = 0;
    explicit Document(std::string body) : text(std::move(body)) {
        bool join = false; unsigned regional = 0;
        for (std::size_t byte = 0; byte < text.size();) {
            const auto begin = byte;
            unsigned char first = static_cast<unsigned char>(text[byte++]);
            char32_t code = first;
            unsigned more = 0;
            if ((first & 0xe0) == 0xc0) { code = first & 0x1f; more = 1; }
            else if ((first & 0xf0) == 0xe0) { code = first & 0xf; more = 2; }
            else if ((first & 0xf8) == 0xf0) { code = first & 7; more = 3; }
            while (more-- && byte < text.size()) code = (code << 6) | (static_cast<unsigned char>(text[byte++]) & 0x3f);
            const bool crlf = code == '\r' && byte < text.size() && text[byte] == '\n';
            if (crlf) ++byte;
            if (code == '\r') code = '\n';
            const bool ri = code >= 0x1f1e6 && code <= 0x1f1ff;
            const bool attach = !boundaries.empty() && boundaries.back().code != '\n' && code != '\n' &&
                (Mark(code) || code == 0x200d || join || (ri && regional % 2 == 1));
            if (!attach) boundaries.push_back({begin, length, code});
            join = code == 0x200d;
            regional = ri ? regional + 1 : 0;
            if (code == '\n') line_ends.push_back(length);
            length += crlf || code > 0xffff ? 2 : 1;
            if (code == '\n') lines.push_back(length);
        }
        line_ends.push_back(length);
        boundaries.push_back({text.size(), length, 0});
    }
    std::size_t Start(std::size_t line) const { return lines[std::min(line, lines.size() - 1)]; }
    std::size_t End(std::size_t line) const { return line_ends[std::min(line, line_ends.size() - 1)]; }
    std::size_t Index(std::size_t offset) const {
        auto it = std::upper_bound(boundaries.begin(), boundaries.end(), offset,
            [](auto value, const Boundary& boundary) { return value < boundary.offset; });
        return it == boundaries.begin() ? 0 : static_cast<std::size_t>(it - boundaries.begin() - 1);
    }
    std::size_t Floor(std::size_t offset) const { return boundaries[Index(std::min(offset, length))].offset; }
    std::size_t Next(std::size_t offset) const { return boundaries[std::min(Index(offset) + 1, boundaries.size() - 1)].offset; }
    std::size_t Previous(std::size_t offset) const {
        const auto index = Index(offset); return boundaries[index ? index - 1 : 0].offset;
    }
    Position Pos(std::size_t offset) const {
        offset = Floor(offset);
        const auto line = static_cast<std::size_t>(std::upper_bound(lines.begin(), lines.end(), offset) - lines.begin() - 1);
        return {line, offset - lines[line]};
    }
    std::size_t Offset(Position p) const { return Floor(std::min(Start(p.line) + p.column, End(std::min(p.line, lines.size() - 1)))); }
    std::size_t Normal(std::size_t offset) const {
        auto p = Pos(offset); const auto end = End(p.line);
        return offset >= end && end > Start(p.line) ? Previous(end) : Floor(offset);
    }
    std::size_t Nonblank(std::size_t line) const {
        auto offset = Start(line), end = End(line);
        while (offset < end && (Code(offset) == ' ' || Code(offset) == '\t' || Code(offset) == '\r')) offset = Next(offset);
        return offset;
    }
    char32_t Code(std::size_t offset) const { return boundaries[Index(offset)].code; }
    int Class(std::size_t offset) const {
        auto c = Code(offset);
        if (c == 0 || c == ' ' || c == '\t' || c == '\n' || c == '\r') return 0;
        if (c > 127 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') return 1;
        return 2;
    }
    std::size_t Word(std::size_t offset) const {
        const auto kind = Class(offset);
        while (offset < length && Class(offset) == kind) offset = Next(offset);
        while (offset < length && Class(offset) == 0) offset = Next(offset);
        return offset;
    }
    std::size_t OperatorWord(std::size_t offset, std::size_t count) const {
        for (std::size_t n = 0; n < count; ++n) {
            const auto previous = offset;
            const auto target = Word(offset);
            // On the last w, a word ending its line excludes the line separator.
            if (n + 1 == count && Class(offset) != 0 && Pos(target).line > Pos(offset).line)
                return End(Pos(offset).line);
            offset = target;
            if (offset == previous) break;
        }
        return offset;
    }
    std::size_t Back(std::size_t offset) const {
        offset = Previous(offset);
        while (offset && Class(offset) == 0) offset = Previous(offset);
        const auto kind = Class(offset);
        while (offset && Class(Previous(offset)) == kind) offset = Previous(offset);
        return offset;
    }
    std::size_t WordEnd(std::size_t offset) const {
        offset = Next(offset);
        while (offset < length && Class(offset) == 0) offset = Next(offset);
        const auto kind = Class(offset);
        while (offset < length && Next(offset) < length && Class(Next(offset)) == kind) offset = Next(offset);
        return offset;
    }
    std::string Newline() const {
        const auto at = text.find_first_of("\r\n");
        if (at == std::string::npos || text[at] == '\n') return "\n";
        return at + 1 < text.size() && text[at + 1] == '\n' ? "\r\n" : "\r";
    }
    std::string Slice(std::size_t from, std::size_t to) const {
        auto begin = boundaries[Index(from)].byte, end = boundaries[Index(to)].byte;
        return text.substr(begin, end - begin);
    }
    Range Span(std::size_t from, std::size_t to) const { return {Pos(from), Pos(to)}; }
};
bool Motion(std::string_view action) {
    return action == "left" || action == "right" || action == "up" || action == "down" ||
        action == "line_start" || action == "first_nonblank" || action == "line_end" ||
        action == "word" || action == "back_word" || action == "end_word" ||
        action == "first_line" || action == "last_line";
}
std::size_t MoveTarget(const Document& doc, std::size_t from, const std::string& action, std::size_t count, bool explicit_count) {
    auto p = doc.Pos(from); auto target = from;
    if (action == "up" || action == "down") {
        p.line = action == "up" ? p.line - std::min(p.line, count) : std::min(doc.lines.size() - 1, p.line + count);
        return doc.Offset(p);
    }
    if (action == "first_line" || action == "last_line") {
        const auto line = explicit_count ? std::min(count - 1, doc.lines.size() - 1) : (action == "first_line" ? 0 : doc.lines.size() - 1);
        return doc.Nonblank(line);
    }
    if (action == "line_start") return doc.Start(p.line);
    if (action == "first_nonblank") return doc.Nonblank(p.line);
    if (action == "line_end") return doc.Normal(doc.End(std::min(doc.lines.size() - 1, p.line + count - 1)));
    for (std::size_t n = 0; n < count; ++n) {
        const auto previous = target;
        if (action == "left") target = std::max(doc.Start(p.line), doc.Previous(target));
        if (action == "right") target = std::min(doc.End(p.line), doc.Next(target));
        if (action == "word") target = doc.Word(target);
        if (action == "back_word") target = doc.Back(target);
        if (action == "end_word") target = doc.WordEnd(target);
        if (target == previous) break;
    }
    return target;
}
std::string Token(const huxerui::KeyEvent& event) {
    using huxerui::Key;
    if (event.modifiers.control && !event.modifiers.alt && !event.modifiers.meta && !event.modifiers.shift && event.key == Key::R) return "<C-r>";
    if (!event.text.empty()) return event.text;
    // Some desktop platforms omit text for key-down; portable ASCII fallback.
    if (event.key >= Key::A && event.key <= Key::Z) {
        char c = static_cast<char>('a' + static_cast<int>(event.key) - static_cast<int>(Key::A));
        if (event.modifiers.shift) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return std::string(1, c);
    }
    if (event.key >= Key::Digit0 && event.key <= Key::Digit9) {
        const auto digit = static_cast<int>(event.key) - static_cast<int>(Key::Digit0);
        return std::string(1, event.modifiers.shift ? ")!@#$%^&*("[digit] : static_cast<char>('0' + digit));
    }
    switch (event.key) {
    case Key::Space: return " ";
    case Key::Backquote: return event.modifiers.shift ? "~" : "`";
    case Key::Minus: return event.modifiers.shift ? "_" : "-";
    case Key::Equal: return event.modifiers.shift ? "+" : "=";
    case Key::BracketLeft: return event.modifiers.shift ? "{" : "[";
    case Key::BracketRight: return event.modifiers.shift ? "}" : "]";
    case Key::Backslash: return event.modifiers.shift ? "|" : "\\";
    case Key::Semicolon: return event.modifiers.shift ? ":" : ";";
    case Key::Quote: return event.modifiers.shift ? "\"" : "'";
    case Key::Comma: return event.modifiers.shift ? "<" : ",";
    case Key::Period: return event.modifiers.shift ? ">" : ".";
    case Key::Slash: return event.modifiers.shift ? "?" : "/";
    default: return {};
    }
}
} // namespace
VimEngine::VimEngine(std::shared_ptr<ConfigStore> config) : config_(std::move(config)) {}
VimEngine::~VimEngine() { Detach(); }
void VimEngine::Attach(std::shared_ptr<plugins::EditorSession> session) {
    Detach(); session_ = std::move(session); mode_ = Mode::Normal;
    status_lifetime_ = std::make_shared<int>(0);
    const std::weak_ptr<int> lifetime = status_lifetime_;
    config_subscription_ = config_->Subscribe(lifetime, [this, lifetime] { if (!lifetime.expired()) SyncConfig(); });
    revision_ = std::numeric_limits<std::uint64_t>::max(); SyncConfig();
}
void VimEngine::Detach() noexcept {
    status_lifetime_.reset();
    config_->Unsubscribe(config_subscription_); config_subscription_ = 0;
    try {
        if (session_ && session_->Alive()) {
            session_->RemoveStatus("mode");
            session_->SetTextInputEnabled(true);
        }
    } catch (...) {}
    session_.reset(); ResetPending(); register_.clear(); linewise_ = false; mode_ = Mode::Normal;
}
void VimEngine::ResetPending() { count_ = 0; operator_count_ = 1; operator_explicit_count_ = false; pending_operator_.clear(); sequence_.clear(); }
void VimEngine::SetMode(Mode mode) {
    mode_ = mode; ResetPending();
    session_->SetTextInputEnabled(mode == Mode::Insert || !config_->Current().enabled);
    PublishMode();
}
void VimEngine::PublishMode() {
    if (!session_ || !session_->Alive()) return;
    plugins::StatusItem item;
    item.id = "mode";
    item.side = plugins::StatusBarSide::Left;
    item.priority = 100;
    const bool enabled = config_->Current().enabled;
    item.enabled = true; // The popup remains available while Vim is off.
    item.text = !enabled ? "Vim: OFF" : mode_ == Mode::Insert ? "INSERT" : mode_ == Mode::Visual ? "VISUAL" : "NORMAL";
    item.tooltip = "Click to enable or disable Vim mode; configure keys in Settings → Vim";
    if (!message_.empty()) item.tooltip += " | " + message_.substr(0, 300);
    const std::weak_ptr<int> lifetime = status_lifetime_;
    for (const bool value : {true, false}) {
        plugins::StatusAction action;
        action.id = value ? "enable" : "disable";
        action.text = value ? "Enable Vim mode" : "Disable Vim mode";
        action.checked = enabled == value;
        action.activate = [this, lifetime, value] {
            // Copies retained by the host cannot act after detach or a later attachment.
            if (lifetime.expired()) return;
            SetEnabledFromStatus(value);
        };
        item.actions.push_back(std::move(action));
    }
    session_->PublishStatus(std::move(item));
}
void VimEngine::SetEnabledFromStatus(bool enabled) {
    if (!session_ || !session_->Alive()) return;
    SyncConfig();
    if (config_->Current().enabled == enabled) return;
    if (session_->IsComposing() && !session_->CancelComposition()) {
        message_ = "Composition cancellation rejected"; PublishMode(); return;
    }
    auto config = config_->Current(); config.enabled = enabled;
    if (!config_->Save(config)) { message_ = config_->Error(); PublishMode(); return; }
    SyncConfig();
}
void VimEngine::SyncConfig() {
    if (!session_ || !session_->Alive() || revision_ == config_->Revision()) return;
    revision_ = config_->Revision();
    if (mode_ == Mode::Visual) session_->Move(visual_cursor_);
    if (session_->IsComposing()) session_->CancelComposition();
    mode_ = Mode::Normal; ResetPending(); message_.clear();
    session_->SetTextInputEnabled(!config_->Current().enabled);
    PublishMode();
}
std::string VimEngine::Status() const {
    if (!session_ || !session_->Alive() || !config_->Current().enabled) return {};
    std::string result = mode_ == Mode::Insert ? "-- INSERT --" : mode_ == Mode::Visual ? "-- VISUAL --" : "-- NORMAL --";
    if (!pending_operator_.empty()) result += " " + pending_operator_;
    if (count_) result += " " + std::to_string(count_);
    if (!sequence_.empty()) result += " " + sequence_;
    if (!message_.empty()) result += " | " + message_;
    return result;
}
bool VimEngine::HandleKey(const huxerui::KeyEvent& event) {
    using huxerui::Key;
    if (!session_ || !session_->Alive()) return false;
    SyncConfig();
    if (!config_->Current().enabled || event.type != huxerui::KeyEventType::Down) return false;
    if (event.key == Key::Escape && (event.modifiers.control || event.modifiers.alt || event.modifiers.meta)) {
        ResetPending(); return false;
    }
    if (event.key == Key::Escape) {
        const bool was_composing = session_->IsComposing();
        if (was_composing && !session_->CancelComposition()) { message_ = "Composition cancellation rejected"; return true; }
        if (mode_ == Mode::Insert) {
            Document doc(session_->Text()); const auto at = doc.Offset(session_->Cursor());
            const auto target = !was_composing && at > doc.Start(doc.Pos(at).line) ? doc.Previous(at) : doc.Normal(at);
            session_->Move(doc.Pos(target));
        } else if (mode_ == Mode::Visual) session_->Move(visual_cursor_);
        SetMode(Mode::Normal); message_.clear(); return true;
    }
    if (mode_ == Mode::Insert) return false;
    const auto token = Token(event);
    if (event.modifiers.meta || event.modifiers.alt || (event.modifiers.control && token != "<C-r>")) {
        ResetPending(); return false;
    }
    message_.clear();
    if (token.size() == 1 && token[0] >= '0' && token[0] <= '9' && (token != "0" || count_)) {
        count_ = std::min(MaxCount, count_ * 10 + static_cast<std::size_t>(token[0] - '0')); return true;
    }
    // Arrow/navigation keys are commands too; editing keys never reach native typing in Normal.
    std::string action;
    if (event.key == Key::ArrowLeft) action = "left";
    else if (event.key == Key::ArrowRight) action = "right";
    else if (event.key == Key::ArrowUp) action = "up";
    else if (event.key == Key::ArrowDown) action = "down";
    else if (event.key == Key::Home) action = "line_start";
    else if (event.key == Key::End) action = "line_end";
    if (action.empty() && !token.empty()) {
        sequence_ += token;
        for (const auto& [id, binding] : config_->Current().keys) if (binding == sequence_) { action = id; break; }
        if (action.empty()) {
            for (const auto& [id, binding] : config_->Current().keys) if (binding.starts_with(sequence_)) return true;
        }
    }
    if (!action.empty()) {
        const auto count = count_ ? count_ : 1; const bool explicit_count = count_ != 0;
        count_ = 0; sequence_.clear(); Execute(action, count, explicit_count); return true;
    }
    ResetPending();
    return !token.empty() || event.key == Key::Backspace || event.key == Key::Delete ||
        event.key == Key::Enter || event.key == Key::NumpadEnter || event.key == Key::Tab || event.key == Key::Space ||
        event.key == Key::Insert || event.key == Key::PageUp || event.key == Key::PageDown;
}
void VimEngine::Execute(const std::string& action, std::size_t count, bool explicit_count) {
    Document doc(session_->Text());
    const auto cursor = doc.Normal(doc.Offset(mode_ == Mode::Visual ? visual_cursor_ : session_->Cursor()));
    const auto position = doc.Pos(cursor);
    auto edit = [&](std::size_t from, std::size_t to, const std::string& text) {
        if (session_->ReadOnly()) { message_ = "Read-only"; return false; }
        if (!session_->Replace(doc.Span(from, to), text)) { message_ = "Edit rejected"; return false; }
        return true;
    };
    auto normal = [&](std::size_t target) {
        Document after(session_->Text()); session_->Move(after.Pos(after.Normal(std::min(target, after.length))));
    };
    auto operate = [&](std::size_t from, std::size_t to, bool linewise, const std::string& op, std::string captured = {}) {
        if (captured.empty()) captured = doc.Slice(from, to);
        if (linewise && (captured.empty() || (captured.back() != '\n' && captured.back() != '\r'))) captured += doc.Newline();
        if (op == "delete" && !edit(from, to, "")) return;
        register_ = std::move(captured); linewise_ = linewise;
        SetMode(Mode::Normal); normal(from);
    };
    if (mode_ == Mode::Visual && (action == "delete" || action == "yank")) {
        auto anchor = doc.Offset(anchor_);
        operate(std::min(anchor, cursor), doc.Next(std::max(anchor, cursor)), false, action); return;
    }
    if (!pending_operator_.empty()) {
        const auto op = pending_operator_; const auto combined = Multiply(operator_count_, count);
        const bool combined_explicit = operator_explicit_count_ || explicit_count;
        ResetPending();
        if (action == op) {
            const auto last = std::min(doc.lines.size() - 1, position.line + combined - 1);
            auto from = doc.Start(position.line), to = last + 1 < doc.lines.size() ? doc.Start(last + 1) : doc.length;
            const auto captured = doc.Slice(from, to);
            if (last + 1 == doc.lines.size() && position.line > 0 && op == "delete") from = doc.Previous(from);
            operate(from, to, true, op, captured); return;
        }
        if (!Motion(action)) return;
        auto target = action == "word" ? doc.OperatorWord(cursor, combined) :
            MoveTarget(doc, cursor, action, combined, combined_explicit);
        const bool linewise = action == "up" || action == "down" || action == "first_line" || action == "last_line";
        if (linewise) {
            const auto first = std::min(position.line, doc.Pos(target).line), last = std::max(position.line, doc.Pos(target).line);
            auto from = doc.Start(first), to = last + 1 < doc.lines.size() ? doc.Start(last + 1) : doc.length;
            const auto captured = doc.Slice(from, to);
            if (last + 1 == doc.lines.size() && first > 0 && op == "delete") from = doc.Previous(from);
            operate(from, to, true, op, captured);
        } else {
            auto from = std::min(cursor, target), to = std::max(cursor, target);
            if (action == "end_word" || action == "line_end")
                to = to < doc.End(doc.Pos(to).line) ? doc.Next(to) : to;
            operate(from, to, false, op);
        }
        return;
    }
    if (Motion(action)) {
        auto target = doc.Normal(MoveTarget(doc, cursor, action, count, explicit_count));
        if (mode_ == Mode::Visual) {
            const auto anchor = doc.Offset(anchor_);
            // Select establishes the active end; reversed ranges retain backwards direction.
            if (target >= anchor) session_->Select(doc.Span(anchor, doc.Next(target)));
            else session_->Select(doc.Span(doc.Next(anchor), target));
            // Keep logical inclusive cursor separate from the native exclusive selection endpoint.
            visual_cursor_ = doc.Pos(target);
        } else session_->Move(doc.Pos(target));
        return;
    }
    if (action == "delete" || action == "yank") {
        pending_operator_ = action; operator_count_ = count; operator_explicit_count_ = explicit_count; return;
    }
    if (action == "visual") {
        if (mode_ == Mode::Visual) { session_->Move(doc.Pos(cursor)); SetMode(Mode::Normal); }
        else { anchor_ = doc.Pos(cursor); visual_cursor_ = anchor_; SetMode(Mode::Visual); session_->Select(doc.Span(cursor, doc.Next(cursor))); }
        return;
    }
    if (mode_ == Mode::Visual) { session_->Move(doc.Pos(cursor)); SetMode(Mode::Normal); }
    if (action == "undo" || action == "redo") {
        if (session_->ReadOnly()) { message_ = "Read-only"; return; }
        for (std::size_t n = 0; n < count; ++n) if (!(action == "undo" ? session_->Undo() : session_->Redo())) break;
        Document after(session_->Text()); normal(after.Offset(session_->Cursor())); return;
    }
    if (action == "delete_char") {
        auto end = cursor;
        for (std::size_t n = 0; n < count && end < doc.End(position.line); ++n) end = doc.Next(end);
        if (end > cursor) operate(cursor, end, false, "delete");
        return;
    }
    if (action == "paste") {
        if (register_.empty()) return;
        std::string body;
        // Bound allocation even when a large count is supplied.
        if (register_.size() > 16 * 1024 * 1024 / count) { message_ = "Paste exceeds 16 MiB limit"; return; }
        for (std::size_t n = 0; n < count; ++n) body += register_;
        if (linewise_) {
            if (position.line + 1 < doc.lines.size()) {
                const auto at = doc.Start(position.line + 1);
                if (edit(at, at, body)) normal(at);
            } else {
                const bool trailing_lf = body.back() == '\n';
                body.pop_back();
                if (trailing_lf && !body.empty() && body.back() == '\r') body.pop_back();
                const auto newline = doc.Newline(); body.insert(0, newline);
                if (edit(doc.length, doc.length, body)) normal(doc.length + newline.size());
            }
        } else { const auto at = std::min(doc.Next(cursor), doc.End(position.line)); if (edit(at, at, body)) normal(at); }
        return;
    }
    if (action == "insert" || action == "append" || action == "insert_start" || action == "append_end" || action == "open_below" || action == "open_above") {
        if (session_->ReadOnly()) { message_ = "Read-only"; return; }
        auto target = cursor;
        if (action == "append") target = std::min(doc.Next(cursor), doc.End(position.line));
        if (action == "insert_start") target = doc.Nonblank(position.line);
        if (action == "append_end") target = doc.End(position.line);
        const auto newline = doc.Newline();
        if (action == "open_above") { target = doc.Start(position.line); if (!edit(target, target, newline)) return; }
        if (action == "open_below") { target = doc.End(position.line); if (!edit(target, target, newline)) return; target += newline.size(); }
        Document after(session_->Text()); session_->Move(after.Pos(target)); SetMode(Mode::Insert);
    }
}
} // namespace freeide::vim
