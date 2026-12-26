#pragma once

#include "contracts.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace noveltea::authoring {

// Source-level projections are independent of YAML owner normalization. Offsets
// and locations refer to physical text, never to an expanded effective record.
struct ManagedSourceOccurrence {
    std::string kind; // local, named, plural, select
    std::string source;
    std::string source_path;
    std::string source_revision;
    std::size_t line = 1;
    std::size_t column = 1;
    std::map<std::string, std::string> cases;
    std::optional<std::string> context;
    std::optional<std::string> translator_note;
    bool has_runtime_arguments = false;
    // Nullopt means dynamically computed table keys; an empty vector denotes
    // a statically known empty table (or absent arguments).
    std::optional<std::vector<std::string>> runtime_argument_names;
    bool lua_call = false;
    std::size_t call_start_utf16 = 0;
    std::size_t call_end_utf16 = 0;
    std::size_t member_start_utf16 = 0;
    std::size_t member_end_utf16 = 0;
    std::optional<std::size_t> source_start_utf16;
    std::optional<std::size_t> source_end_utf16;
    std::optional<std::size_t> selector_start_utf16;
    std::optional<std::size_t> selector_end_utf16;
    std::optional<std::size_t> cases_start_utf16;
    std::optional<std::size_t> cases_end_utf16;
    std::optional<std::size_t> runtime_args_start_utf16;
    std::optional<std::size_t> runtime_args_end_utf16;
    std::optional<std::size_t> metadata_start_utf16;
    std::optional<std::size_t> metadata_end_utf16;
    std::optional<std::size_t> rml_open_end_utf16;
    std::optional<std::size_t> rml_content_end_utf16;
};

struct SourceReference {
    std::string kind; // script, template-link, template-use
    std::string target;
    std::size_t line = 1;
    std::size_t column = 1;
};

struct CursorSourceOccurrence {
    std::string name;
    std::size_t line = 1;
    std::size_t column = 1;
};

struct LuaLiteralOccurrence {
    std::string value;
    std::string kind; // quoted or long-bracket
    std::size_t start_utf16 = 0;
    std::size_t end_utf16 = 0;
    std::size_t line = 1;
    std::size_t column = 1;
    std::size_t end_line = 1;
    std::size_t end_column = 1;
};

// Explicit Lua API contracts recognized from native tokens, not a free-text
// regex over comments and strings. Only collected for workbench graph queries.
struct RecognizedSourceReference {
    std::string collection; // scripts, rooms, characters, interactables or cursor
    std::string id;
    std::string recognized_by;
    std::size_t start_utf16 = 0;
    std::size_t end_utf16 = 0;
    std::size_t line = 1;
    std::size_t column = 1;
    std::optional<std::string> expected_text; // exact, unescaped literal inner text
};

// Focused read/draft evidence is separate from ordinary Find Usages. A
// string literal alone is never a capability. Only literal arguments to
// the existing supported query signatures are recorded here.
struct FocusedLuaQuery {
    std::string kind;
    std::string collection;
    std::string id;
    std::string property_id;
};

struct LiteralRoomHook {
    std::string hook;
    std::string selector;
    std::string module;
    std::string export_name;
};

// Closed controller call-position evidence. Images and audio are deliberately
// separate from untyped explicit Asset dependencies.
struct ControllerLuaReference {
    std::string family;
    std::string id;
    std::size_t line = 1;
    std::size_t column = 1;
};

struct ProfileLuaLiteralField;

// Only fully closed literal arguments are certified. Computed expressions
// are left to the typed runtime API. A table constructor is interpreted
// according to the declared State Shape (in particular, an empty table).
struct ProfileLuaLiteral {
    enum class Kind {
        Null,
        Boolean,
        String,
        Integer,
        Number,
        Table
    };
    Kind kind;
    std::vector<ProfileLuaLiteralField> fields;
};

struct ProfileLuaLiteralField {
    std::optional<std::string> key;
    ProfileLuaLiteral value;
};

struct ProfileLuaReference {
    std::string collection;
    std::string id;
    std::optional<ProfileLuaLiteral> assigned_value;
    std::size_t line = 1;
    std::size_t column = 1;
};

struct SourceAnalysis {
    std::string source_path;
    std::string source_revision;
    // Retained for stable managed occurrence fingerprinting; not serialized
    // into the Node addon analysis payload.
    std::string source_text;
    bool complete = true;
    std::vector<Diagnostic> diagnostics;
    std::vector<ManagedSourceOccurrence> messages;
    std::vector<SourceReference> references;
    // Complete native lexical evidence for CLI source usages, including
    // escaped and long-bracket strings. Not part of the Node addon payload.
    std::vector<LuaLiteralOccurrence> lua_literals;
    std::vector<RecognizedSourceReference> recognized_references;
    std::vector<CursorSourceOccurrence> cursors;
    std::vector<FocusedLuaQuery> focused_queries;
    std::vector<LiteralRoomHook> literal_room_hooks;
    std::vector<ControllerLuaReference> controller_references;
    bool controller_requires_spatial_3d = false;
    bool contains_rml_lua = false;
    std::vector<ProfileLuaReference> profile_references;
};

// Certification-only native analyzer. Does not execute scripts, parse a Project
// through TypeScript, or modify the physical source being inspected.
SourceAnalysis analyze_project_text(std::string_view relative_path, std::string_view text,
                                    bool collect_lexical_literals = false);

// The manifest is already structurally admitted. Returns diagnostics with
// physical source provenance; callers attach the owning semantic path.
std::vector<Diagnostic> validate_profile_lua_references(std::string_view manifest_json,
                                                        const SourceAnalysis& source);
} // namespace noveltea::authoring
