#include <noveltea/active_text.hpp>

#include "text/text_breaks.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace noveltea {

ActiveTextFrame build_active_text_frame(const core::RichTextDocument& document,
                                        const ActiveTextOptions& options)
{
    ActiveTextFrame frame;
    for (const auto& run : document.runs)
        frame.total_glyphs += text::utf8_grapheme_count(run.text);
    const auto reveal = std::clamp(options.reveal_progress, 0.0f, 1.0f);
    double cursor = static_cast<double>(frame.total_glyphs) * reveal;
    if (std::abs(cursor - std::round(cursor)) < 1e-5)
        cursor = std::round(cursor);
    frame.visible_glyphs = static_cast<std::size_t>(std::floor(cursor));

    std::size_t emitted = 0;
    for (std::size_t run_index = 0; run_index < document.runs.size(); ++run_index) {
        if (emitted >= frame.visible_glyphs)
            break;

        const auto& run = document.runs[run_index];
        ActiveTextRunFrame run_frame;
        run_frame.run_index = run_index;
        for (const auto& glyph_text : text::split_utf8_graphemes(run.text)) {
            if (emitted >= frame.visible_glyphs)
                break;
            ActiveTextGlyph glyph;
            glyph.text = glyph_text;
            glyph.run_index = run_index;
            glyph.glyph_index = emitted;
            glyph.run_glyph_index = run_frame.glyphs.size();
            glyph.style = run.style;
            glyph.alpha = static_cast<float>(run.style.color.a) / 255.0f;
            run_frame.glyphs.push_back(std::move(glyph));
            ++emitted;
        }
        if (!run_frame.glyphs.empty()) {
            frame.runs.push_back(std::move(run_frame));
        }
    }

    return frame;
}

} // namespace noveltea
