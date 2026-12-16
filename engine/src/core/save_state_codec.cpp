#include "noveltea/core/save_state_codec.hpp"
#include "noveltea/core/json_access.hpp"
#include "noveltea/core/utf8_validation.hpp"

#include "save_state_codec/internal.hpp"

#include <cstdint>
#include <utility>

namespace noveltea::core {
namespace {

bool json_strings_are_utf8(const jsoncons::json& value)
{
    if (const auto text = json_access::get<std::string_view>(value))
        return valid_utf8(*text);
    if (value.is_array()) {
        for (const auto& item : value.array_range())
            if (!json_strings_are_utf8(item))
                return false;
    } else if (value.is_object()) {
        for (const auto& item : value.object_range())
            if (!valid_utf8(item.key()) || !json_strings_are_utf8(item.value()))
                return false;
    }
    return true;
}

} // namespace

Result<jsoncons::json, Diagnostics> encode_save_state(const CompiledProject& project,
                                                      const SaveState& save)
{
    return save_state_codec::encode_save_state_impl(project, save);
}

Result<SaveState, Diagnostics> decode_save_state_wire(const jsoncons::json& document,
                                                      std::string source_path)
{
    return save_state_codec::decode_save_state_wire_impl(document, std::move(source_path));
}

Result<void, Diagnostics> validate_save_state(const CompiledProject& project, const SaveState& save,
                                              std::string source_path)
{
    return save_state_codec::validate_save_state_impl(project, save, std::move(source_path));
}

Result<SaveState, Diagnostics> decode_save_state(const CompiledProject& project,
                                                 const jsoncons::json& document,
                                                 std::string source_path)
{
    return save_state_codec::decode_save_state_impl(project, document, std::move(source_path));
}

Result<std::string, Diagnostics> encode_save_state_text(const CompiledProject& project,
                                                        const SaveState& save)
{
    auto encoded = encode_save_state(project, save);
    const auto* document = encoded.value_if();
    if (document == nullptr)
        return Result<std::string, Diagnostics>::failure(encoded.error());
    if (!json_strings_are_utf8(*document))
        return Result<std::string, Diagnostics>::failure(Diagnostics{
            Diagnostic{.code = "save_codec.invalid_utf8",
                       .message = "Save state contains text that is not valid UTF-8."}});
    return Result<std::string, Diagnostics>::success(json_access::dump(*document));
}

Result<SaveState, Diagnostics> decode_save_state_text(const CompiledProject& project,
                                                      std::string_view text,
                                                      std::string source_path)
{
    auto document = json_access::parse(text);
    if (!document)
        return Result<SaveState, Diagnostics>::failure(
            Diagnostics{Diagnostic{.code = "save_codec.malformed_json",
                                   .message = "Save slot does not contain valid JSON.",
                                   .source_path = std::move(source_path)}});
    return decode_save_state(project, *document, std::move(source_path));
}

} // namespace noveltea::core
