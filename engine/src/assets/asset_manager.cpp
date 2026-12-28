#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_request_orchestrator.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/data_asset_codec.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/core/typography.hpp"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <array>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <span>
#include <sstream>
#include <system_error>
#include <utility>

namespace noveltea::assets {

FontAssetConfig project_font_config(const core::CompiledProject& project, std::string_view locale)
{
    FontAssetConfig config;
    const auto& typography = project.typography();
    for (const auto& definition : project.localization().locales)
        if (auto resolved = core::compiled::resolve_typography(typography, project.localization(),
                                                               definition.locale, std::nullopt))
            config.locale_styles.emplace(definition.locale, std::move(resolved).value());
    for (const auto& definition : project.localization().locales)
        for (const auto& [id, style] : typography.styles)
            if (auto resolved = core::compiled::resolve_typography(
                    typography, project.localization(), definition.locale, id))
                config.named_styles[definition.locale].emplace(id.text(),
                                                               std::move(resolved).value());
    config.select_locale(std::string(locale));
    for (const auto& id : typography.fallback_font_stack)
        config.fallback_aliases.push_back(id.text());
    // Only Text Style sampler overrides use this table. Resolve the authored
    // IDs exactly as the locale-specific mandatory dependency index does.
    const auto add_style_textures = [&](const std::string& style_locale,
                                        const core::compiled::ResolvedTypography& style) {
        if (!style.material)
            return;
        auto& sources = config.locale_text_texture_sources[style_locale];
        for (const auto& texture : style.material->textures) {
            if (sources.contains(texture.source.text()))
                continue;
            if (const auto* resolved = project.resolve_asset(texture.source, style_locale);
                resolved && resolved->kind == core::compiled::AssetKind::Image &&
                resolved->sampling)
                sources.emplace(
                    texture.source.text(),
                    std::pair{"project:/" + resolved->path,
                              *resolved->sampling == core::compiled::ImageSampling::Nearest
                                  ? MaterialTextureSampler::ClampNearest
                                  : MaterialTextureSampler::ClampLinear});
        }
    };
    for (const auto& [style_locale, style] : config.locale_styles)
        add_style_textures(style_locale, style);
    for (const auto& [style_locale, styles] : config.named_styles)
        for (const auto& [_, style] : styles)
            add_style_textures(style_locale, style);
    // Layout dependencies still use font Asset aliases; ActiveText uses Font Families.
    for (const auto& asset : project.assets()) {
        if (asset.kind != core::compiled::AssetKind::Font || asset.id.text() == "sys")
            continue;
        const auto id = core::FontFamilyId::create(asset.id.text());
        if (id && typography.font_families.contains(id.value()))
            continue;
        config.families.push_back({.alias = asset.id.text(),
                                   .regular = FontDesc{.asset_path = "project:/" + asset.path},
                                   .bold = std::nullopt,
                                   .italic = std::nullopt,
                                   .bold_italic = std::nullopt});
    }
    const auto face = [&](const std::optional<core::AssetId>& id) -> std::optional<FontDesc> {
        if (id)
            if (const auto* asset = project.find_asset(*id))
                return FontDesc{.asset_path = "project:/" + asset->path};
        return std::nullopt;
    };
    for (const auto& [id, family] : typography.font_families) {
        if (const auto regular = face(family.regular))
            config.families.push_back({.alias = id.text(),
                                       .regular = *regular,
                                       .bold = face(family.bold),
                                       .italic = face(family.italic),
                                       .bold_italic = face(family.bold_italic),
                                       .synthetic_styles = family.synthetic_styles});
    }
    for (const auto& definition : project.localization().locales) {
        LocaleFontStackAssetConfig stack{.locale = definition.locale, .aliases = {}};
        for (const auto& id : definition.font_stack)
            stack.aliases.push_back(id.text());
        config.locale_fallbacks.push_back(std::move(stack));
    }
    return config;
}
namespace {

std::string filesystem_path_to_utf8(const std::filesystem::path& path)
{
    const auto encoded = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(encoded.data()), encoded.size());
}

bool valid_namespace(std::string_view value)
{
    if (value.empty())
        return false;
    return std::all_of(value.begin(), value.end(), [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
    });
}

AssetSourceError source_error(std::string_view code, std::string message, const AssetPath& path,
                              std::string source_description)
{
    return AssetSourceError{.code = std::string(code),
                            .message = std::move(message),
                            .logical_path = path,
                            .source_description = std::move(source_description)};
}

template<class T>
AssetResult<T> source_fail(std::string_view code, std::string message, const AssetPath& path,
                           std::string source_description)
{
    return {std::nullopt,
            source_error(code, std::move(message), path, std::move(source_description))};
}

template<class T> AssetLoadResult<T> load_fail(std::string message)
{
    return {std::nullopt, std::move(message)};
}

FontAssetRequest canonical_font_source_request(const FontAssetRequest& request,
                                               const FontAssetConfig& config)
{
    auto resolved = request;
    if (resolved.alias.empty())
        resolved.alias = config.default_alias;
    if (resolved.alias == kSystemFontDisplayName || resolved.alias == "runtime-ui")
        resolved.alias = std::string(kSystemFontAlias);
    return resolved;
}

std::optional<std::uint64_t> seek_target(std::uint64_t current, std::uint64_t size,
                                         std::int64_t offset, AssetSeekOrigin origin)
{
    std::uint64_t base = 0;
    switch (origin) {
    case AssetSeekOrigin::Begin:
        break;
    case AssetSeekOrigin::Current:
        base = current;
        break;
    case AssetSeekOrigin::End:
        base = size;
        break;
    }

    std::uint64_t target = base;
    if (offset < 0) {
        const auto magnitude = static_cast<std::uint64_t>(-(offset + 1)) + 1u;
        if (magnitude > base)
            return std::nullopt;
        target -= magnitude;
    } else {
        const auto magnitude = static_cast<std::uint64_t>(offset);
        if (magnitude > std::numeric_limits<std::uint64_t>::max() - base)
            return std::nullopt;
        target += magnitude;
    }
    if (target > size)
        return std::nullopt;
    return target;
}

class MemoryReader final : public AssetReader {
public:
    MemoryReader(AssetBytes bytes, AssetPath path, std::string source_description)
        : m_bytes(std::move(bytes)), m_path(std::move(path)),
          m_source_description(std::move(source_description))
    {
    }

    AssetResult<std::size_t> read(void* buffer, std::size_t bytes) noexcept override
    {
        if (bytes > 0 && !buffer) {
            return source_fail<std::size_t>(asset_source_error_code::read_failed,
                                            "memory reader received a null destination", m_path,
                                            m_source_description);
        }
        const std::size_t remaining = m_bytes.size() - m_pos;
        const std::size_t count = std::min(bytes, remaining);
        if (count > 0) {
            std::memcpy(buffer, m_bytes.data() + m_pos, count);
            m_pos += count;
        }
        return {count, {}};
    }

    AssetResult<void> seek(std::int64_t offset, AssetSeekOrigin origin) noexcept override
    {
        const auto next = seek_target(m_pos, m_bytes.size(), offset, origin);
        if (!next) {
            return {false, source_error(asset_source_error_code::seek_failed,
                                        "memory reader seek is outside the entry", m_path,
                                        m_source_description)};
        }
        m_pos = static_cast<std::size_t>(*next);
        return {true, {}};
    }

    AssetResult<std::uint64_t> tell() const noexcept override { return {m_pos, {}}; }
    AssetResult<std::uint64_t> size() const noexcept override { return {m_bytes.size(), {}}; }

private:
    AssetBytes m_bytes;
    AssetPath m_path;
    std::string m_source_description;
    std::size_t m_pos = 0;
};

class FileReader final : public AssetReader {
public:
    FileReader(std::filesystem::path path, AssetPath logical_path, std::string source_description)
        : m_stream(path, std::ios::binary), m_native_path(std::move(path)),
          m_path(std::move(logical_path)), m_source_description(std::move(source_description))
    {
        if (m_stream) {
            m_stream.seekg(0, std::ios::end);
            const auto end = m_stream.tellg();
            if (end >= 0) {
                m_size = static_cast<std::uint64_t>(end);
            }
            m_stream.seekg(0, std::ios::beg);
        }
    }

    [[nodiscard]] bool valid() const { return m_stream.good() && m_size.has_value(); }

    AssetResult<std::size_t> read(void* buffer, std::size_t bytes) noexcept override
    {
        if (bytes > 0 && !buffer) {
            return source_fail<std::size_t>(asset_source_error_code::read_failed,
                                            "file reader received a null destination", m_path,
                                            m_source_description);
        }
        if (bytes > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
            return source_fail<std::size_t>(asset_source_error_code::read_failed,
                                            "file reader request exceeds stream limits", m_path,
                                            m_source_description);
        }
        m_stream.read(static_cast<char*>(buffer), static_cast<std::streamsize>(bytes));
        const auto count = static_cast<std::size_t>(m_stream.gcount());
        if (m_stream.bad()) {
            return source_fail<std::size_t>(asset_source_error_code::read_failed,
                                            "file reader failed while reading", m_path,
                                            m_source_description);
        }
        if (m_stream.eof()) {
            m_stream.clear();
        } else if (m_stream.fail()) {
            return source_fail<std::size_t>(asset_source_error_code::read_failed,
                                            "file reader failed while reading", m_path,
                                            m_source_description);
        }
        return {count, {}};
    }

    AssetResult<void> seek(std::int64_t offset, AssetSeekOrigin origin) noexcept override
    {
        const auto current = tell();
        if (!current)
            return {false, current.error};
        if (!m_size) {
            return {false, source_error(asset_source_error_code::seek_failed,
                                        "file reader cannot seek without a known size", m_path,
                                        m_source_description)};
        }
        const auto target = seek_target(*current.value, *m_size, offset, origin);
        if (!target)
            return {false, source_error(asset_source_error_code::seek_failed,
                                        "file reader seek is outside the entry", m_path,
                                        m_source_description)};
        m_stream.clear();
        m_stream.seekg(static_cast<std::streamoff>(*target), std::ios::beg);
        if (m_stream.fail())
            return {false, source_error(asset_source_error_code::seek_failed,
                                        "file reader seek failed", m_path, m_source_description)};
        return {true, {}};
    }

    AssetResult<std::uint64_t> tell() const noexcept override
    {
        auto& stream = const_cast<std::ifstream&>(m_stream);
        const auto pos = stream.tellg();
        if (pos < 0)
            return source_fail<std::uint64_t>(asset_source_error_code::read_failed,
                                              "file reader could not report its position", m_path,
                                              m_source_description);
        return {static_cast<std::uint64_t>(pos), {}};
    }

    AssetResult<std::uint64_t> size() const noexcept override
    {
        if (!m_size)
            return source_fail<std::uint64_t>(asset_source_error_code::read_failed,
                                              "file reader could not determine entry size", m_path,
                                              m_source_description);
        return {*m_size, {}};
    }

    [[nodiscard]] std::optional<std::filesystem::path> native_path() const override
    {
        return m_native_path;
    }

private:
    mutable std::ifstream m_stream;
    std::filesystem::path m_native_path;
    AssetPath m_path;
    std::string m_source_description;
    std::optional<std::uint64_t> m_size;
};

class SdlReader final : public AssetReader {
public:
    SdlReader(SDL_IOStream* stream, AssetPath path, std::string source_description)
        : m_stream(stream), m_path(std::move(path)),
          m_source_description(std::move(source_description))
    {
        const Sint64 current = SDL_TellIO(m_stream);
        const Sint64 end = SDL_SeekIO(m_stream, 0, SDL_IO_SEEK_END);
        if (end >= 0) {
            m_size = static_cast<std::uint64_t>(end);
        }
        SDL_SeekIO(m_stream, current >= 0 ? current : 0, SDL_IO_SEEK_SET);
    }

    ~SdlReader() override
    {
        if (m_stream) {
            SDL_CloseIO(m_stream);
        }
    }

    AssetResult<std::size_t> read(void* buffer, std::size_t bytes) noexcept override
    {
        if (bytes > 0 && !buffer)
            return source_fail<std::size_t>(asset_source_error_code::read_failed,
                                            "SDL reader received a null destination", m_path,
                                            m_source_description);
        const auto count = SDL_ReadIO(m_stream, buffer, bytes);
        if (count < bytes && SDL_GetIOStatus(m_stream) == SDL_IO_STATUS_ERROR)
            return source_fail<std::size_t>(asset_source_error_code::read_failed,
                                            "SDL reader failed: " + std::string(SDL_GetError()),
                                            m_path, m_source_description);
        return {count, {}};
    }

    AssetResult<void> seek(std::int64_t offset, AssetSeekOrigin origin) noexcept override
    {
        SDL_IOWhence whence = SDL_IO_SEEK_SET;
        if (origin == AssetSeekOrigin::Current) {
            whence = SDL_IO_SEEK_CUR;
        } else if (origin == AssetSeekOrigin::End) {
            whence = SDL_IO_SEEK_END;
        }
        if (SDL_SeekIO(m_stream, offset, whence) < 0)
            return {false, source_error(asset_source_error_code::seek_failed,
                                        "SDL reader seek failed: " + std::string(SDL_GetError()),
                                        m_path, m_source_description)};
        return {true, {}};
    }

    AssetResult<std::uint64_t> tell() const noexcept override
    {
        const Sint64 pos = SDL_TellIO(m_stream);
        if (pos < 0)
            return source_fail<std::uint64_t>(asset_source_error_code::read_failed,
                                              "SDL reader could not report its position: " +
                                                  std::string(SDL_GetError()),
                                              m_path, m_source_description);
        return {static_cast<std::uint64_t>(pos), {}};
    }

    AssetResult<std::uint64_t> size() const noexcept override
    {
        if (!m_size)
            return source_fail<std::uint64_t>(asset_source_error_code::read_failed,
                                              "SDL reader could not determine entry size", m_path,
                                              m_source_description);
        return {*m_size, {}};
    }

private:
    SDL_IOStream* m_stream = nullptr;
    AssetPath m_path;
    std::string m_source_description;
    std::optional<std::uint64_t> m_size;
};

} // namespace

struct AssetManager::AsyncState {
    AsyncState(jobs::JobExecutor& executor, std::shared_ptr<AssetResidencyManager> residency,
               core::AssetTelemetrySink* telemetry)
        : residency(std::move(residency)), telemetry(telemetry),
          fonts(executor, this->residency, telemetry, [this] { progress_wakeup_requested = true; }),
          textures(executor, this->residency, telemetry,
                   [this] { progress_wakeup_requested = true; }),
          models(executor, this->residency, telemetry,
                 [this] { progress_wakeup_requested = true; }),
          hotspot_masks(executor, this->residency, telemetry,
                        [this] { progress_wakeup_requested = true; }),
          shaders(executor, this->residency, telemetry,
                  [this] { progress_wakeup_requested = true; }),
          materials(executor, this->residency, telemetry,
                    [this] { progress_wakeup_requested = true; }),
          audio(executor, this->residency, telemetry, [this] { progress_wakeup_requested = true; })
    {
    }

    void invalidate_generation_on_owner(AssetSourceGeneration generation) noexcept
    {
        fonts.invalidate_generation_on_owner(generation);
        textures.invalidate_generation_on_owner(generation);
        models.invalidate_generation_on_owner(generation);
        hotspot_masks.invalidate_generation_on_owner(generation);
        shaders.invalidate_generation_on_owner(generation);
        materials.invalidate_generation_on_owner(generation);
        audio.invalidate_generation_on_owner(generation);
    }

    std::size_t retry_deferred_on_owner() noexcept
    {
        return fonts.retry_deferred_on_owner() + textures.retry_deferred_on_owner() +
               models.retry_deferred_on_owner() + hotspot_masks.retry_deferred_on_owner() +
               shaders.retry_deferred_on_owner() + materials.retry_deferred_on_owner() +
               audio.retry_deferred_on_owner();
    }

    [[nodiscard]] AssetRequestProgress progress_on_owner() const noexcept
    {
        AssetRequestProgress result;
        const auto merge = [&](const AssetRequestProgress& current) {
            result.blocking = result.blocking || current.blocking;
            result.background = result.background || current.background;
            result.deferred_request = result.deferred_request || current.deferred_request;
        };
        merge(fonts.progress_on_owner());
        merge(textures.progress_on_owner());
        merge(models.progress_on_owner());
        merge(hotspot_masks.progress_on_owner());
        merge(shaders.progress_on_owner());
        merge(materials.progress_on_owner());
        merge(audio.progress_on_owner());
        return result;
    }

    std::size_t retry_deferred_requests_on_owner() noexcept
    {
        return fonts.retry_deferred_requests_on_owner() +
               textures.retry_deferred_requests_on_owner() +
               models.retry_deferred_requests_on_owner() +
               hotspot_masks.retry_deferred_requests_on_owner() +
               shaders.retry_deferred_requests_on_owner() +
               materials.retry_deferred_requests_on_owner() +
               audio.retry_deferred_requests_on_owner();
    }

    [[nodiscard]] bool consume_progress_wakeup_on_owner() noexcept
    {
        const bool requested = progress_wakeup_requested;
        progress_wakeup_requested = false;
        return requested;
    }

    std::shared_ptr<AssetResidencyManager> residency;
    core::AssetTelemetrySink* telemetry = nullptr;
    bool progress_wakeup_requested = false;
    AssetRequestOrchestrator<FontAsset> fonts;
    AssetRequestOrchestrator<TextureAsset> textures;
    AssetRequestOrchestrator<ModelAsset> models;
    AssetRequestOrchestrator<HotspotMaskAsset> hotspot_masks;
    AssetRequestOrchestrator<ShaderProgramAsset> shaders;
    AssetRequestOrchestrator<MaterialAsset> materials;
    AssetRequestOrchestrator<AudioAsset> audio;
};

struct PublicationSlot {
    std::optional<StructuredAssetLeaseSet> candidate;
    std::optional<StructuredAssetLeaseSet> published;
    std::optional<StructuredAssetLeaseSet> previous_published;
};

struct AssetManager::LeaseState {
    std::array<PublicationSlot, 2> scopes;
    std::optional<StructuredAssetLeaseSet> supplemental;

    [[nodiscard]] PublicationSlot& slot(AssetLeaseLookupScope scope) noexcept
    {
        return scopes[scope == AssetLeaseLookupScope::FocusedPreview ? 1u : 0u];
    }

    [[nodiscard]] const PublicationSlot& slot(AssetLeaseLookupScope scope) const noexcept
    {
        return scopes[scope == AssetLeaseLookupScope::FocusedPreview ? 1u : 0u];
    }
};

AssetManager::AssetManager() : m_leases(std::make_unique<LeaseState>())
{
    const auto generation = allocate_asset_source_generation();
    if (generation)
        m_source_generation = *generation;
}

AssetManager::~AssetManager() = default;
AssetManager::AssetManager(AssetManager&&) noexcept = default;
AssetManager& AssetManager::operator=(AssetManager&&) noexcept = default;

AssetProgressUrgency AssetManager::asset_progress_urgency_on_owner() const noexcept
{
    if (m_async == nullptr)
        return AssetProgressUrgency::Idle;
    const auto progress = m_async->progress_on_owner();
    if (progress.blocking)
        return AssetProgressUrgency::Blocking;
    if (progress.background)
        return AssetProgressUrgency::Background;
    return AssetProgressUrgency::Idle;
}

void AssetManager::service_asset_progress_on_owner() noexcept
{
    if (m_async == nullptr)
        return;
    if (m_async->consume_progress_wakeup_on_owner()) {
        (void)m_async->retry_deferred_on_owner();
        return;
    }
    if (!m_async->progress_on_owner().deferred_request)
        return;
    (void)m_async->retry_deferred_requests_on_owner();
}

AssetPath::AssetPath(std::string logical)
{
    if (auto parsed = parse(logical)) {
        *this = std::move(*parsed);
    }
}

std::optional<AssetPath> AssetPath::parse(std::string_view logical)
{
    if (logical.empty())
        return std::nullopt;
    if (logical.front() == '/' || logical.find('\\') != std::string_view::npos)
        return std::nullopt;

    AssetPath result;
    std::string_view rest = logical;
    const std::size_t scheme = logical.find(":/");
    if (scheme != std::string_view::npos) {
        const std::string_view ns = logical.substr(0, scheme);
        if (!valid_namespace(ns))
            return std::nullopt;
        result.m_namespace = std::string(ns);
        rest = logical.substr(scheme + 2);
    } else if (logical.find(':') != std::string_view::npos) {
        return std::nullopt;
    }

    if (rest.empty() || rest.front() == '/' || rest.find("//") != std::string_view::npos)
        return std::nullopt;

    std::size_t start = 0;
    while (start <= rest.size()) {
        const std::size_t slash = rest.find('/', start);
        const std::string_view part =
            rest.substr(start, slash == std::string_view::npos ? slash : slash - start);
        if (part.empty() || part == "." || part == "..")
            return std::nullopt;
        if (part.find(':') != std::string_view::npos)
            return std::nullopt;
        if (slash == std::string_view::npos)
            break;
        start = slash + 1;
    }

    result.m_relative_path = std::string(rest);
    return result;
}

std::optional<AssetPath> AssetPath::parse_with_default_namespace(std::string_view logical,
                                                                 std::string_view default_namespace)
{
    auto parsed = parse(logical);
    if (!parsed)
        return std::nullopt;
    if (!parsed->has_namespace()) {
        if (!valid_namespace(default_namespace))
            return std::nullopt;
        parsed->m_namespace = std::string(default_namespace);
    }
    return parsed;
}

std::string AssetPath::logical_path() const
{
    if (m_namespace.empty())
        return m_relative_path;
    return m_namespace + ":/" + m_relative_path;
}

AssetResult<AssetBlob> AssetSource::read_binary(const AssetPath& path) const
{
    auto opened = open(path);
    if (!opened)
        return {std::nullopt, std::move(opened.error)};

    AssetReader& reader = **opened.value;
    AssetBlob blob;
    blob.logical_path = path;
    blob.source_description = describe();

    const auto size = reader.size();
    if (!size)
        return {std::nullopt, size.error};
    if (*size.value > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        return source_fail<AssetBlob>(asset_source_error_code::unsupported_storage,
                                      "asset is too large to materialize in memory", path,
                                      describe());
    }

    blob.bytes.resize(static_cast<std::size_t>(*size.value));
    std::size_t total = 0;
    while (total < blob.bytes.size()) {
        auto read = reader.read(blob.bytes.data() + total, blob.bytes.size() - total);
        if (!read)
            return {std::nullopt, std::move(read.error)};
        if (*read.value == 0) {
            return source_fail<AssetBlob>(asset_source_error_code::read_failed,
                                          "short read before the advertised entry size", path,
                                          describe());
        }
        total += *read.value;
    }
    return {std::move(blob), {}};
}

bool path_is_inside_root(const std::filesystem::path& root, const std::filesystem::path& child)
{
    std::error_code root_error;
    const auto normalized_root = std::filesystem::weakly_canonical(root, root_error);
    if (root_error)
        return false;
    std::error_code child_error;
    const auto normalized_child = std::filesystem::weakly_canonical(child, child_error);
    if (child_error)
        return false;
    auto root_it = normalized_root.begin();
    auto child_it = normalized_child.begin();
    for (; root_it != normalized_root.end(); ++root_it, ++child_it) {
        if (child_it == normalized_child.end() || *root_it != *child_it) {
            return false;
        }
    }
    return true;
}

DirectoryAssetSource::DirectoryAssetSource(std::filesystem::path root, bool writable)
    : m_root(std::move(root)), m_writable(writable)
{
}

std::filesystem::path DirectoryAssetSource::resolve(const AssetPath& path) const
{
    return (m_root / std::filesystem::path(path.relative_path())).lexically_normal();
}

AssetResult<AssetEntryMetadata> DirectoryAssetSource::stat(const AssetPath& path) const
{
    const auto physical = resolve(path);
    if (!path_is_inside_root(m_root, physical)) {
        return source_fail<AssetEntryMetadata>(asset_source_error_code::unsafe_path,
                                               "directory source rejected a path outside its root",
                                               path, describe());
    }
    std::error_code error;
    if (!std::filesystem::is_regular_file(physical, error)) {
        // A missing file (including an absent parent directory) is not an I/O failure.
        // Preserve not_found so subsequent mounted Asset sources can provide it.
        const bool missing = !error || error == std::errc::no_such_file_or_directory;
        const auto code =
            missing ? asset_source_error_code::not_found : asset_source_error_code::open_failed;
        return source_fail<AssetEntryMetadata>(
            code,
            missing ? "directory source has no file at '" + filesystem_path_to_utf8(physical) + "'"
                    : "directory source could not inspect '" + filesystem_path_to_utf8(physical) +
                          "': " + error.message(),
            path, describe());
    }
    const auto size = std::filesystem::file_size(physical, error);
    if (error) {
        return source_fail<AssetEntryMetadata>(
            asset_source_error_code::open_failed,
            "directory source could not determine file size: " + error.message(), path, describe());
    }
    return {AssetEntryMetadata{
                .uncompressed_size = size, .compressed_size = std::nullopt, .seekable = true},
            {}};
}

AssetResult<AssetReaderPtr> DirectoryAssetSource::open(const AssetPath& path) const
{
    const auto physical = resolve(path);
    if (!path_is_inside_root(m_root, physical)) {
        return source_fail<AssetReaderPtr>(asset_source_error_code::unsafe_path,
                                           "directory source rejected a path outside its root",
                                           path, describe());
    }
    auto metadata = stat(path);
    if (!metadata)
        return {std::nullopt, std::move(metadata.error)};
    auto reader = std::make_unique<FileReader>(physical, path, describe());
    if (!reader->valid()) {
        return source_fail<AssetReaderPtr>(asset_source_error_code::open_failed,
                                           "directory source could not open '" +
                                               filesystem_path_to_utf8(physical) + "'",
                                           path, describe());
    }
    return {std::move(reader), {}};
}

AssetResult<AssetBlob> DirectoryAssetSource::read_binary(const AssetPath& path) const
{
    const auto physical = resolve(path);
    if (!path_is_inside_root(m_root, physical)) {
        return source_fail<AssetBlob>(asset_source_error_code::unsafe_path,
                                      "directory source rejected a path outside its root", path,
                                      describe());
    }
    std::ifstream in(physical, std::ios::binary);
    if (!in) {
        std::error_code error;
        const bool exists = std::filesystem::is_regular_file(physical, error);
        const bool missing = !exists && (!error || error == std::errc::no_such_file_or_directory);
        return source_fail<AssetBlob>(
            missing ? asset_source_error_code::not_found : asset_source_error_code::open_failed,
            "directory source could not open '" + filesystem_path_to_utf8(physical) + "'", path,
            describe());
    }
    AssetBlob result;
    result.logical_path = path;
    result.source_description = describe();
    result.native_path = physical;
    result.bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (in.bad()) {
        return source_fail<AssetBlob>(asset_source_error_code::read_failed,
                                      "directory source failed while reading '" +
                                          filesystem_path_to_utf8(physical) + "'",
                                      path, describe());
    }
    return {std::move(result), {}};
}

bool DirectoryAssetSource::exists(const AssetPath& path) const
{
    const auto physical = resolve(path);
    std::error_code error;
    return path_is_inside_root(m_root, physical) &&
           std::filesystem::is_regular_file(physical, error) && !error;
}

std::string DirectoryAssetSource::describe() const
{
    return std::string(writable() ? "directory writable:" : "directory read-only:") +
           filesystem_path_to_utf8(m_root);
}

SdlPackagedAssetSource::SdlPackagedAssetSource(std::string internal_prefix)
    : m_internal_prefix(std::move(internal_prefix))
{
    while (!m_internal_prefix.empty() && m_internal_prefix.back() == '/') {
        m_internal_prefix.pop_back();
    }
}

std::string SdlPackagedAssetSource::map_path(const AssetPath& path) const
{
    if (m_internal_prefix.empty()) {
        return path.relative_path();
    }
    return m_internal_prefix + "/" + path.relative_path();
}

AssetResult<AssetEntryMetadata> SdlPackagedAssetSource::stat(const AssetPath& path) const
{
    auto opened = open(path);
    if (!opened)
        return {std::nullopt, std::move(opened.error)};
    auto size = (*opened.value)->size();
    if (!size)
        return {std::nullopt, std::move(size.error)};
    return {AssetEntryMetadata{.uncompressed_size = *size.value,
                               .compressed_size = std::nullopt,
                               .seekable = true},
            {}};
}

AssetResult<AssetReaderPtr> SdlPackagedAssetSource::open(const AssetPath& path) const
{
    const std::string mapped = map_path(path);
    SDL_IOStream* io = SDL_IOFromFile(mapped.c_str(), "rb");
    if (!io) {
        return source_fail<AssetReaderPtr>(asset_source_error_code::not_found,
                                           "SDL packaged source could not open '" + mapped +
                                               "': " + SDL_GetError(),
                                           path, describe());
    }
    return {std::make_unique<SdlReader>(io, path, describe()), {}};
}

AssetResult<AssetBlob> SdlPackagedAssetSource::read_binary(const AssetPath& path) const
{
    const std::string mapped = map_path(path);
    SDL_IOStream* stream = SDL_IOFromFile(mapped.c_str(), "rb");
    if (!stream) {
        return source_fail<AssetBlob>(asset_source_error_code::not_found,
                                      "SDL packaged source could not open '" + mapped +
                                          "': " + SDL_GetError(),
                                      path, describe());
    }
    size_t size = 0;
    void* data = SDL_LoadFile_IO(stream, &size, true);
    if (!data) {
        return source_fail<AssetBlob>(asset_source_error_code::read_failed,
                                      "SDL packaged source could not load '" + mapped +
                                          "': " + SDL_GetError(),
                                      path, describe());
    }

    AssetBlob blob;
    blob.logical_path = path;
    blob.source_description = describe() + " mapped:" + mapped;
    blob.bytes.resize(size);
    if (size > 0) {
        std::memcpy(blob.bytes.data(), data, size);
    }
    SDL_free(data);
    return {std::move(blob), {}};
}

bool SdlPackagedAssetSource::exists(const AssetPath& path) const
{
    auto opened = open(path);
    return opened.value.has_value();
}

std::string SdlPackagedAssetSource::describe() const
{
    return "SDL packaged read-only:" +
           (m_internal_prefix.empty() ? std::string("<asset-root>") : m_internal_prefix);
}

void MemoryAssetSource::add(AssetPath path, AssetBytes bytes, std::string description)
{
    m_entries[path.relative_path()] = Entry{std::move(bytes), std::move(description)};
}

void MemoryAssetSource::add(std::string_view logical_path, AssetBytes bytes,
                            std::string description)
{
    if (auto path = AssetPath::parse(logical_path)) {
        add(std::move(*path), std::move(bytes), std::move(description));
    }
}

AssetResult<AssetEntryMetadata> MemoryAssetSource::stat(const AssetPath& path) const
{
    const auto it = m_entries.find(path.relative_path());
    if (it == m_entries.end()) {
        return source_fail<AssetEntryMetadata>(asset_source_error_code::not_found,
                                               "memory source has no matching entry", path,
                                               describe());
    }
    return {AssetEntryMetadata{.uncompressed_size = it->second.bytes.size(),
                               .compressed_size = std::nullopt,
                               .seekable = true},
            {}};
}

AssetResult<AssetReaderPtr> MemoryAssetSource::open(const AssetPath& path) const
{
    auto it = m_entries.find(path.relative_path());
    if (it == m_entries.end()) {
        return source_fail<AssetReaderPtr>(asset_source_error_code::not_found,
                                           "memory source has no matching entry", path, describe());
    }
    const auto description = it->second.description.empty() ? describe() : it->second.description;
    return {std::make_unique<MemoryReader>(it->second.bytes, path, description), {}};
}

AssetResult<AssetBlob> MemoryAssetSource::read_binary(const AssetPath& path) const
{
    auto it = m_entries.find(path.relative_path());
    if (it == m_entries.end()) {
        return source_fail<AssetBlob>(asset_source_error_code::not_found,
                                      "memory source has no matching entry", path, describe());
    }
    AssetBlob blob;
    blob.bytes = it->second.bytes;
    blob.logical_path = path;
    blob.source_description = it->second.description.empty() ? describe() : it->second.description;
    return {std::move(blob), {}};
}

bool MemoryAssetSource::exists(const AssetPath& path) const
{
    return m_entries.find(path.relative_path()) != m_entries.end();
}

std::string MemoryAssetSource::describe() const
{
    return "memory read-only:" + std::to_string(m_entries.size()) + " entries";
}

void AssetManager::mount(std::string namespace_name, AssetSourcePtr source)
{
    if (!source || !valid_namespace(namespace_name))
        return;
    m_mounts[std::move(namespace_name)].push_back(std::move(source));
    bump_source_generation_on_owner();
}

void AssetManager::clear_namespace(std::string_view namespace_name)
{
    if (m_mounts.erase(std::string(namespace_name)) != 0)
        bump_source_generation_on_owner();
}

AssetManager::NamespaceMounts AssetManager::replace_namespace(std::string namespace_name,
                                                              NamespaceMounts sources)
{
    NamespaceMounts previous;
    if (!valid_namespace(namespace_name))
        return previous;

    auto found = m_mounts.find(namespace_name);
    if (found != m_mounts.end()) {
        previous = std::move(found->second);
        if (sources.empty()) {
            m_mounts.erase(found);
            bump_source_generation_on_owner();
            return previous;
        }
        found->second = std::move(sources);
        bump_source_generation_on_owner();
        return previous;
    }

    if (!sources.empty()) {
        m_mounts.emplace(std::move(namespace_name), std::move(sources));
        bump_source_generation_on_owner();
    }
    return previous;
}

void AssetManager::mount_directory(std::string namespace_name, std::filesystem::path root,
                                   bool writable)
{
    mount(std::move(namespace_name),
          std::make_shared<DirectoryAssetSource>(std::move(root), writable));
}

std::string AssetManager::namespace_for(const AssetPath& path) const
{
    return path.has_namespace() ? path.namespace_name() : std::string("project");
}

const std::vector<AssetSourcePtr>* AssetManager::sources_for(const AssetPath& path) const
{
    auto it = m_mounts.find(namespace_for(path));
    if (it == m_mounts.end())
        return nullptr;
    return &it->second;
}

AssetResult<AssetReaderPtr> AssetManager::open(std::string_view logical_path) const
{
    const auto path = AssetPath::parse(logical_path);
    if (!path) {
        return source_fail<AssetReaderPtr>(asset_source_error_code::unsafe_path,
                                           "invalid asset path '" + std::string(logical_path) + "'",
                                           {}, "AssetManager");
    }

    const auto ns = namespace_for(*path);
    const auto* sources = sources_for(*path);
    if (!sources || sources->empty()) {
        return source_fail<AssetReaderPtr>(asset_source_error_code::not_found,
                                           "no mount for asset namespace '" + ns + "'", *path,
                                           "AssetManager");
    }

    std::ostringstream searched;
    for (const auto& source : *sources) {
        auto result = source->open(*path);
        if (result) {
            return result;
        }
        if (result.error.code != asset_source_error_code::not_found)
            return result;
        searched << "[" << source->kind() << " " << source->describe() << " -> "
                 << result.error.code << ": " << result.error.message << "] ";
    }

    return source_fail<AssetReaderPtr>(asset_source_error_code::not_found,
                                       "asset was not found in namespace '" + ns +
                                           "'; searched: " + searched.str(),
                                       *path, "AssetManager");
}

AssetResult<AssetReaderFactory> AssetManager::reader_factory(std::string_view logical_path) const
{
    const auto path = AssetPath::parse(logical_path);
    if (!path) {
        return source_fail<AssetReaderFactory>(
            asset_source_error_code::unsafe_path,
            "invalid asset path '" + std::string(logical_path) + "'", {}, "AssetManager");
    }

    const auto ns = namespace_for(*path);
    const auto* sources = sources_for(*path);
    if (!sources || sources->empty()) {
        return source_fail<AssetReaderFactory>(asset_source_error_code::not_found,
                                               "no mount for asset namespace '" + ns + "'", *path,
                                               "AssetManager");
    }

    std::ostringstream searched;
    for (const auto& source : *sources) {
        auto metadata = source->stat(*path);
        if (metadata)
            return {AssetReaderFactory(source, *path), {}};
        if (metadata.error.code != asset_source_error_code::not_found)
            return {std::nullopt, std::move(metadata.error)};
        searched << "[" << source->kind() << " " << source->describe() << " -> "
                 << metadata.error.code << ": " << metadata.error.message << "] ";
    }

    return source_fail<AssetReaderFactory>(asset_source_error_code::not_found,
                                           "asset was not found in namespace '" + ns +
                                               "'; searched: " + searched.str(),
                                           *path, "AssetManager");
}

AssetResult<AssetEntryMetadata> AssetManager::stat(std::string_view logical_path) const
{
    const auto path = AssetPath::parse(logical_path);
    if (!path) {
        return source_fail<AssetEntryMetadata>(
            asset_source_error_code::unsafe_path,
            "invalid asset path '" + std::string(logical_path) + "'", {}, "AssetManager");
    }

    const auto ns = namespace_for(*path);
    const auto* sources = sources_for(*path);
    if (!sources || sources->empty()) {
        return source_fail<AssetEntryMetadata>(asset_source_error_code::not_found,
                                               "no mount for asset namespace '" + ns + "'", *path,
                                               "AssetManager");
    }

    std::ostringstream searched;
    for (const auto& source : *sources) {
        auto result = source->stat(*path);
        if (result)
            return result;
        if (result.error.code != asset_source_error_code::not_found)
            return result;
        searched << "[" << source->kind() << " " << source->describe() << " -> "
                 << result.error.code << ": " << result.error.message << "] ";
    }

    return source_fail<AssetEntryMetadata>(asset_source_error_code::not_found,
                                           "asset was not found in namespace '" + ns +
                                               "'; searched: " + searched.str(),
                                           *path, "AssetManager");
}

AssetResult<AssetBlob> AssetManager::read_binary(std::string_view logical_path) const
{
    const auto path = AssetPath::parse(logical_path);
    if (!path) {
        return source_fail<AssetBlob>(asset_source_error_code::unsafe_path,
                                      "invalid asset path '" + std::string(logical_path) + "'", {},
                                      "AssetManager");
    }

    const auto ns = namespace_for(*path);
    const auto* sources = sources_for(*path);
    if (!sources || sources->empty()) {
        return source_fail<AssetBlob>(asset_source_error_code::not_found,
                                      "no mount for asset namespace '" + ns + "'", *path,
                                      "AssetManager");
    }

    std::ostringstream searched;
    for (const auto& source : *sources) {
        auto result = source->read_binary(*path);
        if (result) {
            return result;
        }
        if (result.error.code != asset_source_error_code::not_found)
            return result;
        searched << "[" << source->kind() << " " << source->describe() << " -> "
                 << result.error.code << ": " << result.error.message << "] ";
    }

    return source_fail<AssetBlob>(asset_source_error_code::not_found,
                                  "asset was not found in namespace '" + ns +
                                      "'; searched: " + searched.str(),
                                  *path, "AssetManager");
}

AssetResult<AssetText> AssetManager::read_text(std::string_view logical_path) const
{
    auto binary = read_binary(logical_path);
    if (!binary)
        return {std::nullopt, std::move(binary.error)};
    return {AssetText(binary.value->bytes.begin(), binary.value->bytes.end()), {}};
}

core::Result<std::string, runtime::ScriptSourceError>
AssetManager::read_script_source(std::string_view logical_path) const
{
    auto text = read_text(logical_path);
    if (!text)
        return core::Result<std::string, runtime::ScriptSourceError>::failure(
            runtime::ScriptSourceError{std::move(text.error.message)});
    return core::Result<std::string, runtime::ScriptSourceError>::success(std::move(*text.value));
}

core::Result<core::PersistableValue, std::string>
AssetManager::read_data_asset(std::string_view logical_path) const
{
    auto text = read_text(logical_path);
    if (!text)
        return core::Result<core::PersistableValue, std::string>::failure(text.error.message);
    return core::decode_data_asset(*text.value);
}

void AssetManager::set_default_font_alias(std::string alias)
{
    m_font_config.default_alias = alias.empty() ? std::string(kSystemFontAlias) : std::move(alias);
    bump_source_generation_on_owner();
}

void AssetManager::configure_fonts(FontAssetConfig config)
{
    if (config.default_alias.empty()) {
        config.default_alias = std::string(kSystemFontAlias);
    }
    m_font_config = std::move(config);
    bump_source_generation_on_owner();
}

void AssetManager::set_font_locale(std::string locale)
{
    if (m_font_config.active_locale == locale)
        return;
    m_font_config.select_locale(std::move(locale));
    bump_source_generation_on_owner();
}

const FontAssetConfig& AssetManager::font_config() const noexcept { return m_font_config; }

const std::string& AssetManager::default_font_alias() const noexcept
{
    return m_font_config.default_alias;
}

const std::vector<std::string>& AssetManager::font_fallback_aliases() const noexcept
{
    if (!m_font_config.active_locale.empty()) {
        const auto found = std::find_if(m_font_config.locale_fallbacks.begin(),
                                        m_font_config.locale_fallbacks.end(),
                                        [&](const LocaleFontStackAssetConfig& stack) {
                                            return stack.locale == m_font_config.active_locale;
                                        });
        if (found != m_font_config.locale_fallbacks.end())
            return found->aliases;
    }
    return m_font_config.fallback_aliases;
}

void AssetManager::configure_resource_aliases(ResourceAliasRegistry aliases)
{
    m_resource_aliases = std::move(aliases);
    bump_source_generation_on_owner();
}

AssetLoadResult<ResourceAliasRegistry>
AssetManager::load_resource_aliases(std::string_view logical_path)
{
    auto text = read_text(logical_path);
    if (!text) {
        return load_fail<ResourceAliasRegistry>("failed to read resource alias manifest '" +
                                                std::string(logical_path) +
                                                "': " + text.error.message);
    }
    auto parsed = parse_resource_alias_registry(*text.value);
    if (!parsed) {
        return parsed;
    }
    configure_resource_aliases(*parsed.value);
    return parsed;
}

const ResourceAliasRegistry& AssetManager::resource_aliases() const noexcept
{
    return m_resource_aliases;
}

void AssetManager::bind_font_loader(FontAssetLoader* loader) const
{
    if (m_font_loader == loader)
        return;
    m_font_loader = loader;
    bump_source_generation_on_owner();
}
void AssetManager::bind_texture_loader(TextureAssetLoader* loader) const
{
    if (m_texture_loader == loader)
        return;
    m_texture_loader = loader;
    bump_source_generation_on_owner();
}

void AssetManager::bind_model_loader(ModelAssetLoader* loader) const
{
    if (m_model_loader == loader)
        return;
    m_model_loader = loader;
    bump_source_generation_on_owner();
}

void AssetManager::bind_hotspot_mask_loader(HotspotMaskAssetLoader* loader) const
{
    m_hotspot_mask_loader = loader;
    bump_source_generation_on_owner();
}
void AssetManager::bind_shader_program_loader(ShaderProgramAssetLoader* loader) const
{
    if (m_shader_program_loader == loader)
        return;
    m_shader_program_loader = loader;
    bump_source_generation_on_owner();
}
void AssetManager::bind_material_loader(MaterialAssetLoader* loader) const
{
    if (m_material_loader == loader)
        return;
    m_material_loader = loader;
    bump_source_generation_on_owner();
}
void AssetManager::bind_audio_loader(AudioAssetLoader* loader) const
{
    if (m_audio_loader == loader)
        return;
    const bool had_loader = m_audio_loader != nullptr;
    m_audio_loader = loader;
    // Lazily binding an audio loader when none was bound cannot invalidate
    // cached audio or other asset families, and keeps resident focused video
    // decoders valid when a visual-only preview opts into audio.
    if (had_loader)
        bump_source_generation_on_owner();
}

std::optional<AudioAssetRequest> AssetManager::resolve_audio_alias(std::string_view alias) const
{
    return m_resource_aliases.audio_request(alias);
}

core::DiagnosticResult<void>
AssetManager::configure_async_requests(jobs::JobExecutor& executor,
                                       std::shared_ptr<AssetResidencyManager> residency,
                                       core::AssetTelemetrySink* telemetry) noexcept
{
    if (residency == nullptr) {
        return core::DiagnosticResult<void>::failure(
            {.code = "assets.async_residency_required",
             .message = "async asset requests require a residency manager"});
    }
    if (!m_source_generation.valid()) {
        return core::DiagnosticResult<void>::failure(
            {.code = "assets.source_generation_exhausted",
             .message = "asset source generation could not be allocated"});
    }
    if (m_async != nullptr) {
        return core::DiagnosticResult<void>::failure(
            {.code = "assets.async_already_configured",
             .message = "async asset requests are already configured"});
    }
    m_async = std::make_shared<AsyncState>(executor, std::move(residency), telemetry);
    return core::DiagnosticResult<void>::success();
}

AssetSourceGeneration AssetManager::source_generation_on_owner() const noexcept
{
    return m_source_generation;
}

core::Result<PrefetchGenerationId, core::Diagnostic>
AssetManager::create_prefetch_generation_on_owner() const noexcept
{
    const auto generation = allocate_prefetch_generation();
    if (!generation) {
        return core::Result<PrefetchGenerationId, core::Diagnostic>::failure(
            {.code = "assets.prefetch_generation_exhausted",
             .message = "process prefetch generation ID space is exhausted"});
    }
    return core::Result<PrefetchGenerationId, core::Diagnostic>::success(*generation);
}

PrefetchPlanningResidencySnapshot
AssetManager::prefetch_planning_residency_on_owner() const noexcept
{
    if (m_async == nullptr)
        return {};
    return {.warm = m_async->residency->warm_cost_on_owner(),
            .policy = m_async->residency->policy_on_owner()};
}

std::shared_ptr<const void>
AssetManager::retain_video_alpha_highlight_residency_on_owner(std::uint64_t gpu_bytes) const
{
    if (!m_async || !gpu_bytes)
        return {};
    struct AccountingControl final : ResidentAssetControl {
        void assert_owner_thread() const noexcept override {}
        void destroy_on_owner(ResidencyEvictionReason) noexcept override {}
    };
    struct Lifetime {
        std::shared_ptr<AssetResidencyManager> residency;
        AssetCacheKey key;
        ReservationPin pin;
        ~Lifetime()
        {
            pin.reset();
            (void)residency->evict_on_owner(key, ResidencyEvictionReason::ExplicitRelease);
        }
    };
    static std::atomic<std::uint64_t> sequence{0};
    const AssetCacheKey key{"video-alpha-highlight:" + std::to_string(++sequence),
                            source_generation_on_owner()};
    const auto& residency = m_async->residency;
    const auto admitted =
        residency->admit_on_owner({.cache_key = key,
                                   .reason = AssetRequestReason::Demand,
                                   .estimated_cost = {.gpu_bytes = gpu_bytes},
                                   .resident_control = std::make_shared<AccountingControl>()});
    if (admitted.admission != ResidencyAdmission::Admitted &&
        admitted.admission != ResidencyAdmission::AdmittedOverBudget)
        return {};
    auto pin = residency->pin_resident_on_owner(key);
    if (!pin) {
        (void)residency->evict_on_owner(key, ResidencyEvictionReason::ExplicitRelease);
        return {};
    }
    auto lifetime = std::make_shared<Lifetime>();
    lifetime->residency = residency;
    lifetime->key = key;
    lifetime->pin = std::move(pin).value();
    return lifetime;
}

std::optional<ResidencyClass>
AssetManager::prefetch_residency_class_on_owner(const AssetCacheKey& cache_key) const noexcept
{
    if (m_async == nullptr)
        return std::nullopt;
    return m_async->residency->classification_on_owner(cache_key);
}

#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
std::vector<core::AssetProfilerEntry> AssetManager::asset_profiler_inventory_on_owner() const
{
    if (m_async == nullptr)
        return {};

    using Type = core::AssetProfilerAssetType;
    using Key = std::pair<Type, AssetCacheKey>;
    std::map<Key, core::AssetProfilerEntry> rows;

    const auto identity =
        [](const AssetCacheKey& key) -> std::optional<std::pair<Type, std::string>> {
        const auto& stable_identity = key.stable_identity;
        const auto strip_prefix = [&](std::string_view prefix) -> std::optional<std::string> {
            if (!stable_identity.starts_with(prefix))
                return std::nullopt;
            return stable_identity.substr(prefix.size());
        };
        if (auto value = strip_prefix("texture|")) {
            const auto suffix = value->rfind('|');
            if (suffix != std::string::npos)
                value->resize(suffix);
            return std::pair{Type::Image, std::move(*value)};
        }
        if (auto value = strip_prefix("hotspot-mask|"))
            return std::pair{Type::Image, std::move(*value)};
        if (auto value = strip_prefix("model|"))
            return std::pair{Type::Model, std::move(*value)};
        if (auto value = strip_prefix("audio|")) {
            for (int suffix_count = 0; suffix_count < 2; ++suffix_count) {
                const auto suffix = value->rfind('|');
                if (suffix == std::string::npos)
                    break;
                value->resize(suffix);
            }
            return std::pair{Type::Audio, std::move(*value)};
        }
        if (auto value = strip_prefix("font-source|"))
            return std::pair{Type::Font, std::move(*value)};
        if (auto value = strip_prefix("shader-material|program|"))
            return std::pair{Type::Shader, std::move(*value)};
        if (auto value = strip_prefix("shader-material|material|"))
            return std::pair{Type::Material, std::move(*value)};
        return std::nullopt;
    };

    const auto origin = [](AssetRequestReason reason) {
        switch (reason) {
        case AssetRequestReason::Startup:
            return core::AssetProfilerRequestOrigin::Startup;
        case AssetRequestReason::Demand:
            return core::AssetProfilerRequestOrigin::Demand;
        case AssetRequestReason::Prefetch:
            return core::AssetProfilerRequestOrigin::Prefetched;
        }
        return core::AssetProfilerRequestOrigin::Demand;
    };
    const auto origin_reason = [](core::AssetProfilerRequestOrigin value) {
        switch (value) {
        case core::AssetProfilerRequestOrigin::Startup:
            return core::AssetProfilerRetentionReason::Startup;
        case core::AssetProfilerRequestOrigin::Demand:
            return core::AssetProfilerRetentionReason::Demand;
        case core::AssetProfilerRequestOrigin::ExpectedNext:
            return core::AssetProfilerRetentionReason::ExpectedNext;
        case core::AssetProfilerRequestOrigin::PossibleNext:
            return core::AssetProfilerRetentionReason::PossibleNext;
        case core::AssetProfilerRequestOrigin::Prefetched:
            return core::AssetProfilerRetentionReason::Prefetched;
        }
        return core::AssetProfilerRetentionReason::Demand;
    };
    const auto add_orchestrator = [&](Type type,
                                      const std::vector<AssetOrchestratorProfilerEntry>& entries) {
        const auto blocked_by_memory_policy = [](const core::Diagnostics& diagnostics) {
            return std::ranges::any_of(diagnostics, [](const core::Diagnostic& diagnostic) {
                return diagnostic.code == "assets.prefetch_allowance_exceeded" ||
                       diagnostic.code == "assets.prefetch_preparation_rejected" ||
                       diagnostic.code == "assets.prefetch_preparation_resize_rejected" ||
                       diagnostic.code == "assets.prefetch_residency_rejected";
            });
        };
        for (const auto& source : entries) {
            const auto typed_identity = identity(source.cache_key);
            core::AssetProfilerEntry row;
            row.cache_key = source.cache_key;
            row.asset_type = type;
            row.display_identity = typed_identity && typed_identity->first == type
                                       ? std::move(typed_identity->second)
                                       : source.cache_key.stable_identity;
            row.request_origin = origin(source.request_origin);
            row.retention_reason = origin_reason(row.request_origin);
            row.estimated_cost = source.estimated_cost;
            row.loading_memory_bytes = source.loading_memory_bytes;
            if (source.job_id.valid())
                row.job_id = source.job_id;
            row.prefetch_generation = source.prefetch_generation;
            row.completed_prefetch_claimed = source.completed_prefetch_claimed;
            row.reload_count = source.reload_count;
            row.diagnostics = source.diagnostics;
            switch (source.cache_state) {
            case AssetCacheState::Failed:
                row.state = core::AssetProfilerState::Failed;
                break;
            case AssetCacheState::Canceled:
                row.state = blocked_by_memory_policy(source.diagnostics)
                                ? core::AssetProfilerState::Blocked
                                : core::AssetProfilerState::Loading;
                break;
            case AssetCacheState::WaitingForOwnerFinalization:
                row.state = core::AssetProfilerState::Finishing;
                break;
            case AssetCacheState::Resident:
                row.state = core::AssetProfilerState::Cached;
                break;
            default:
                row.state = core::AssetProfilerState::Loading;
                break;
            }
            rows.insert_or_assign(Key{type, source.cache_key}, std::move(row));
        }
    };

    add_orchestrator(Type::Font, m_async->fonts.profiler_entries_on_owner());
    add_orchestrator(Type::Image, m_async->textures.profiler_entries_on_owner());
    add_orchestrator(Type::Model, m_async->models.profiler_entries_on_owner());
    add_orchestrator(Type::Image, m_async->hotspot_masks.profiler_entries_on_owner());
    add_orchestrator(Type::Shader, m_async->shaders.profiler_entries_on_owner());
    add_orchestrator(Type::Material, m_async->materials.profiler_entries_on_owner());
    add_orchestrator(Type::Audio, m_async->audio.profiler_entries_on_owner());

    if (m_async->residency != nullptr) {
        const auto residents = m_async->residency->profiler_records_on_owner();
        for (const auto& resident : residents) {
            auto typed_identity = identity(resident.cache_key);
            if (!typed_identity)
                continue;
            const Key typed_key{typed_identity->first, resident.cache_key};
            auto [found, inserted] = rows.try_emplace(typed_key);
            auto& row = found->second;
            if (inserted) {
                row.cache_key = resident.cache_key;
                row.asset_type = typed_identity->first;
                row.display_identity = std::move(typed_identity->second);
            }
            row.request_origin = origin(resident.request_origin);
            row.committed_cost = resident.committed_cost;
            row.estimated_cost.reset();
            row.loading_memory_bytes = 0;
            row.removable = resident.pin_count == 0;
            row.reload_count = resident.reload_count;
            switch (resident.classification) {
            case ResidencyClass::Pinned:
                row.state = core::AssetProfilerState::InUse;
                row.retention_reason = core::AssetProfilerRetentionReason::RequiredNow;
                break;
            case ResidencyClass::Warm:
                row.state = core::AssetProfilerState::Prefetched;
                row.retention_reason = core::AssetProfilerRetentionReason::Prefetched;
                break;
            case ResidencyClass::Cold:
                row.state = core::AssetProfilerState::Cached;
                row.retention_reason = core::AssetProfilerRetentionReason::RetainedInCache;
                break;
            }
        }
    }

    std::vector<core::AssetProfilerEntry> result;
    result.reserve(rows.size());
    for (auto& [_, row] : rows)
        result.push_back(std::move(row));
    return result;
}

std::pair<ResidencyAccountingSnapshot, ResidencyCost>
AssetManager::asset_profiler_memory_on_owner() const
{
    ResidencyAccountingSnapshot accounting;
    ResidencyCost warm;
    if (m_async == nullptr || m_async->residency == nullptr)
        return {accounting, warm};
    accounting = m_async->residency->accounting_on_owner();
    for (const auto& record : m_async->residency->profiler_records_on_owner()) {
        if (record.classification != ResidencyClass::Warm)
            continue;
        warm.source_bytes += record.committed_cost.source_bytes;
        warm.prepared_cpu_bytes += record.committed_cost.prepared_cpu_bytes;
        warm.gpu_bytes += record.committed_cost.gpu_bytes;
        warm.audio_bytes += record.committed_cost.audio_bytes;
    }
    return {accounting, warm};
}

core::AssetTelemetrySink* AssetManager::asset_profiler_sink_on_owner() const noexcept
{
    return telemetry_sink_on_owner();
}
#endif

core::AssetTelemetrySink* AssetManager::telemetry_sink_on_owner() const noexcept
{
    return m_async ? m_async->telemetry : nullptr;
}

void AssetManager::record_lifecycle_telemetry_on_owner(
    core::AssetTelemetryEventKind kind, std::string_view diagnostic_code) const noexcept
{
    if (m_async == nullptr || m_async->telemetry == nullptr)
        return;
    core::AssetTelemetryEvent event{};
    event.kind = kind;
    event.memory = m_async->residency->accounting_on_owner().current;
    event.diagnostic_code = std::string(diagnostic_code);
    m_async->telemetry->record(std::move(event));
}

void AssetManager::bump_source_generation_on_owner() const noexcept
{
    const auto next = allocate_asset_source_generation();
    if (!next)
        return;
    const auto previous = m_source_generation;
    m_source_generation = *next;
    record_lifecycle_telemetry_on_owner(core::AssetTelemetryEventKind::SourceGenerationAdvanced,
                                        "assets.source_generation_advanced");
    if (m_async != nullptr && previous.valid())
        m_async->invalidate_generation_on_owner(previous);
    m_hotspot_mask_requests.clear();
}

core::Result<AssetSourceGeneration, core::Diagnostic>
AssetManager::refresh_namespace_on_owner(std::string_view namespace_name) noexcept
{
    if (!valid_namespace(namespace_name) || !has_namespace(namespace_name)) {
        return core::Result<AssetSourceGeneration, core::Diagnostic>::failure(
            {.code = "assets.namespace_not_mounted",
             .message = "cannot refresh an asset namespace that is not mounted: " +
                        std::string(namespace_name)});
    }
    bump_source_generation_on_owner();
    return core::Result<AssetSourceGeneration, core::Diagnostic>::success(m_source_generation);
}

namespace {

struct AsyncDispatchDiagnostics {
    const char* unavailable_code;
    const char* missing_loader_message;
    const char* task_unavailable_code;
    const char* task_unavailable_message;
};

template<class Asset, class Loader, class Orchestrator, class MakeTask>
core::Result<AssetRequestHandle<Asset>, core::Diagnostic>
dispatch_typed_request(bool async_configured, Loader* loader, Orchestrator* orchestrator,
                       const AssetCacheKey& key, AssetRequestReason reason,
                       AssetRequestUrgency urgency, const AsyncDispatchDiagnostics& diag,
                       MakeTask&& make_task) noexcept
{
    if (!async_configured || loader == nullptr) {
        return core::Result<AssetRequestHandle<Asset>, core::Diagnostic>::failure(
            {.code = diag.unavailable_code,
             .message = !async_configured ? "async asset requests are not configured"
                                          : diag.missing_loader_message});
    }
    auto task = make_task();
    if (task == nullptr) {
        return core::Result<AssetRequestHandle<Asset>, core::Diagnostic>::failure(
            {.code = diag.task_unavailable_code, .message = diag.task_unavailable_message});
    }
    return orchestrator->request_on_owner(key, reason, std::move(task), urgency);
}

template<class Loader, class Orchestrator, class MakeTask>
core::Result<PrefetchTicket, core::Diagnostic>
dispatch_typed_prefetch(bool async_configured, Loader* loader, Orchestrator* orchestrator,
                        const AssetCacheKey& key, PrefetchGenerationId generation,
                        const AsyncDispatchDiagnostics& diag, MakeTask&& make_task) noexcept
{
    if (!async_configured || loader == nullptr) {
        return core::Result<PrefetchTicket, core::Diagnostic>::failure(
            {.code = diag.unavailable_code,
             .message = !async_configured ? "async asset requests are not configured"
                                          : diag.missing_loader_message});
    }
    auto task = make_task();
    if (task == nullptr) {
        return core::Result<PrefetchTicket, core::Diagnostic>::failure(
            {.code = diag.task_unavailable_code, .message = diag.task_unavailable_message});
    }
    return orchestrator->prefetch_on_owner(key, generation, std::move(task));
}

constexpr AsyncDispatchDiagnostics kFontDispatch{
    "assets.async_font_unavailable",
    "no typed font loader is bound",
    "assets.font_preparation_unavailable",
    "bound font loader cannot create asynchronous preparation tasks",
};
constexpr AsyncDispatchDiagnostics kTextureDispatch{
    "assets.async_texture_unavailable",
    "no typed texture loader is bound",
    "assets.texture_preparation_unavailable",
    "bound texture loader cannot create asynchronous preparation tasks",
};
constexpr AsyncDispatchDiagnostics kModelDispatch{
    "assets.async_model_unavailable",
    "no typed model loader is bound",
    "assets.model_preparation_unavailable",
    "bound model loader cannot create asynchronous preparation tasks",
};
constexpr AsyncDispatchDiagnostics kHotspotMaskDispatch{
    "assets.hotspot_mask.unavailable",
    "no hotspot mask loader is bound",
    "assets.hotspot_mask.preparation_unavailable",
    "bound hotspot mask loader cannot create a preparation task",
};
constexpr AsyncDispatchDiagnostics kShaderDispatch{
    "assets.async_shader_unavailable",
    "no typed shader program loader is bound",
    "assets.shader_preparation_unavailable",
    "bound shader loader cannot create asynchronous preparation tasks",
};
constexpr AsyncDispatchDiagnostics kMaterialDispatch{
    "assets.async_material_unavailable",
    "no typed material loader is bound",
    "assets.material_preparation_unavailable",
    "bound material loader cannot create asynchronous preparation tasks",
};
constexpr AsyncDispatchDiagnostics kAudioDispatch{
    "assets.async_audio_unavailable",
    "no typed audio loader is bound",
    "assets.audio_preparation_unavailable",
    "bound audio loader cannot create asynchronous preparation tasks",
};

} // namespace

core::Result<AssetRequestHandle<FontAsset>, core::Diagnostic>
AssetManager::request_font(const FontAssetRequest& request, AssetRequestReason reason,
                           AssetRequestUrgency urgency) noexcept
{
    auto resolved = canonical_font_source_request(request, m_font_config);
    const auto key = make_font_cache_key(resolved, m_source_generation);
    return dispatch_typed_request<FontAsset>(
        m_async != nullptr, m_font_loader, m_async ? &m_async->fonts : nullptr, key, reason,
        urgency, kFontDispatch,
        [&] { return m_font_loader->create_font_preparation_task(resolved); });
}

core::Result<AssetRequestHandle<TextureAsset>, core::Diagnostic>
AssetManager::request_texture(const TextureAssetRequest& request, AssetRequestReason reason,
                              AssetRequestUrgency urgency) const noexcept
{
    if (request.model_sampling &&
        (request.path.empty() || request.video_sample || request.video_session ||
         request.retain_region_mask_coverage || request.region_highlight))
        return core::Result<AssetRequestHandle<TextureAsset>, core::Diagnostic>::failure(
            {.code = "assets.model_texture.invalid_request",
             .message = "Model texture sampling requires a standalone image realization"});
    if (request.region_highlight &&
        (request.path.empty() || request.sampler != MaterialTextureSampler::ClampNearest ||
         request.video_sample || request.video_session || request.retain_alpha_coverage ||
         request.retain_region_mask_coverage))
        return core::Result<AssetRequestHandle<TextureAsset>, core::Diagnostic>::failure(
            {.code = "assets.region_highlight.invalid_request",
             .message = "region highlight requires a standalone Nearest image realization"});
    const auto key = make_texture_cache_key(request, m_source_generation);
    return dispatch_typed_request<TextureAsset>(
        m_async != nullptr, m_texture_loader, m_async ? &m_async->textures : nullptr, key, reason,
        urgency, kTextureDispatch, [&] {
            return request.video_session
                       ? request.video_session->create_texture_preparation_task(request)
                       : m_texture_loader->create_texture_preparation_task(request);
        });
}

core::Result<AssetRequestHandle<ModelAsset>, core::Diagnostic>
AssetManager::request_model(const ModelAssetRequest& request, AssetRequestReason reason,
                            AssetRequestUrgency urgency) const noexcept
{
    const auto key = make_model_cache_key(request, m_source_generation);
    return dispatch_typed_request<ModelAsset>(
        m_async != nullptr, m_model_loader, m_async ? &m_async->models : nullptr, key, reason,
        urgency, kModelDispatch,
        [&] { return m_model_loader->create_model_preparation_task(request); });
}

core::Result<AssetRequestHandle<HotspotMaskAsset>, core::Diagnostic>
AssetManager::request_hotspot_mask(const HotspotMaskAssetRequest& request,
                                   AssetRequestReason reason, AssetRequestUrgency urgency) noexcept
{
    if (m_async == nullptr || m_hotspot_mask_loader == nullptr) {
        return dispatch_typed_request<HotspotMaskAsset>(
            m_async != nullptr, m_hotspot_mask_loader, m_async ? &m_async->hotspot_masks : nullptr,
            AssetCacheKey{}, reason, urgency, kHotspotMaskDispatch,
            [] { return std::unique_ptr<AssetPreparationTask<HotspotMaskAsset>>{}; });
    }
    const auto key = make_hotspot_mask_cache_key(request, m_source_generation);
    const auto [found, inserted] = m_hotspot_mask_requests.emplace(key, request);
    if (!inserted && found->second != request) {
        return core::Result<AssetRequestHandle<HotspotMaskAsset>, core::Diagnostic>::failure(
            {.code = "assets.hotspot_mask.request_mismatch",
             .message = "hotspot mask owner was requested with different dimensions or regions"});
    }
    return dispatch_typed_request<HotspotMaskAsset>(
        true, m_hotspot_mask_loader, &m_async->hotspot_masks, key, reason, urgency,
        kHotspotMaskDispatch,
        [&] { return m_hotspot_mask_loader->create_hotspot_mask_preparation_task(request); });
}

core::Result<AssetRequestHandle<ShaderProgramAsset>, core::Diagnostic>
AssetManager::request_shader_program(const ShaderProgramAssetRequest& request,
                                     AssetRequestReason reason,
                                     AssetRequestUrgency urgency) noexcept
{
    const auto key = make_shader_program_cache_key(request, m_source_generation);
    return dispatch_typed_request<ShaderProgramAsset>(
        m_async != nullptr, m_shader_program_loader, m_async ? &m_async->shaders : nullptr, key,
        reason, urgency, kShaderDispatch,
        [&] { return m_shader_program_loader->create_shader_program_preparation_task(request); });
}

core::Result<AssetRequestHandle<MaterialAsset>, core::Diagnostic>
AssetManager::request_material(const MaterialAssetRequest& request, AssetRequestReason reason,
                               AssetRequestUrgency urgency) noexcept
{
    const auto key = make_material_cache_key(request, m_source_generation);
    return dispatch_typed_request<MaterialAsset>(
        m_async != nullptr, m_material_loader, m_async ? &m_async->materials : nullptr, key, reason,
        urgency, kMaterialDispatch,
        [&] { return m_material_loader->create_material_preparation_task(request); });
}

core::Result<AssetRequestHandle<AudioAsset>, core::Diagnostic>
AssetManager::request_audio(const AudioAssetRequest& request, AssetRequestReason reason,
                            AssetRequestUrgency urgency) noexcept
{
    const auto key = make_audio_cache_key(request, m_source_generation);
    return dispatch_typed_request<AudioAsset>(
        m_async != nullptr, m_audio_loader, m_async ? &m_async->audio : nullptr, key, reason,
        urgency, kAudioDispatch,
        [&] { return m_audio_loader->create_audio_preparation_task(request); });
}

core::Result<PrefetchTicket, core::Diagnostic>
AssetManager::prefetch_font(const FontAssetRequest& request,
                            PrefetchGenerationId generation) noexcept
{
    auto resolved = canonical_font_source_request(request, m_font_config);
    const auto key = make_font_cache_key(resolved, m_source_generation);
    return dispatch_typed_prefetch(
        m_async != nullptr, m_font_loader, m_async ? &m_async->fonts : nullptr, key, generation,
        kFontDispatch, [&] { return m_font_loader->create_font_preparation_task(resolved); });
}

core::Result<PrefetchTicket, core::Diagnostic>
AssetManager::prefetch_texture(const TextureAssetRequest& request,
                               PrefetchGenerationId generation) const noexcept
{
    if (request.model_sampling &&
        (request.path.empty() || request.video_sample || request.video_session ||
         request.retain_region_mask_coverage || request.region_highlight))
        return core::Result<PrefetchTicket, core::Diagnostic>::failure(
            {.code = "assets.model_texture.invalid_request",
             .message = "Model texture sampling requires a standalone image realization"});
    if (request.region_highlight &&
        (request.path.empty() || request.sampler != MaterialTextureSampler::ClampNearest ||
         request.video_sample || request.video_session || request.retain_alpha_coverage ||
         request.retain_region_mask_coverage))
        return core::Result<PrefetchTicket, core::Diagnostic>::failure(
            {.code = "assets.region_highlight.invalid_request",
             .message = "region highlight requires a standalone Nearest image realization"});
    const auto key = make_texture_cache_key(request, m_source_generation);
    return dispatch_typed_prefetch(
        m_async != nullptr, m_texture_loader, m_async ? &m_async->textures : nullptr, key,
        generation, kTextureDispatch,
        [&] { return m_texture_loader->create_texture_preparation_task(request); });
}

core::Result<PrefetchTicket, core::Diagnostic>
AssetManager::prefetch_model(const ModelAssetRequest& request,
                             PrefetchGenerationId generation) const noexcept
{
    const auto key = make_model_cache_key(request, m_source_generation);
    return dispatch_typed_prefetch(
        m_async != nullptr, m_model_loader, m_async ? &m_async->models : nullptr, key, generation,
        kModelDispatch, [&] { return m_model_loader->create_model_preparation_task(request); });
}

core::Result<PrefetchTicket, core::Diagnostic>
AssetManager::prefetch_hotspot_mask(const HotspotMaskAssetRequest& request,
                                    PrefetchGenerationId generation) noexcept
{
    if (m_async == nullptr || m_hotspot_mask_loader == nullptr) {
        return dispatch_typed_prefetch(
            m_async != nullptr, m_hotspot_mask_loader, m_async ? &m_async->hotspot_masks : nullptr,
            AssetCacheKey{}, generation, kHotspotMaskDispatch,
            [] { return std::unique_ptr<AssetPreparationTask<HotspotMaskAsset>>{}; });
    }
    const auto key = make_hotspot_mask_cache_key(request, m_source_generation);
    const auto [found, inserted] = m_hotspot_mask_requests.emplace(key, request);
    if (!inserted && found->second != request) {
        return core::Result<PrefetchTicket, core::Diagnostic>::failure(
            {.code = "assets.hotspot_mask.request_mismatch",
             .message = "hotspot mask owner was requested with different dimensions or regions"});
    }
    return dispatch_typed_prefetch(
        true, m_hotspot_mask_loader, &m_async->hotspot_masks, key, generation, kHotspotMaskDispatch,
        [&] { return m_hotspot_mask_loader->create_hotspot_mask_preparation_task(request); });
}

core::Result<PrefetchTicket, core::Diagnostic>
AssetManager::prefetch_shader_program(const ShaderProgramAssetRequest& request,
                                      PrefetchGenerationId generation) noexcept
{
    const auto key = make_shader_program_cache_key(request, m_source_generation);
    return dispatch_typed_prefetch(
        m_async != nullptr, m_shader_program_loader, m_async ? &m_async->shaders : nullptr, key,
        generation, kShaderDispatch,
        [&] { return m_shader_program_loader->create_shader_program_preparation_task(request); });
}

core::Result<PrefetchTicket, core::Diagnostic>
AssetManager::prefetch_material(const MaterialAssetRequest& request,
                                PrefetchGenerationId generation) noexcept
{
    const auto key = make_material_cache_key(request, m_source_generation);
    return dispatch_typed_prefetch(
        m_async != nullptr, m_material_loader, m_async ? &m_async->materials : nullptr, key,
        generation, kMaterialDispatch,
        [&] { return m_material_loader->create_material_preparation_task(request); });
}

core::Result<PrefetchTicket, core::Diagnostic>
AssetManager::prefetch_audio(const AudioAssetRequest& request,
                             PrefetchGenerationId generation) noexcept
{
    const auto key = make_audio_cache_key(request, m_source_generation);
    return dispatch_typed_prefetch(
        m_async != nullptr, m_audio_loader, m_async ? &m_async->audio : nullptr, key, generation,
        kAudioDispatch, [&] { return m_audio_loader->create_audio_preparation_task(request); });
}

bool AssetManager::covers_runtime_publication_lease_on_owner(const AssetCacheKey& key,
                                                             bool retain_predecessor) const noexcept
{
    if (!m_leases)
        return false;
    const auto& slot = m_leases->slot(AssetLeaseLookupScope::Runtime);
    return (slot.candidate && slot.candidate->contains(key)) ||
           (retain_predecessor && slot.published && slot.published->contains(key));
}

void AssetManager::stage_candidate_leases_on_owner(AssetLeaseLookupScope scope,
                                                   StructuredAssetLeaseSet leases) noexcept
{
    if (m_leases == nullptr)
        m_leases = std::make_unique<LeaseState>();
    m_leases->slot(scope).candidate = std::move(leases);
}

void AssetManager::commit_candidate_leases_on_owner(AssetLeaseLookupScope scope,
                                                    bool retain_predecessor) noexcept
{
    if (m_leases == nullptr)
        return;
    auto& slot = m_leases->slot(scope);
    if (!slot.candidate)
        return;
    if (retain_predecessor)
        slot.previous_published = std::move(slot.published);
    else
        slot.previous_published.reset();
    slot.published = std::move(slot.candidate);
    slot.candidate.reset();
}

void AssetManager::rollback_candidate_leases_on_owner(AssetLeaseLookupScope scope) noexcept
{
    if (m_leases != nullptr)
        m_leases->slot(scope).candidate.reset();
}

void AssetManager::clear_previous_published_leases_on_owner(AssetLeaseLookupScope scope) noexcept
{
    if (m_leases != nullptr)
        m_leases->slot(scope).previous_published.reset();
}

void AssetManager::clear_published_leases_on_owner(AssetLeaseLookupScope scope) noexcept
{
    if (m_leases == nullptr)
        return;
    auto& slot = m_leases->slot(scope);
    slot.candidate.reset();
    slot.published.reset();
    slot.previous_published.reset();
}

void AssetManager::set_supplemental_leases_on_owner(StructuredAssetLeaseSet leases) noexcept
{
    if (m_leases == nullptr)
        m_leases = std::make_unique<LeaseState>();
    m_leases->supplemental = std::move(leases);
}

void AssetManager::clear_supplemental_leases_on_owner() noexcept
{
    if (m_leases != nullptr)
        m_leases->supplemental.reset();
}

bool AssetManager::has_candidate_leases_on_owner() const noexcept
{
    return m_leases != nullptr &&
           m_leases->slot(AssetLeaseLookupScope::Runtime).candidate.has_value();
}

bool AssetManager::has_published_leases_on_owner() const noexcept
{
    return m_leases != nullptr &&
           m_leases->slot(AssetLeaseLookupScope::Runtime).published.has_value();
}

bool AssetManager::has_previous_published_leases_on_owner() const noexcept
{
    return m_leases != nullptr &&
           m_leases->slot(AssetLeaseLookupScope::Runtime).previous_published.has_value();
}

bool AssetManager::has_supplemental_leases_on_owner() const noexcept
{
    return m_leases != nullptr && m_leases->supplemental.has_value();
}

bool AssetManager::has_focused_candidate_leases_on_owner() const noexcept
{
    return m_leases != nullptr &&
           m_leases->slot(AssetLeaseLookupScope::FocusedPreview).candidate.has_value();
}

bool AssetManager::has_focused_published_leases_on_owner() const noexcept
{
    return m_leases != nullptr &&
           m_leases->slot(AssetLeaseLookupScope::FocusedPreview).published.has_value();
}

namespace {

template<class Lease, class ExactLookup, class CommittedLookup>
const Lease* find_leased_asset(const PublicationSlot& slot,
                               const std::optional<StructuredAssetLeaseSet>& supplemental,
                               ExactLookup&& exact_lookup,
                               CommittedLookup&& committed_lookup) noexcept
{
    if (slot.candidate) {
        if (const auto* lease = exact_lookup(*slot.candidate))
            return lease;
    }
    if (slot.published) {
        if (const auto* lease = committed_lookup(*slot.published))
            return lease;
    }
    if (slot.previous_published) {
        if (const auto* lease = committed_lookup(*slot.previous_published))
            return lease;
    }
    return supplemental ? exact_lookup(*supplemental) : nullptr;
}

} // namespace

const AssetLease<FontAsset>*
AssetManager::leased_font_on_owner(const FontAssetRequest& request,
                                   AssetLeaseLookupScope scope) const noexcept
{
    const auto resolved = canonical_font_source_request(request, m_font_config);
    const auto key = make_font_cache_key(resolved, m_source_generation);
    if (m_leases == nullptr)
        return nullptr;
    return find_leased_asset<AssetLease<FontAsset>>(
        m_leases->slot(scope), m_leases->supplemental,
        [&](const auto& set) { return set.find_font(key); },
        [&](const auto& set) { return set.find_font_by_identity(key.stable_identity); });
}

const AssetLease<TextureAsset>*
AssetManager::leased_texture_on_owner(const TextureAssetRequest& request,
                                      AssetLeaseLookupScope scope) const noexcept
{
    const auto key = make_texture_cache_key(request, m_source_generation);
    if (m_leases == nullptr)
        return nullptr;
    return find_leased_asset<AssetLease<TextureAsset>>(
        m_leases->slot(scope), m_leases->supplemental,
        [&](const auto& set) { return set.find_texture(key); },
        [&](const auto& set) { return set.find_texture_by_identity(key.stable_identity); });
}

const AssetLease<ModelAsset>*
AssetManager::leased_model_on_owner(const ModelAssetRequest& request,
                                    AssetLeaseLookupScope scope) const noexcept
{
    const auto key = make_model_cache_key(request, m_source_generation);
    if (m_leases == nullptr)
        return nullptr;
    return find_leased_asset<AssetLease<ModelAsset>>(
        m_leases->slot(scope), m_leases->supplemental,
        [&](const auto& set) { return set.find_model(key); },
        [&](const auto& set) { return set.find_model_by_identity(key.stable_identity); });
}

const AssetLease<HotspotMaskAsset>*
AssetManager::leased_hotspot_mask_on_owner(const HotspotMaskAssetRequest& request,
                                           AssetLeaseLookupScope scope) const noexcept
{
    const auto key = make_hotspot_mask_cache_key(request, m_source_generation);
    if (m_leases == nullptr)
        return nullptr;
    return find_leased_asset<AssetLease<HotspotMaskAsset>>(
        m_leases->slot(scope), m_leases->supplemental,
        [&](const auto& set) { return set.find_hotspot_mask(key); },
        [&](const auto& set) { return set.find_hotspot_mask_by_identity(key.stable_identity); });
}

const AssetLease<ShaderProgramAsset>*
AssetManager::leased_shader_program_on_owner(const ShaderProgramAssetRequest& request,
                                             AssetLeaseLookupScope scope) const noexcept
{
    const auto key = make_shader_program_cache_key(request, m_source_generation);
    if (m_leases == nullptr)
        return nullptr;
    return find_leased_asset<AssetLease<ShaderProgramAsset>>(
        m_leases->slot(scope), m_leases->supplemental,
        [&](const auto& set) { return set.find_shader_program(key); },
        [&](const auto& set) { return set.find_shader_program_by_identity(key.stable_identity); });
}

const AssetLease<MaterialAsset>*
AssetManager::leased_material_on_owner(const MaterialAssetRequest& request,
                                       AssetLeaseLookupScope scope) const noexcept
{
    const auto key = make_material_cache_key(request, m_source_generation);
    if (m_leases == nullptr)
        return nullptr;
    return find_leased_asset<AssetLease<MaterialAsset>>(
        m_leases->slot(scope), m_leases->supplemental,
        [&](const auto& set) { return set.find_material(key); },
        [&](const auto& set) { return set.find_material_by_identity(key.stable_identity); });
}

const AssetLease<AudioAsset>*
AssetManager::leased_audio_on_owner(const AudioAssetRequest& request,
                                    AssetLeaseLookupScope scope) const noexcept
{
    const auto key = make_audio_cache_key(request, m_source_generation);
    if (m_leases == nullptr)
        return nullptr;
    return find_leased_asset<AssetLease<AudioAsset>>(
        m_leases->slot(scope), m_leases->supplemental,
        [&](const auto& set) { return set.find_audio(key); },
        [&](const auto& set) { return set.find_audio_by_identity(key.stable_identity); });
}

std::string AssetManager::describe_texture_lease_lookup_on_owner(const TextureAssetRequest& request,
                                                                 AssetLeaseLookupScope scope) const
{
    const auto key = make_texture_cache_key(request, m_source_generation);
    std::string result =
        "scope=" +
        std::string(scope == AssetLeaseLookupScope::Runtime ? "runtime" : "focused-preview") +
        " lookup=" + key.stable_identity + "@" + std::to_string(key.source_generation.value);
    if (m_leases == nullptr) {
        return result + " candidate=<none> published=<none> focused-candidate=<none> "
                        "focused-published=<none> supplemental=<none>";
    }

    const auto describe = [](const std::optional<StructuredAssetLeaseSet>& leases) {
        return leases ? leases->describe_texture_keys() : std::string{"<absent>"};
    };
    const auto& runtime = m_leases->slot(AssetLeaseLookupScope::Runtime);
    const auto& focused = m_leases->slot(AssetLeaseLookupScope::FocusedPreview);
    result += " candidate=[" + describe(runtime.candidate) + "]";
    result += " published=[" + describe(runtime.published) + "]";
    result += " previous-published=[" + describe(runtime.previous_published) + "]";
    result += " focused-candidate=[" + describe(focused.candidate) + "]";
    result += " focused-published=[" + describe(focused.published) + "]";
    result += " supplemental=[" + describe(m_leases->supplemental) + "]";
    return result;
}

bool AssetManager::exists(std::string_view logical_path) const
{
    const auto path = AssetPath::parse(logical_path);
    if (!path)
        return false;
    const auto* sources = sources_for(*path);
    if (!sources)
        return false;
    return std::any_of(sources->begin(), sources->end(),
                       [&](const auto& source) { return source->exists(*path); });
}

bool AssetManager::has_namespace(std::string_view namespace_name) const
{
    return valid_namespace(namespace_name) &&
           m_mounts.find(std::string(namespace_name)) != m_mounts.end();
}

std::vector<std::string> AssetManager::describe_mounts() const
{
    std::vector<std::string> result;
    for (const auto& [ns, sources] : m_mounts) {
        for (const auto& source : sources) {
            result.push_back(ns + ":/ -> " + source->describe() + " kind:" + source->kind() +
                             (source->writable() ? " writable" : " read-only"));
        }
    }
    return result;
}

TextureAssetRequest material_texture_request(ShaderRole role, std::string_view name,
                                             std::string_view source,
                                             MaterialTextureSampler sampler,
                                             TextureColorSpace color_space)
{
    TextureAssetRequest request{.path = std::string(source),
                                .sampler = physical_texture_sampler(sampler)};
    if (color_space == TextureColorSpace::Srgb ||
        (role == ShaderRole::ParticleDraw && name == "s_texColor") ||
        (role == ShaderRole::Engine3D &&
         (name == "s_baseColor" || name == "s_emissive" || name == "s_mtoonShade" ||
          name == "s_mtoonMatcap" || name == "s_mtoonRim"))) {
        const bool nearest = request.sampler == MaterialTextureSampler::ClampNearest;
        core::PreparedModelTextureSlot slot{};
        slot.wrap_u = slot.wrap_v = core::ModelWrap::ClampToEdge;
        request.model_sampling =
            model_texture_sampling(slot,
                                   nearest ? core::compiled::ImageSampling::Nearest
                                           : core::compiled::ImageSampling::Linear,
                                   TextureColorSpace::Srgb);
    }
    return request;
}

TextureAssetRequest
material_texture_override_request(const MaterialDefinition& material, std::string_view name,
                                  std::string_view source,
                                  std::optional<MaterialTextureSampler> image_sampler)
{
    const auto assignment =
        std::ranges::find(material.textures, name, &MaterialTextureAssignment::sampler);
    const bool declared = assignment != material.textures.end();
    const auto slot_sampler =
        declared ? assignment->filtering : MaterialTextureSampler::ClampLinear;
    return material_texture_request(
        material.role, name, source,
        material.role == ShaderRole::Engine3D ? slot_sampler : image_sampler.value_or(slot_sampler),
        declared ? assignment->color_space : TextureColorSpace::Linear);
}

core::DiagnosticResult<TextureAssetRequest> resolve_model_texture_request(
    const core::CompiledProject& project, std::string_view locale,
    const core::PreparedModelTextureSlot& slot, std::string_view embedded_path,
    const std::optional<core::AssetId>& asset_binding,
    const std::optional<core::AssetId>& occurrence_override, TextureColorSpace color_space)
{
    using Output = core::DiagnosticResult<TextureAssetRequest>;
    const auto& selected = occurrence_override ? occurrence_override : asset_binding;
    std::optional<core::compiled::ImageSampling> sampling;
    std::string_view path = embedded_path;
    if (selected) {
        const auto* image = project.resolve_asset(*selected, locale);
        if (!image || image->kind != core::compiled::AssetKind::Image || !image->sampling)
            return Output::failure({"assets.model_texture.invalid_image",
                                    "Model texture must resolve to an Image Asset."});
        path = image->path;
        sampling = image->sampling;
    }
    const auto parsed = AssetPath::parse_with_default_namespace(path);
    if (!parsed || parsed->empty() || parsed->namespace_name() != "project")
        return Output::failure({"assets.model_texture.invalid_path",
                                "Model texture requires a valid project resource path."});
    return Output::success({.path = parsed->logical_path(),
                            .model_sampling = model_texture_sampling(slot, sampling, color_space)});
}

} // namespace noveltea::assets
