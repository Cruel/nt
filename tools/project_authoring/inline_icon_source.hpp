#pragma once

#include <string_view>

namespace noveltea::authoring {

// Lexically recognize icon operands without linking the graphics-free
// authoring host to the runtime. Rich-text validation owns the full grammar.
template<class Visitor> void visit_inline_icon_ids(std::string_view text, Visitor&& visit)
{
    constexpr std::string_view prefix = "[icon=";
    for (std::size_t cursor = 0; cursor < text.size();) {
        const auto begin = text.find('[', cursor);
        if (begin == text.npos)
            break;
        if (begin + 1 < text.size() && text[begin + 1] == '[') {
            cursor = begin + 2;
            continue;
        }
        const auto end = text.find(']', begin + 1);
        if (end == text.npos)
            break;
        cursor = end + 1;
        if (!text.substr(begin).starts_with(prefix))
            continue;
        auto operand = text.substr(begin + prefix.size(), end - begin - prefix.size());
        const auto start = operand.find_first_not_of(" \t");
        if (start == operand.npos)
            continue;
        operand.remove_prefix(start);
        const auto id = operand.substr(0, operand.find_first_of(" \t"));
        if (!id.empty())
            visit(id, begin + prefix.size() + start);
    }
}

} // namespace noveltea::authoring
