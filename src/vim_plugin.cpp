#include "vim_engine.h"
#include <freeide_settings_page.h>
#include <huxerui/pluginkit/plugin.h>
#include <huxerui/huxerui.h>
#include <filesystem>
#include <string_view>
#include <vector>

static_assert(std::string_view(huxerui::pluginkit::detail::CppAbi) == FREEIDE_EXPECTED_PLUGIN_ABI,
    "Build with the configuration and C++ ABI of the selected FreeIDE SDK");

namespace freeide::vim {
namespace {
std::shared_ptr<ConfigStore> Store(const huxerui::pluginkit::PluginContext& context) {
    const auto& path = context.DataDirectory().Path();
    return SharedStore(std::filesystem::path(std::u8string(path.begin(), path.end())));
}
class VimExtension final : public plugins::EditorExtension {
public:
    explicit VimExtension(const huxerui::pluginkit::PluginContext& context) : engine_(Store(context)) {}
    void Attach(std::shared_ptr<plugins::EditorSession> session) override { engine_.Attach(std::move(session)); }
    bool HandleKey(const huxerui::KeyEvent& event) override { return engine_.HandleKey(event); }
    std::string Status() const override { return engine_.Status(); }
    void Detach() noexcept override { engine_.Detach(); }
private:
    VimEngine engine_;
};
struct SettingsModel {
    std::shared_ptr<ConfigStore> store;
    huxerui::State<bool> enabled{true};
    std::vector<huxerui::State<huxerui::TextEditingValue>> fields;
    huxerui::State<std::string> message{std::string{}};
    explicit SettingsModel(std::shared_ptr<ConfigStore> value) : store(std::move(value)) {
        for (const auto& action : Actions()) fields.emplace_back(huxerui::TextEditingValue::FromText(store->Current().keys.at(action.id)));
        enabled = store->Current().enabled;
        message = store->Error();
    }
    void Load(const Config& config) {
        enabled = config.enabled;
        for (std::size_t i = 0; i < Actions().size(); ++i) fields[i] = huxerui::TextEditingValue::FromText(config.keys.at(Actions()[i].id));
    }
    void Save() {
        Config config; config.enabled = enabled.Get();
        for (std::size_t i = 0; i < Actions().size(); ++i) config.keys[Actions()[i].id] = fields[i].Get().text;
        message = store->Save(config) ? "Saved. Open editors now use these settings." : store->Error();
    }
};
class VimSettings final : public plugins::SettingsPage {
public:
    explicit VimSettings(const huxerui::pluginkit::PluginContext& context) : model_(std::make_shared<SettingsModel>(Store(context))) {}
    huxerui::View Content() override {
        using namespace huxerui;
        const auto model = model_;
        return Scope([model] {
            std::vector<View> children;
            children.emplace_back(Text("Vim editing"));
            children.emplace_back(Switch(model->enabled.Get()).OnChanged([model](bool enabled) { model->enabled = enabled; }));
            children.emplace_back(Text("Enable Vim (default on). Save applies immediately to every open editor."));
            children.emplace_back(Text("Bindings: one ASCII character, repeated character (gg), or <C-r>. Escape and counts are fixed; 0 stays line start. Delete/yank repeat their assigned key for lines. Duplicate and prefix conflicts are rejected."));
            for (std::size_t i = 0; i < Actions().size(); ++i) {
                const auto field = model->fields[i];
                children.emplace_back(TextField(field).Label(Actions()[i].label)
                    .OnChanged([field](const TextEditingValue& value) mutable { field = value; }));
            }
            children.emplace_back(Row{
                Button("Save").OnClick([model] { model->Save(); }),
                Button("Reset defaults").OnClick([model] {
                    model->Load(Config::Defaults()); model->message = "Defaults restored in this form. Save to apply.";
                }),
                Button("Reload saved").OnClick([model] {
                    if (model->store->Reload()) { model->Load(model->store->Current()); model->message = "Loaded saved settings."; }
                    else model->message = model->store->Error();
                })
            }.With(Spacing(8.0F)));
            children.emplace_back(Text(model->message.Get()));
            return ScrollView(Column(std::move(children)).With(Padding(16.0F), Spacing(10.0F), CrossAlign(CrossAxisAlignment::Stretch)));
        });
    }
private:
    std::shared_ptr<SettingsModel> model_;
};
constexpr auto EditorFactory = huxerui::pluginkit::BindExtension<plugins::EditorExtension, VimExtension>(plugins::EditorExtensions);
constexpr auto SettingsFactory = huxerui::pluginkit::BindExtension<plugins::SettingsPage, VimSettings>(plugins::SettingsPages);
} // namespace
} // namespace freeide::vim
HPK_EXPORT_PLUGIN(nullptr, nullptr, freeide::vim::EditorFactory, freeide::vim::SettingsFactory)
