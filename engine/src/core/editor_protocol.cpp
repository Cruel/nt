#include "noveltea/core/editor_protocol.hpp"

#include "noveltea/core/json_access.hpp"

#include <string>

namespace noveltea::core::editor {

Result<jsoncons::json, Diagnostics>
parse_editor_protocol_document(std::string_view text, const EditorRuntimeProtocolLimits& limits)
{
    if (text.size() > limits.max_document_bytes) {
        return Result<jsoncons::json, Diagnostics>::failure(Diagnostics{Diagnostic{
            .code = "editor_protocol.size_limit", .message = "Document exceeds size limit."}});
    }
    auto document = json_access::parse(text);
    if (!document) {
        return Result<jsoncons::json, Diagnostics>::failure(Diagnostics{Diagnostic{
            .code = "editor_protocol.malformed_json", .message = "Malformed JSON document."}});
    }
    return Result<jsoncons::json, Diagnostics>::success(std::move(*document));
}

} // namespace noveltea::core::editor
