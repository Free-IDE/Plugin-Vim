#include "vim_engine.h"

#include <algorithm>
#include <chrono>
#include <codecvt>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <locale>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

using namespace freeide::vim;
using namespace freeide::plugins;
namespace {
void Check(bool value, const char* expression, int line) {
    if (!value) throw std::runtime_error(std::string("line ") + std::to_string(line) + ": " + expression);
}
#define CHECK(...) Check((__VA_ARGS__), #__VA_ARGS__, __LINE__)
std::u16string UTF16(const std::string& text) { return std::wstring_convert<std::codecvt_utf8_utf16<char16_t>, char16_t>{}.from_bytes(text); }
std::string UTF8(const std::u16string& text) { return std::wstring_convert<std::codecvt_utf8_utf16<char16_t>, char16_t>{}.to_bytes(text); }
class FakeSession final : public EditorSession {
public:
    struct Snapshot { std::string text; EditorPosition cursor; };
    explicit FakeSession(std::string body) : text(std::move(body)) {}
    std::string text;
    EditorPosition cursor;
    std::optional<EditorRange> selection;
    bool alive = true, read_only = false, typing = true, composing = false;
    int cancellations = 0, edits = 0;
    std::map<std::string, StatusItem> status;
    std::vector<Snapshot> undo, redo;
    std::vector<std::pair<std::size_t, std::size_t>> Lines() const {
        const auto body = UTF16(text);
        std::vector<std::pair<std::size_t, std::size_t>> lines;
        std::size_t start = 0;
        for (std::size_t at = 0; at < body.size(); ++at) {
            if (body[at] != '\r' && body[at] != '\n') continue;
            lines.emplace_back(start, at);
            if (body[at] == '\r' && at + 1 < body.size() && body[at + 1] == '\n') ++at;
            start = at + 1;
        }
        lines.emplace_back(start, body.size());
        return lines;
    }
    std::size_t Offset(EditorPosition position) const {
        const auto lines = Lines(); const auto [start, end] = lines[std::min(position.line, lines.size() - 1)];
        return std::min(end, start + position.column);
    }
    EditorPosition Position(std::size_t offset) const {
        const auto lines = Lines();
        for (std::size_t line = 0; line + 1 < lines.size(); ++line)
            if (offset < lines[line + 1].first) return {line, std::min(offset, lines[line].second) - lines[line].first};
        return {lines.size() - 1, std::min(offset, lines.back().second) - lines.back().first};
    }
    bool Alive() const override { return alive; }
    bool ReadOnly() const override { return !alive || read_only; }
    std::string Text() const override { return alive ? text : ""; }
    std::string Line(std::size_t index) const override {
        if (!alive) return {};
        const auto lines = Lines(); if (index >= lines.size()) return {};
        const auto [start, end] = lines[index]; return UTF8(UTF16(text).substr(start, end - start));
    }
    std::size_t LineCount() const override { return alive ? Lines().size() : 0; }
    EditorPosition Cursor() const override { return alive ? cursor : EditorPosition{}; }
    bool Move(EditorPosition p) override { if (!alive) return false; cursor = Position(Offset(p)); selection.reset(); return true; }
    std::optional<EditorRange> Selection() const override { return alive ? selection : std::nullopt; }
    bool Select(EditorRange range) override { if (!alive) return false; selection = range; cursor = range.end; return true; }
    bool Replace(EditorRange range, std::string value) override {
        if (!alive || read_only) return false;
        auto body = UTF16(text); const auto start = Offset(range.start), end = Offset(range.end);
        CHECK(start <= end);
        auto split = [&](std::size_t at) { return at > 0 && at < body.size() && body[at] >= 0xdc00 && body[at] <= 0xdfff; };
        CHECK(!split(start)); CHECK(!split(end));
        undo.push_back({text, cursor}); redo.clear();
        const auto replacement = UTF16(value); body.replace(start, end - start, replacement);
        text = UTF8(body); cursor = Position(start + replacement.size()); selection.reset(); ++edits; return true;
    }
    bool Undo() override {
        if (!alive || read_only || undo.empty()) return false;
        redo.push_back({text, cursor}); text = undo.back().text; cursor = undo.back().cursor; undo.pop_back(); selection.reset(); return true;
    }
    bool Redo() override {
        if (!alive || read_only || redo.empty()) return false;
        undo.push_back({text, cursor}); text = redo.back().text; cursor = redo.back().cursor; redo.pop_back(); selection.reset(); return true;
    }
    bool Copy() override { return alive; }
    bool Paste() override { return false; }
    bool IsComposing() const override { return alive && composing; }
    bool CancelComposition() override { if (!alive) return false; composing = false; ++cancellations; return true; }
    bool SetTextInputEnabled(bool value) override { if (!alive) return false; typing = value; return true; }
    bool PublishStatus(StatusItem item) override {
        if (!alive) return false;
        status.insert_or_assign(item.id, std::move(item)); return true;
    }
    bool RemoveStatus(std::string_view id) override { return alive && status.erase(std::string(id)) != 0; }
    void InvokeStatus(const std::string& id) {
        const auto actions = status.at("mode").actions;
        for (const auto& action : actions) if (action.id == id && action.enabled && action.activate) { action.activate(); return; }
        CHECK(false);
    }
};
huxerui::KeyEvent Key(std::string text) { huxerui::KeyEvent event; event.text = std::move(text); return event; }
huxerui::KeyEvent Escape() { huxerui::KeyEvent event; event.key = huxerui::Key::Escape; return event; }
huxerui::KeyEvent RedoKey() { huxerui::KeyEvent event; event.key = huxerui::Key::R; event.modifiers.control = true; return event; }
struct Fixture {
    std::shared_ptr<ConfigStore> config;
    std::shared_ptr<FakeSession> session;
    VimEngine engine;
    Fixture(const std::filesystem::path& directory, std::string text) : config(std::make_shared<ConfigStore>(directory)), session(std::make_shared<FakeSession>(std::move(text))), engine(config) { engine.Attach(session); }
    void Keys(const std::string& keys) { for (char key : keys) CHECK(engine.HandleKey(Key(std::string(1, key)))); }
};
void Motions(const std::filesystem::path& directory) {
    Fixture f(directory, "one two! three\n  next\nlast");
    CHECK(!f.session->typing);
    f.Keys("w"); CHECK(f.session->cursor == EditorPosition(0, 4));
    f.Keys("e"); CHECK(f.session->cursor == EditorPosition(0, 6));
    f.Keys("b"); CHECK(f.session->cursor == EditorPosition(0, 4));
    f.Keys("0"); CHECK(f.session->cursor.column == 0);
    f.Keys("2w"); CHECK(f.session->cursor.column == 7);
    f.Keys("$"); CHECK(f.session->cursor.column == 13);
    f.Keys("j^"); CHECK(f.session->cursor == EditorPosition(1, 2));
    f.Keys("gg"); CHECK(f.session->cursor == EditorPosition(0, 0));
    f.Keys("G"); CHECK(f.session->cursor == EditorPosition(2, 0));
    f.Keys("2gg"); CHECK(f.session->cursor == EditorPosition(1, 2));
    f.Keys("1G"); CHECK(f.session->cursor == EditorPosition(0, 0));
    f.Keys("99999l"); CHECK(f.session->cursor.column == 13);
    f.Keys("99999h"); CHECK(f.session->cursor.column == 0);
}
void Unicode(const std::filesystem::path& directory) {
    Fixture f(directory, "a😀é界\n🇨🇳👩‍💻z");
    f.Keys("l"); CHECK(f.session->cursor.column == 1);
    f.Keys("l"); CHECK(f.session->cursor.column == 3);
    f.Keys("l"); CHECK(f.session->cursor.column == 5);
    f.Keys("hhx"); CHECK(f.session->text == "aé界\n🇨🇳👩‍💻z");
    f.Keys("u"); CHECK(f.session->text == "a😀é界\n🇨🇳👩‍💻z");
    f.session->Move({0, 3}); f.Keys("x"); CHECK(f.session->text == "a😀界\n🇨🇳👩‍💻z");
    f.Keys("G0l"); CHECK(f.session->cursor == EditorPosition(1, 4));
    f.Keys("l"); CHECK(f.session->cursor == EditorPosition(1, 9));
    f.Keys("hxh"); CHECK(f.session->text == "a😀界\n🇨🇳z");
}
void Operators(const std::filesystem::path& directory) {
    Fixture f(directory, "one two three four five six seven\nsecond\nthird\nfourth");
    f.Keys("2d3w"); CHECK(f.session->text == "seven\nsecond\nthird\nfourth"); CHECK(f.session->edits == 1);
    f.Keys("u"); CHECK(f.session->text.starts_with("one two"));
    CHECK(f.engine.HandleKey(RedoKey())); CHECK(f.session->text.starts_with("seven"));
    f.Keys("2dd"); CHECK(f.session->text == "third\nfourth"); CHECK(f.session->edits == 2);
    f.Keys("u"); CHECK(f.session->text == "seven\nsecond\nthird\nfourth");
    f.Keys("yyGp"); CHECK(f.session->text == "seven\nsecond\nthird\nfourth\nseven");
    f.Keys("dd"); CHECK(f.session->text == "seven\nsecond\nthird\nfourth");
    f.Keys("p"); CHECK(f.session->text == "seven\nsecond\nthird\nfourth\nseven");
    Fixture word(directory, "one two"); word.Keys("dw"); CHECK(word.session->text == "two");
    word.Keys("p"); CHECK(word.session->text == "tone wo");
    Fixture all(directory, "one"); all.Keys("dd"); CHECK(all.session->text.empty()); all.Keys("u"); CHECK(all.session->text == "one");
}
void OperatorCountAndLineEnd(const std::filesystem::path& directory) {
    for (const auto& keys : {"2dG", "d2G", "2dgg", "d2gg"}) {
        Fixture f(directory, "one\ntwo\nthree\nfour"); f.Keys(keys);
        CHECK(f.session->text == "three\nfour"); CHECK(f.session->edits == 1);
        f.Keys("u"); CHECK(f.session->text == "one\ntwo\nthree\nfour");
    }
    for (const auto& keys : {"2yG", "y2G", "2ygg", "y2gg"}) {
        Fixture f(directory, "one\ntwo\nthree\nfour"); f.Keys(keys); f.Keys("Gp");
        CHECK(f.session->text == "one\ntwo\nthree\nfour\none\ntwo");
    }
    Fixture multiplied(directory, "a\nb\nc\nd\ne\nf\ng"); multiplied.Keys("2d3G"); CHECK(multiplied.session->text == "g");
    for (const std::string newline : {"\n", "\r", "\r\n"}) {
        Fixture last(directory, "one" + newline + "two"); last.Keys("dw");
        CHECK(last.session->text == newline + "two"); CHECK(last.session->edits == 1);
        last.Keys("u"); CHECK(last.session->text == "one" + newline + "two");
        Fixture yank(directory, "one" + newline + "two"); yank.Keys("ywGp");
        CHECK(yank.session->text == "one" + newline + "tonewo");
        Fixture trailing(directory, "one   " + newline + "two"); trailing.Keys("dw"); CHECK(trailing.session->text == newline + "two");
        Fixture counted(directory, "one two" + newline + "three four"); counted.Keys("2dw"); CHECK(counted.session->text == newline + "three four");
        Fixture crossing(directory, "one" + newline + "two three"); crossing.Keys("d2w"); CHECK(crossing.session->text == "three");
    }
}
void LineSeparators(const std::filesystem::path& directory) {
    Fixture cr(directory, "a\rb"); CHECK(cr.session->LineCount() == 2); CHECK(cr.session->Line(0) == "a");
    cr.Keys("j"); CHECK(cr.session->cursor == EditorPosition(1, 0));
    cr.Keys("ggyyGp"); CHECK(cr.session->text == "a\rb\ra");
    cr.Keys("dd"); CHECK(cr.session->text == "a\rb"); cr.Keys("o"); CHECK(cr.session->text == "a\rb\r");
    CHECK(cr.session->cursor == EditorPosition(2, 0));
    Fixture mixed(directory, "a\rb\r\nc\nd"); CHECK(mixed.session->LineCount() == 4);
    for (std::size_t line = 0; line < 4; ++line) {
        CHECK(mixed.session->Line(line) == std::string(1, static_cast<char>('a' + line)));
        mixed.session->Move({line, 0}); mixed.Keys("$"); CHECK(mixed.session->cursor == EditorPosition(line, 0));
    }
    mixed.Keys("gg2dd"); CHECK(mixed.session->text == "c\nd"); mixed.Keys("u"); CHECK(mixed.session->text == "a\rb\r\nc\nd");
    Fixture repeated_cr(directory, "a\r\rb"); repeated_cr.Keys("yyG2p"); CHECK(repeated_cr.session->text == "a\r\rb\ra\ra");
}
void Modes(const std::filesystem::path& directory) {
    Fixture f(directory, "abc\ndef");
    f.Keys("i"); CHECK(f.engine.CurrentMode() == Mode::Insert); CHECK(f.session->text == "abc\ndef"); CHECK(f.session->typing);
    CHECK(!f.engine.HandleKey(Key("z")));
    f.session->Replace({{0, 0}, {0, 0}}, "z"); f.session->composing = true;
    CHECK(f.engine.HandleKey(Escape())); CHECK(f.session->cancellations == 1); CHECK(!f.session->typing); CHECK(f.session->cursor.column == 1);
    f.Keys("A"); CHECK(f.session->cursor.column == 4); CHECK(f.engine.CurrentMode() == Mode::Insert);
    f.engine.HandleKey(Escape()); f.Keys("o"); CHECK(f.session->text == "zabc\n\ndef"); CHECK(f.session->cursor == EditorPosition(1, 0));
    f.engine.HandleKey(Escape()); f.Keys("O"); CHECK(f.session->text == "zabc\n\n\ndef"); CHECK(f.session->cursor == EditorPosition(1, 0));
    Fixture visual(directory, "abcdef"); visual.Keys("v2ld"); CHECK(visual.session->text == "def"); CHECK(visual.session->edits == 1);
    visual.Keys("u$vhhy"); CHECK(visual.session->text == "abcdef"); visual.Keys("p"); CHECK(visual.session->text == "abcddefef");
    Fixture ime(directory, "abc"); ime.session->Move({0, 2}); ime.Keys("i"); ime.session->composing = true;
    ime.engine.HandleKey(Escape()); CHECK(ime.session->cursor.column == 2); CHECK(ime.engine.CurrentMode() == Mode::Normal);
    Fixture modifiers(directory, "abc"); modifiers.Keys("i");
    auto modified_escape = Escape(); modified_escape.modifiers.meta = true;
    CHECK(!modifiers.engine.HandleKey(modified_escape)); CHECK(modifiers.engine.CurrentMode() == Mode::Insert);
    modified_escape.modifiers.meta = false; modified_escape.modifiers.shift = true;
    CHECK(modifiers.engine.HandleKey(modified_escape)); CHECK(modifiers.engine.CurrentMode() == Mode::Normal);
    Fixture unknown(directory, "abc"); unknown.Keys("q:"); CHECK(unknown.session->text == "abc");
    huxerui::KeyEvent back; back.key = huxerui::Key::Backspace; CHECK(unknown.engine.HandleKey(back));
    auto shortcut = Key("s"); shortcut.key = huxerui::Key::S; shortcut.modifiers.control = true; CHECK(!unknown.engine.HandleKey(shortcut));
    shortcut.modifiers.control = false; shortcut.modifiers.meta = true; CHECK(!unknown.engine.HandleKey(shortcut));
    auto up = Key("i"); up.type = huxerui::KeyEventType::Up; CHECK(!unknown.engine.HandleKey(up));
    Fixture escape_visual(directory, "abcd"); escape_visual.Keys("vl"); escape_visual.engine.HandleKey(Escape());
    CHECK(escape_visual.session->cursor.column == 1); CHECK(!escape_visual.session->selection);
    huxerui::KeyEvent punctuation; punctuation.key = huxerui::Key::Semicolon;
    CHECK(unknown.engine.HandleKey(punctuation)); CHECK(unknown.session->text == "abc");
    Fixture crlf(directory, "abc\r\ndef"); crlf.Keys("$l"); CHECK(crlf.session->cursor == EditorPosition(0, 2));
    crlf.Keys("j0yyGp"); CHECK(crlf.session->text == "abc\r\ndef\r\ndef");
    crlf.Keys("dd"); CHECK(crlf.session->text == "abc\r\ndef");
    crlf.Keys("o"); CHECK(crlf.session->text == "abc\r\ndef\r\n"); CHECK(crlf.session->cursor == EditorPosition(2, 0));
}
void Lifecycle(const std::filesystem::path& directory) {
    Fixture f(directory, "abc"); f.session->read_only = true;
    f.Keys("xddopiu"); CHECK(f.session->text == "abc"); CHECK(f.session->edits == 0); CHECK(f.engine.CurrentMode() == Mode::Normal);
    CHECK(f.engine.HandleKey(RedoKey())); CHECK(f.session->text == "abc");
    auto second = std::make_shared<FakeSession>("xyz"); VimEngine other(f.config); other.Attach(second);
    other.HandleKey(Key("i")); CHECK(other.CurrentMode() == Mode::Insert); CHECK(f.engine.CurrentMode() == Mode::Normal);
    f.session->alive = false; CHECK(!f.engine.HandleKey(Key("x"))); CHECK(f.engine.Status().empty()); f.engine.Detach();
    other.Detach(); CHECK(second->typing); CHECK(!other.HandleKey(Key("x")));
}
void ModeStatus(const std::filesystem::path& directory) {
    Fixture f(directory, "abc");
    CHECK(f.session->status.size() == 1);
    CHECK(f.session->status.at("mode").text == "NORMAL");
    CHECK(f.session->status.at("mode").side == StatusBarSide::Left);
    CHECK(f.session->status.at("mode").priority == 100);
    CHECK(!f.session->status.at("mode").icon);
    CHECK(f.session->status.at("mode").tooltip.find("Settings") != std::string::npos);
    CHECK(!f.session->status.at("mode").activate);
    CHECK(f.session->status.at("mode").actions.size() == 2);
    CHECK(f.session->status.at("mode").actions[0].text == "Enable Vim mode");
    CHECK(f.session->status.at("mode").actions[0].checked == true);
    CHECK(f.session->status.at("mode").actions[1].checked == false);
    auto other_session = std::make_shared<FakeSession>("xyz"); VimEngine other(f.config); other.Attach(other_session);
    other.HandleKey(Key("i"));
    f.Keys("i"); CHECK(f.session->status.at("mode").text == "INSERT");
    f.engine.HandleKey(Escape()); f.Keys("v"); CHECK(f.session->status.at("mode").text == "VISUAL");
    f.session->InvokeStatus("disable"); CHECK(f.engine.CurrentMode() == Mode::Normal); CHECK(!f.session->selection);
    CHECK(!f.config->Current().enabled); CHECK(f.session->typing);
    CHECK(other_session->typing); CHECK(other.CurrentMode() == Mode::Normal);
    CHECK(other_session->status.at("mode").text == "Vim: OFF");
    CHECK(other_session->status.at("mode").actions[1].checked == true);
    CHECK(f.session->status.at("mode").text == "Vim: OFF");
    CHECK(f.session->status.at("mode").enabled); CHECK(!f.session->status.at("mode").activate);
    CHECK(f.session->status.at("mode").actions[0].checked == false);
    CHECK(f.session->status.at("mode").actions[1].checked == true);
    ConfigStore persisted(directory); CHECK(!persisted.Current().enabled);
    CHECK(!f.engine.HandleKey(Key("x"))); CHECK(f.session->text == "abc");
    f.session->read_only = true; f.session->InvokeStatus("enable");
    CHECK(f.config->Current().enabled); CHECK(f.engine.CurrentMode() == Mode::Normal); CHECK(!f.session->typing);
    CHECK(!other_session->typing); CHECK(other_session->status.at("mode").text == "NORMAL");
    CHECK(other_session->status.at("mode").actions[0].checked == true);
    CHECK(persisted.Reload()); CHECK(persisted.Current().enabled);
    f.session->read_only = false; f.Keys("i"); f.session->composing = true; f.session->InvokeStatus("disable");
    CHECK(f.engine.CurrentMode() == Mode::Normal); CHECK(f.session->cancellations == 1); CHECK(f.session->typing);
    f.session->InvokeStatus("enable"); CHECK(f.session->status.at("mode").text == "NORMAL");
    auto stale = f.session->status.at("mode").actions[1].activate;
    f.engine.Detach(); CHECK(f.session->status.empty()); stale(); CHECK(f.config->Current().enabled);
    auto next = std::make_shared<FakeSession>("xyz"); f.engine.Attach(next); stale(); CHECK(f.config->Current().enabled);
    CHECK(next->status.at("mode").text == "NORMAL");
    std::function<void()> destroyed;
    auto orphan = std::make_shared<FakeSession>("def");
    { VimEngine temporary(f.config); temporary.Attach(orphan); destroyed = orphan->status.at("mode").actions[1].activate; }
    CHECK(orphan->status.empty()); destroyed(); CHECK(orphan->typing); CHECK(f.config->Current().enabled);
    auto detached_callback = next->status.at("mode").actions[1].activate;
    next->alive = false; f.engine.Detach(); detached_callback(); CHECK(f.engine.Status().empty()); CHECK(f.config->Current().enabled);
    const auto blocked = directory / "menu-blocked"; { std::ofstream file(blocked); file << "file"; }
    Fixture failing(blocked, "unchanged"); failing.session->InvokeStatus("disable");
    CHECK(failing.config->Current().enabled); CHECK(failing.engine.CurrentMode() == Mode::Normal); CHECK(!failing.session->typing);
    CHECK(!failing.config->Error().empty());
    CHECK(failing.session->status.at("mode").tooltip.find(failing.config->Error().substr(0, 30)) != std::string::npos);
}
void ConfigObservers(const std::filesystem::path& directory) {
    ConfigStore store(directory / "observers");
    auto owner = std::make_shared<int>(0); auto expired = std::make_shared<int>(0);
    int called = 0;
    const auto removed = store.Subscribe(owner, [&] { CHECK(false); });
    store.Unsubscribe(removed);
    store.Subscribe(expired, [&] { CHECK(false); }); expired.reset();
    std::uint64_t self = 0;
    self = store.Subscribe(owner, [&] { ++called; store.Unsubscribe(self); });
    const auto bad = store.Subscribe(owner, [] { throw std::runtime_error("observer failure"); });
    store.Subscribe(owner, [&] { ++called; });
    CHECK(store.Save(Config::Defaults())); CHECK(called == 2);
    CHECK(store.Save(Config::Defaults())); CHECK(called == 3);
    store.Unsubscribe(bad);
    bool recursive_rejected = false;
    store.Subscribe(owner, [&] { recursive_rejected = !store.Save(store.Current()); });
    CHECK(store.Save(Config::Defaults())); CHECK(recursive_rejected);
}
void Configuration(const std::filesystem::path& directory) {
    const auto path = directory / "config";
    auto store = SharedStore(path); CHECK(store == SharedStore(path)); CHECK(store->Current().enabled);
    auto config = Config::Defaults(); config.keys["left"] = "j"; CHECK(!store->Save(config)); CHECK(store->Current() == Config::Defaults());
    config = Config::Defaults(); config.keys["left"] = "g"; CHECK(!config.Validate().empty());
    config = Config::Defaults(); config.keys["left"] = "dd"; CHECK(!config.Validate().empty());
    config = Config::Defaults(); config.keys["left"] = "2"; CHECK(!config.Validate().empty());
    config = Config::Defaults(); config.keys["left"] = "q"; CHECK(store->Save(config));
    ConfigStore reloaded(path); CHECK(reloaded.Current() == config);
    auto a = std::make_shared<FakeSession>("abc"), b = std::make_shared<FakeSession>("def");
    VimEngine first(store), second(store); first.Attach(a); second.Attach(b);
    first.HandleKey(Key("l")); first.HandleKey(Key("q")); CHECK(a->cursor.column == 0);
    config.enabled = false; CHECK(store->Save(config));
    CHECK(a->typing); CHECK(b->typing);
    CHECK(a->status.at("mode").text == "Vim: OFF"); CHECK(b->status.at("mode").text == "Vim: OFF");
    CHECK(!first.HandleKey(Key("x"))); CHECK(a->typing); CHECK(!second.HandleKey(Key("i"))); CHECK(b->typing);
    config = Config::Defaults(); CHECK(store->Save(config)); CHECK(first.HandleKey(Key("x"))); CHECK(a->text == "bc"); CHECK(!a->typing);
    CHECK(second.HandleKey(Key("i"))); CHECK(second.CurrentMode() == Mode::Insert);
    { std::ofstream malformed(path / "vim.conf"); malformed << "bad-format\n"; }
    CHECK(!store->Reload()); CHECK(store->Current() == Config::Defaults()); CHECK(!store->Error().empty());
    const auto blocked = directory / "blocked"; { std::ofstream file(blocked); file << "file"; }
    ConfigStore failing(blocked); CHECK(!failing.Save(config)); CHECK(!failing.Error().empty());
}
} // namespace
int main() {
    const auto root = std::filesystem::temp_directory_path() / ("freeide-vim-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
    try {
        Motions(root); Unicode(root); Operators(root); OperatorCountAndLineEnd(root); LineSeparators(root);
        Modes(root); Lifecycle(root); ModeStatus(root); ConfigObservers(root); Configuration(root);
        std::cout << "All Vim engine and config tests passed\n";
        CHECK(root.is_absolute() && root.filename().string().starts_with("freeide-vim-tests-"));
        std::filesystem::remove_all(root);
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << "\nTest data: " << root << '\n'; return 1; }
}
