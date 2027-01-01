#pragma once

#include "noveltea/core/runtime_shell_contracts.hpp"
#include "noveltea/runtime_ui_contracts.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Rml {
class Context;
class ElementDocument;
class Event;
} // namespace Rml

namespace noveltea::assets {
class AssetManager;
}

namespace noveltea::ui::rmlui {

class RuntimeUiActionGateway;

enum class RuntimeUiDataModelFieldKind {
    Scalar,
    Object,
    Array,
    DynamicObject,
};

struct RuntimeUiDataModelFieldSchema {
    std::string name;
    RuntimeUiDataModelFieldKind kind = RuntimeUiDataModelFieldKind::Scalar;
    std::string scalar_type;
    std::string type_name;
    bool items_are_scalar = false;
    std::string item_scalar_type;
};

struct RuntimeUiDataModelStructSchema {
    std::string name;
    std::vector<RuntimeUiDataModelFieldSchema> fields;
};

struct RuntimeUiDataModelSchema {
    std::vector<RuntimeUiDataModelFieldSchema> roots;
    std::vector<RuntimeUiDataModelStructSchema> structs;
    std::vector<std::string> callbacks;
};

class RuntimeUiDataModel final {
public:
    using PresentationParentResolver =
        std::function<std::optional<core::LayoutPresentationParent>(Rml::Event&)>;

    explicit RuntimeUiDataModel(RuntimeUiActionGateway& action_gateway,
                                PresentationParentResolver presentation_parent_resolver = {});
    ~RuntimeUiDataModel();

    RuntimeUiDataModel(const RuntimeUiDataModel&) = delete;
    RuntimeUiDataModel& operator=(const RuntimeUiDataModel&) = delete;

    [[nodiscard]] bool attach_context(Rml::Context& context);
    void detach_context(Rml::Context& context);
    void detach_all();

    void set_project(std::string title, std::string subtitle, std::string start_label);
    void set_asset_manager(const assets::AssetManager* assets);
    void refresh_gameplay(const std::string& typed_notification,
                          const core::CompiledProject* project, std::string_view locale);
    void update_history_icons(Rml::ElementDocument* log);
    void clear_gameplay();
    void set_gameplay_ui_hidden(bool hidden);
    void set_vn_playback_state(bool auto_active, bool skip_active, bool seen);
    void set_profile(const std::optional<RuntimeUiProfileValues>& values);
    void set_activity_bounds(Rml::Context& context,
                             const std::optional<core::compiled::NormalizedRect>& bounds);
    void set_hud(Rml::Context& context, const core::PersistableValue* values, bool connected);
    void clear_hud(Rml::Context& context);
    void set_gameplay_notification(const std::string& typed_notification,
                                   const core::TypedRuntimeUIViewState* view);
    void set_shell(const core::RuntimeShellViewState& view,
                   const std::vector<std::string>& thumbnail_urls);
    void clear_shell();

    [[nodiscard]] const RuntimeUiDataModelSchema& registered_schema() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace noveltea::ui::rmlui
