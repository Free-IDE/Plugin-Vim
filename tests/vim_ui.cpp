#include "vim_config.h"
#include <freeide_editor.h>
#include <freeide_settings_page.h>
#include <huxerui/huxerui.h>
#include <huxerui/pluginkit.h>
#include <huxerui/testing/ui_test.h>

#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>

namespace {
using namespace huxerui;
using namespace huxerui::testing;
using namespace huxerui::pluginkit;
namespace fs = std::filesystem;

void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Fixture {
    std::unique_ptr<PluginManager> manager;
    std::optional<ExtensionHandle<freeide::plugins::SettingsPage>> page;
    std::optional<TaskScope> tasks;
    std::optional<State<bool>> mounted;
    bool ready = false;
    std::exception_ptr setup_error;
};
Fixture* active = nullptr;
View Root() {
    return Scope([]() -> View {
        if (!active->mounted->Get()) return Text("Settings closed");
        if (!active->page) return Text("Loading settings");
        return (*active->page)->Content();
    });
}

UiSelector Field(std::string value) {
    return UiSelector::AllOf(UiSelector::Type<TextField>(), UiSelector::Value(std::move(value)));
}
void Replace(UiTest& ui, const char* old_value, const char* new_value) {
    auto field = ui.Find(Field(old_value));
    field.Tap();
    // Resolve by focus after editing because its previous value no longer matches.
    ui.Find(UiSelector::AllOf(UiSelector::Type<TextField>(), UiSelector::Focused(true))).ReplaceText(new_value);
}
void ButtonTap(UiTest& ui, const char* label) {
    ui.Find(UiSelector::AllOf(UiSelector::Type<Button>(), UiSelector::Text(label))).Tap();
}
std::string Bytes(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    Check(static_cast<bool>(input), "Persisted configuration must be readable");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
fs::path SavedFile(const fs::path& profile) {
    std::optional<fs::path> result;
    for (const auto& entry : fs::recursive_directory_iterator(profile)) {
        if (entry.path().filename() != "vim.conf") continue;
        Check(!result, "One plugin data configuration must be saved");
        result = entry.path();
    }
    Check(result.has_value(), "Save must write vim.conf in the plugin profile");
    return *result;
}
template<class Predicate>
void AwaitBackground(UiTest& ui, Predicate complete) {
    // Package I/O uses real background threads; virtual-time PumpUntil can
    // exhaust its budget before they receive a scheduler timeslice.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!complete()) {
        Check(std::chrono::steady_clock::now() < deadline, "Timed out awaiting PluginKit background operation");
        ui.Pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
void Close(Fixture& fixture, UiTest& ui) {
    // Unmount callbacks before releasing the native extension handle.
    *fixture.mounted = false;
    ui.Pump();
    fixture.page.reset();
    bool done = false;
    fixture.tasks->Launch([&]() -> Task<void> {
        co_await fixture.manager->Shutdown();
        done = true;
    });
    AwaitBackground(ui, [&] { return done; });
    fixture.manager.reset();
}

template<class Body>
void WithPage(const fs::path& profile, const File& package, bool install, Body body) {
    Fixture fixture;
    active = &fixture;
    const Application application(Root, {.show_debug_overlay = false,
        .application_hooks = {[&](ApplicationContext&) {
            fixture.mounted.emplace(false);
            fixture.tasks = UseApplicationTaskScope();
            fixture.manager = std::make_unique<PluginManager>(File(profile.string()), std::nullopt, *fixture.tasks);
            fixture.manager->RegisterExtensionPoint(freeide::plugins::EditorExtensions);
            fixture.manager->RegisterExtensionPoint(freeide::plugins::SettingsPages);
            fixture.tasks->Launch([&]() -> Task<void> {
                try {
                    if (install) {
                        const auto inspected = co_await fixture.manager->InspectPackage(package);
                        Check(inspected.package.id == "freeide.vim", "Fixture must load the actual Vim package");
                        Check(inspected.approval.has_value(), "Inspected Vim package must be approved for installation");
                        co_await fixture.manager->InstallPackage(package, *inspected.approval,
                            {.mode = ExecutionMode::InProcess});
                    }
                    const auto candidates = fixture.manager->ListExtensions(freeide::plugins::SettingsPages);
                    Check(candidates.size() == 1, "Actual package must contribute one settings page");
                    fixture.page.emplace(fixture.manager->CreateExtension(freeide::plugins::SettingsPages, candidates.front()));
                    *fixture.mounted = true;
                } catch (...) {
                    fixture.setup_error = std::current_exception();
                }
                fixture.ready = true;
            });
        }}});
    // The complete form is visible so every operation uses real pointer routing.
    UiTest ui(application, {.viewport = {1100.0F, 2600.0F}});
    try {
        AwaitBackground(ui, [&] { return fixture.ready; });
        if (fixture.setup_error) std::rethrow_exception(fixture.setup_error);
        ui.Pump();
        body(ui);
    } catch (...) {
        Close(fixture, ui);
        throw;
    }
    Close(fixture, ui);
    active = nullptr;
}

void Settings(const fs::path& profile, const File& package) {
    std::string saved;
    fs::path config;
    WithPage(profile, package, true, [&](UiTest& ui) {
        Check(ui.Find(UiSelector::Text("Vim editing")).Exists(), "Actual SettingsPage content must mount");
        Check(ui.Find(UiSelector::Type<TextField>()).Count() == freeide::vim::Actions().size(),
            "Every configurable action needs an editable field");
        for (const auto& action : freeide::vim::Actions())
            Check(ui.Find(Field(action.key)).Count() == 1, "Each default binding must be displayed");

        Replace(ui, "h", "q");
        ui.Find(UiSelector::Type<Switch>()).Tap();
        ButtonTap(ui, "Save");
        Check(ui.Find(UiSelector::Text("Saved. Open editors now use these settings.")).Exists(),
            "Save must show success through the actual page callback");
        config = SavedFile(profile);
        freeide::vim::ConfigStore disk(config.parent_path());
        Check(disk.Error().empty() && !disk.Current().enabled && disk.Current().keys.at("left") == "q",
            "Binding and enable switch must persist under PluginContext data directory");
        saved = Bytes(config);
        Check(!fs::exists(config.parent_path() / "vim.conf.tmp"), "Successful save must leave no staging file");

        Replace(ui, "q", "j");
        ButtonTap(ui, "Save");
        Check(ui.Find(UiSelector::Text("Duplicate binding: j")).Exists(), "Duplicate binding must show validation error");
        Check(Bytes(config) == saved, "Rejected duplicate must preserve saved bytes");
        ButtonTap(ui, "Reload saved");
        Check(ui.Find(Field("q")).Count() == 1, "Reload must discard invalid form edits");

        Replace(ui, "q", "g");
        ButtonTap(ui, "Save");
        Check(ui.Find(UiSelector::Text("Binding prefix conflict: g / gg")).Exists(),
            "Prefix conflict with gg must show validation error");
        Check(Bytes(config) == saved, "Rejected prefix must preserve saved bytes");
        ButtonTap(ui, "Reset defaults");
        Check(ui.Find(Field("h")).Count() == 1, "Reset defaults must update the editable form");
        Check(Bytes(config) == saved, "Reset defaults must remain unsaved until Save");
        ButtonTap(ui, "Reload saved");
        Check(ui.Find(Field("q")).Count() == 1, "Reload must restore the saved custom binding");
        Check(ui.Find(UiSelector::Text("Loaded saved settings.")).Exists(), "Reload must report success");
    });

    // A fresh manager and page force reconstruction from disk after all views,
    // callbacks, handles, and shared configuration stores from the first UI retire.
    WithPage(profile, package, false, [&](UiTest& ui) {
        Check(ui.Find(Field("q")).Count() == 1 && !ui.Find(Field("h")).Exists(),
            "Custom binding must survive reopening the plugin profile");
        const auto off = UiSemanticSelector::AllOf(UiSemanticSelector::Role(SemanticRole::Switch),
            UiSemanticSelector::Checked(SemanticCheckedState::Unchecked));
        Check(ui.FindSemantics(off).Count() == 1, "Disabled Vim setting must survive reopening");
        ButtonTap(ui, "Reset defaults");
        ButtonTap(ui, "Save");
        freeide::vim::ConfigStore disk(config.parent_path());
        Check(disk.Current() == freeide::vim::Config::Defaults(), "Saved reset must persist all defaults and enabled state");
    });
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) { std::cerr << "usage: vim-ui-tests <actual-plugin-package>\n"; return 2; }
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto profile = fs::temp_directory_path() / ("freeide-vim-ui-" + std::to_string(nonce));
    try {
        Settings(profile, File(argv[1]));
        std::cout << "Actual Vim settings UI: defaults, custom bindings, toggle, validation, reload, reset, profile reopen passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\nUI test profile: " << profile << '\n';
        return 1;
    }
}
