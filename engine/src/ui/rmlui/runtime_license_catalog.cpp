#include "ui/rmlui/runtime_license_catalog.hpp"

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/core/compiled_package_codec.hpp"
#include "noveltea/core/package_export.hpp"
#include "noveltea/core/player_bootstrap.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace noveltea::ui::rmlui {
namespace {

constexpr std::size_t kMaxNoticeBytes = 1024 * 1024;
constexpr std::size_t kMaxNotices = 512;

bool valid_text(std::string_view text)
{
    return !text.empty() && text.size() <= kMaxNoticeBytes &&
           core::ProjectPackageWriter::is_valid_distribution_notice_text(
               std::as_bytes(std::span(text.data(), text.size())));
}

bool valid_engine_text(std::string_view text)
{
    // Original upstream notices can use form feeds as page separators. Preserve
    // their bytes; allow that one control only for engine-owned notices.
    if (text.empty() || text.size() > kMaxNoticeBytes)
        return false;
    std::string normalized(text);
    std::replace(normalized.begin(), normalized.end(), static_cast<char>(12), '\n');
    return valid_text(normalized);
}

std::optional<std::string> read_bounded_text(const assets::AssetManager& assets,
                                             std::string_view path)
{
    auto opened = assets.open(path);
    if (!opened)
        return std::nullopt;
    auto& reader = **opened.value;
    auto size = reader.size();
    if (!size || *size.value > kMaxNoticeBytes)
        return std::nullopt;
    std::string text(static_cast<std::size_t>(*size.value), '\0');
    std::size_t offset = 0;
    while (offset < text.size()) {
        auto read = reader.read(text.data() + offset, text.size() - offset);
        if (!read || *read.value == 0 || *read.value > text.size() - offset)
            return std::nullopt;
        offset += *read.value;
    }
    return text;
}

} // namespace

RuntimeLicenseCatalog RuntimeLicenseCatalog::load(const assets::AssetManager& assets)
{
    RuntimeLicenseCatalog catalog;
    if (auto engine_text = read_bounded_text(assets, "system:/licenses/index.json")) {
        if (auto decoded = core::decode_engine_license_index_json(*engine_text, kMaxNoticeBytes,
                                                                  kMaxNotices)) {
            for (auto& entry : *decoded) {
                catalog.notices.push_back({"engine", std::move(entry.label),
                                           "system:/" + std::move(entry.path),
                                           std::move(entry.sha256), entry.byte_size});
            }
        } else {
            catalog.invalid_inventory = true;
            catalog.notices.clear();
        }
    } else {
        catalog.engine_inventory_missing = !assets.exists("system:/licenses/index.json");
        catalog.invalid_inventory = !catalog.engine_inventory_missing;
    }
    if (auto project_text = read_bounded_text(assets, "project:/licenses/index.json")) {
        if (auto decoded = core::decode_project_notice_index_json(*project_text, kMaxNotices)) {
            for (auto& entry : *decoded) {
                catalog.notices.push_back({"project", std::move(entry.display_name),
                                           "project:/" + std::move(entry.path),
                                           std::move(entry.sha256), 0});
            }
        } else {
            catalog.invalid_inventory = true;
        }
    } else if (assets.exists("project:/licenses/index.json")) {
        catalog.invalid_inventory = true;
    }
    // A display name is advisory. Distinct Project files with the same label must remain
    // identifiable without authors having to rename their original notice files.
    std::map<std::string, std::size_t> project_label_counts;
    for (const auto& notice : catalog.notices)
        if (notice.group == "project")
            ++project_label_counts[notice.label];
    for (auto& notice : catalog.notices)
        if (notice.group == "project" && project_label_counts[notice.label] > 1)
            notice.label +=
                " (" + notice.path.substr(std::string("project:/licenses/").size()) + ")";
    std::stable_sort(catalog.notices.begin(), catalog.notices.end(),
                     [](const auto& a, const auto& b) {
                         if (a.group != b.group)
                             return a.group == "engine";
                         if (a.label != b.label)
                             return a.label < b.label;
                         return a.path < b.path;
                     });
    return catalog;
}

std::optional<std::string> RuntimeLicenseCatalog::read_notice(const assets::AssetManager& assets,
                                                              std::size_t index) const
{
    if (index >= notices.size())
        return std::nullopt;
    const auto& notice = notices[index];
    auto text = read_bounded_text(assets, notice.path);
    if (!text)
        return std::nullopt;
    const bool content_valid =
        notice.group == "engine" ? valid_engine_text(*text) : valid_text(*text);
    if (!content_valid || (notice.byte_size != 0 && notice.byte_size != text->size()) ||
        core::sha256_hex(std::as_bytes(std::span(text->data(), text->size()))) != notice.sha256)
        return std::nullopt;
    return text;
}

} // namespace noveltea::ui::rmlui
