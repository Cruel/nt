#pragma once
#ifndef NOVELTEA_CORE_RICH_TEXT_CODEC_HPP
#define NOVELTEA_CORE_RICH_TEXT_CODEC_HPP

#include "noveltea/core/rich_text.hpp"

#include <jsoncons/json_fwd.hpp>

namespace noveltea::core {

[[nodiscard]] jsoncons::basic_json<char>
encode_rich_text_document(const RichTextDocument& document);
[[nodiscard]] jsoncons::basic_json<char> encode_rich_text_page(const RichTextPage& page);
[[nodiscard]] jsoncons::basic_json<char>
encode_rich_text_timeline_item(const RichTextTimelineItem& item);
[[nodiscard]] bool decode_rich_text_document(const jsoncons::basic_json<char>& value,
                                             RichTextDocument& out);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_RICH_TEXT_CODEC_HPP
