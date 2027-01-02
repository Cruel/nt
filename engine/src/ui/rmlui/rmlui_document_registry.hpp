#pragma once

#include "ui/rmlui/rmlui_lifecycle.hpp"

#include <RmlUi/Core/Property.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Rml {
class Context;
class Element;
class ElementDocument;
class EventListener;
} // namespace Rml

namespace noveltea {

namespace presentation {
enum class RuntimeLayoutBuiltinDocument : std::uint8_t;
} // namespace presentation

namespace ui::rmlui {

inline constexpr char kRuntimeTitleDocumentId[] = "runtime_title";
inline constexpr char kRuntimeGameDocumentId[] = "runtime_game";
inline constexpr char kRuntimePauseMenuDocumentId[] = "runtime_pause_menu";
inline constexpr char kRuntimeSaveMenuDocumentId[] = "runtime_save_menu";
inline constexpr char kRuntimeLoadMenuDocumentId[] = "runtime_load_menu";
inline constexpr char kRuntimeSettingsMenuDocumentId[] = "runtime_settings_menu";
inline constexpr char kRuntimeTextLogDocumentId[] = "runtime_text_log";
inline constexpr char kRuntimeModalDocumentId[] = "runtime_modal";
inline constexpr char kRuntimeCommandBuilderDocumentId[] = "runtime_command_builder";
inline constexpr char kRuntimeSceneTextDocumentId[] = "runtime_scene_text";
inline constexpr char kRuntimeSceneChoiceDocumentId[] = "runtime_scene_choice";
inline constexpr char kRuntimeDialogueDocumentId[] = "runtime_dialogue";
inline constexpr char kRuntimeLicensesDocumentId[] = "runtime_licenses";
inline constexpr char kRuntimeInventoryDocumentId[] = "runtime_inventory";
inline constexpr char kRuntimeVerbMenuDocumentId[] = "runtime_verb_menu";

class RmlUiHost;

class RmlUiDocumentRegistry final {
public:
    using ContextKey = LifecycleContextKey;

    explicit RmlUiDocumentRegistry(RmlUiHost& host);
    ~RmlUiDocumentRegistry();

    RmlUiDocumentRegistry(const RmlUiDocumentRegistry&) = delete;
    RmlUiDocumentRegistry& operator=(const RmlUiDocumentRegistry&) = delete;

    [[nodiscard]] static ContextKey default_context_key() noexcept;
    [[nodiscard]] static std::string_view
    builtin_document_id(presentation::RuntimeLayoutBuiltinDocument document) noexcept;

    void set_runtime_input_listener(Rml::EventListener* listener) noexcept;

    [[nodiscard]] bool load_path(const std::string& id, const std::string& path, bool show,
                                 ContextKey context = default_context_key(),
                                 bool runtime_input = false);
    [[nodiscard]] bool load_memory(const std::string& id, const std::string& rml,
                                   const std::string& source_url, bool show,
                                   ContextKey context = default_context_key(),
                                   bool runtime_input = false);
    [[nodiscard]] bool load_builtin(presentation::RuntimeLayoutBuiltinDocument document,
                                    const std::string& runtime_document_path, bool show,
                                    ContextKey context = default_context_key(),
                                    const std::string& id = {});
    [[nodiscard]] bool recreate_in_context(const std::string& id, ContextKey context);
    [[nodiscard]] bool reload_all();
    [[nodiscard]] bool unload(const std::string& id);
    [[nodiscard]] bool set_runtime_input(const std::string& id, bool enabled);
    void clear();

    [[nodiscard]] bool show(const std::string& id);
    [[nodiscard]] bool hide(const std::string& id);
    // Presentation-only suppression; never dispatches authored Show/Hide events.
    void set_suppressed(const std::string& id, bool suppressed);
    [[nodiscard]] bool set_opacity(const std::string& id, float opacity);
    [[nodiscard]] bool apply_order(const std::vector<std::string>& ordered_document_ids);

    [[nodiscard]] Rml::ElementDocument* document(const std::string& id) const noexcept;
    [[nodiscard]] std::uint64_t document_instance_id(const std::string& id) const noexcept;
    [[nodiscard]] std::optional<std::string>
    document_id(const Rml::ElementDocument* document) const;
    [[nodiscard]] Rml::Element* element(const std::string& document_id,
                                        const std::string& element_id) const noexcept;
    [[nodiscard]] Rml::Context* document_context(const std::string& id) const noexcept;
    [[nodiscard]] ContextKey context_key_or_default(const std::string& id) const noexcept;
    [[nodiscard]] bool has_document(const std::string& id) const noexcept;
    [[nodiscard]] bool has_visible_document(Rml::Context* context) const noexcept;
    void for_each_document(const std::function<void(Rml::ElementDocument&)>& visitor) const;

    [[nodiscard]] std::uintptr_t add_event_listener(const std::string& document_id,
                                                    const std::string& element_id,
                                                    const std::string& event,
                                                    std::function<void()> callback);
    [[nodiscard]] bool remove_event_listener(std::uintptr_t listener_id);
    [[nodiscard]] bool has_event_listener(const Rml::Element& element,
                                          std::string_view event) const noexcept;

    void set_virtual_file(std::string path, std::string contents);
    void clear_virtual_files();

private:
    struct DocumentSource {
        std::string path;
        std::optional<std::string> memory_rml;
    };

    struct DocumentRecord {
        Rml::ElementDocument* document = nullptr;
        std::uint64_t instance_id = 0;
        DocumentSource source;
        ContextKey context = default_context_key();
        bool runtime_input = false;
        struct Suppression {
            std::optional<Rml::Property> display;
            bool visible = false;
        };
        std::optional<Suppression> suppression = std::nullopt;
    };

    static void suppress(DocumentRecord& record);
    static void unsuppress(DocumentRecord& record);

    class CallbackListener;
    struct BaselineStyles;
    struct ListenerRecord {
        std::string document_id;
        std::string element_id;
        Rml::Element* element = nullptr;
        std::string event;
        std::unique_ptr<CallbackListener> listener;
    };

    [[nodiscard]] Rml::ElementDocument* instantiate(const DocumentSource& source,
                                                    ContextKey context) const;
    [[nodiscard]] bool replace(const std::string& id, DocumentSource source, bool show,
                               ContextKey context, bool runtime_input);
    void remember_order(const std::string& id);
    [[nodiscard]] std::vector<std::string> recreation_order() const;
    void restore_order();
    void attach_runtime_input(DocumentRecord& record);
    void detach_runtime_input(DocumentRecord& record);
    void detach_custom_listeners(const std::string& document_id, bool erase_records);
    void retire(DocumentRecord& record);

    RmlUiHost& m_host;
    std::unique_ptr<BaselineStyles> m_baseline_styles;
    Rml::EventListener* m_runtime_input_listener = nullptr;
    std::unordered_map<std::string, DocumentRecord> m_documents;
    std::vector<std::string> m_ordered_document_ids;
    std::unordered_map<std::uintptr_t, ListenerRecord> m_listeners;
    std::uintptr_t m_next_listener_id = 1;
    std::uint64_t m_next_document_instance_id = 1;
};

} // namespace ui::rmlui
} // namespace noveltea
