#include "noveltea/core/composition_contract.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>

namespace noveltea::core {
namespace {
Result<void, Diagnostics> invalid(std::string_view path, std::string message)
{
    return Result<void, Diagnostics>::failure({Diagnostic{.code = "composition.contract",
                                                          .message = std::move(message),
                                                          .json_pointer = std::string(path)}});
}

bool numeric(CompositionInputKind kind)
{
    return kind == CompositionInputKind::Number || kind == CompositionInputKind::Integer;
}

bool vector(CompositionInputKind kind)
{
    return kind == CompositionInputKind::Vec2 || kind == CompositionInputKind::Vec3;
}

bool valid_name(const std::string& name)
{
    return !name.empty() && name.find_first_of("./~") == std::string::npos;
}

std::optional<Color> parse_color(std::string_view value)
{
    if ((value.size() != 7 && value.size() != 9) || value.front() != '#')
        return std::nullopt;
    unsigned channels[4]{0, 0, 0, 255};
    for (std::size_t i = 0; i < (value.size() - 1) / 2; ++i) {
        const auto* start = value.data() + 1 + i * 2;
        const auto parsed = std::from_chars(start, start + 2, channels[i], 16);
        if (parsed.ec != std::errc{} || parsed.ptr != start + 2)
            return std::nullopt;
    }
    return Color::from_rgba8(channels[0], channels[1], channels[2], channels[3]);
}

double srgb_to_linear(double value) noexcept
{
    return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

double linear_to_srgb(double value) noexcept
{
    const double clamped = std::clamp(value, 0.0, 1.0);
    return clamped <= 0.0031308 ? clamped * 12.92 : 1.055 * std::pow(clamped, 1.0 / 2.4) - 0.055;
}

CompositionValue normalized(const CompositionInputType& type, const CompositionValue& value)
{
    if (type.kind == CompositionInputKind::Color)
        if (const auto* text = std::get_if<std::string>(&value))
            return *parse_color(*text);
    return value;
}
} // namespace

std::string composition_pointer_child(std::string_view path, std::string_view key)
{
    std::string result(path);
    result += '/';
    for (char c : key) {
        if (c == '~')
            result += "~0";
        else if (c == '/')
            result += "~1";
        else
            result += c;
    }
    return result;
}

Result<void, Diagnostics> validate_composition_type(const CompositionInputType& type,
                                                    std::string_view path)
{
    using K = CompositionInputKind;
    if (type.kind == K::Enum) {
        std::set<std::string> unique(type.enum_values.begin(), type.enum_values.end());
        if (unique.empty() || unique.size() != type.enum_values.size() || unique.contains(""))
            return invalid(composition_pointer_child(path, "values"),
                           "Enum requires non-empty unique string values");
    } else if (!type.enum_values.empty()) {
        return invalid(composition_pointer_child(path, "values"), "Only enum has values");
    }
    if (type.kind == K::Asset) {
        const std::set<compiled::AssetKind> unique(type.allowed_kinds.begin(),
                                                   type.allowed_kinds.end());
        if (unique.empty() || unique.size() != type.allowed_kinds.size() ||
            *unique.rbegin() > compiled::AssetKind::Model)
            return invalid(composition_pointer_child(path, "allowedKinds"),
                           "Asset input requires unique allowed asset kinds");
    } else if (!type.allowed_kinds.empty()) {
        return invalid(composition_pointer_child(path, "allowedKinds"),
                       "Only an asset input has allowed asset kinds");
    }
    if (type.kind == K::TextStyle) {
        const std::set<TextStyleId> unique(type.allowed_styles.begin(), type.allowed_styles.end());
        if (unique.empty() || unique.size() != type.allowed_styles.size())
            return invalid(composition_pointer_child(path, "allowedStyles"),
                           "Text Style input requires non-empty unique allowed styles");
    } else if (!type.allowed_styles.empty()) {
        return invalid(composition_pointer_child(path, "allowedStyles"),
                       "Only a Text Style input has allowed styles");
    }
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> validate_composition_value(const CompositionInputType& type,
                                                     const CompositionValue& value,
                                                     std::string_view path,
                                                     const CompositionAssetKinds* assets)
{
    using K = CompositionInputKind;
    const auto checked = validate_composition_type(type, path);
    if (!checked)
        return checked;
    const auto finite = [](float v) { return std::isfinite(v); };
    const auto unit = [&](float v) { return finite(v) && v >= 0 && v <= 1; };
    bool matches = false;
    switch (type.kind) {
    case K::Boolean:
        matches = std::holds_alternative<bool>(value);
        break;
    case K::Integer:
        matches = std::holds_alternative<std::int64_t>(value);
        break;
    case K::Number:
        matches = std::holds_alternative<std::int64_t>(value) ||
                  (std::holds_alternative<double>(value) && std::isfinite(std::get<double>(value)));
        break;
    case K::String:
        matches = std::holds_alternative<std::string>(value);
        break;
    case K::Enum:
        if (const auto* v = std::get_if<std::string>(&value))
            matches = std::ranges::find(type.enum_values, *v) != type.enum_values.end();
        break;
    case K::Color:
        if (const auto* v = std::get_if<Color>(&value))
            matches = unit(v->r) && unit(v->g) && unit(v->b) && unit(v->a);
        else if (const auto* text = std::get_if<std::string>(&value))
            matches = parse_color(*text).has_value();
        break;
    case K::Vec2:
        if (const auto* v = std::get_if<Vec2>(&value))
            matches = finite(v->x) && finite(v->y);
        break;
    case K::Vec3:
        if (const auto* v = std::get_if<Vec3>(&value))
            matches = finite(v->x) && finite(v->y) && finite(v->z);
        break;
    case K::Asset:
        if (const auto* v = std::get_if<AssetId>(&value)) {
            matches = true;
            if (assets) {
                const auto found = assets->find(*v);
                matches = found != assets->end() &&
                          std::ranges::find(type.allowed_kinds, found->second) !=
                              type.allowed_kinds.end();
            }
        }
        break;
    case K::Animation:
        matches = std::holds_alternative<AnimationId>(value);
        break;
    case K::Material:
        matches = std::holds_alternative<MaterialId>(value);
        break;
    case K::MotionTrack:
        matches = std::holds_alternative<MotionTrackId>(value);
        break;
    case K::TextStyle:
        if (const auto* v = std::get_if<TextStyleId>(&value))
            matches = std::ranges::find(type.allowed_styles, *v) != type.allowed_styles.end();
        break;
    }
    return matches ? Result<void, Diagnostics>::success()
                   : invalid(path, "Value does not match the declared Composition input type");
}

Result<void, Diagnostics> validate_composition_contract(const CompositionContract& contract,
                                                        std::string_view path,
                                                        const CompositionAssetKinds* assets)
{
    for (const auto& [name, input] : contract.inputs) {
        const auto p = composition_pointer_child(composition_pointer_child(path, "inputs"), name);
        if (!valid_name(name))
            return invalid(p, "Invalid Composition input name");
        if (auto checked = validate_composition_type(input.type, p); !checked)
            return checked;
        if (auto checked = validate_composition_value(
                input.type, input.default_value, composition_pointer_child(p, "default"), assets);
            !checked)
            return checked;
        if (input.viewport_handle && !vector(input.type.kind))
            return invalid(composition_pointer_child(p, "viewportHandle"),
                           "A viewport handle requires a vector input");
        for (const auto* hint : {&input.min, &input.max, &input.step})
            if (*hint &&
                ((!numeric(input.type.kind) && !vector(input.type.kind)) || !std::isfinite(**hint)))
                return invalid(p, "Invalid numeric editor hint");
        if ((input.min && input.max && *input.min > *input.max) || (input.step && *input.step <= 0))
            return invalid(p, "Invalid editor hint range or step");
    }
    for (const auto& [name, fields] : contract.signals) {
        const auto p = composition_pointer_child(composition_pointer_child(path, "signals"), name);
        if (!valid_name(name))
            return invalid(p, "Invalid Composition Signal name");
        for (const auto& [field, type] : fields) {
            const auto fp = composition_pointer_child(p, field);
            if (!valid_name(field))
                return invalid(fp, "Invalid Composition Signal field name");
            if (auto checked = validate_composition_type(type, fp); !checked)
                return checked;
        }
    }
    for (const auto& [name, surface] : contract.surfaces) {
        const auto p = composition_pointer_child(composition_pointer_child(path, "surfaces"), name);
        if (!valid_name(name))
            return invalid(p, "Invalid Composition surface export name");
        if (surface.node.empty() ||
            std::ranges::any_of(surface.node, [](const auto& id) { return id.text().empty(); }))
            return invalid(composition_pointer_child(p, "node"),
                           "Composition surface export requires a local Stage Node path");
        if (surface.export_name && !valid_name(*surface.export_name))
            return invalid(composition_pointer_child(p, "export"),
                           "Invalid child Composition surface export name");
    }
    return Result<void, Diagnostics>::success();
}

Result<CompositionInputs, Diagnostics>
resolve_composition_inputs(const CompositionContract& contract, const CompositionInputs& mount,
                           const CompositionInputs& desired, std::string_view path,
                           const CompositionAssetKinds* assets)
{
    CompositionInputs result;
    for (const auto& [name, input] : contract.inputs) {
        if (auto checked = validate_composition_value(
                input.type, input.default_value, composition_pointer_child(path, name), assets);
            !checked)
            return Result<CompositionInputs, Diagnostics>::failure(std::move(checked.error()));
        result.emplace(name, normalized(input.type, input.default_value));
    }
    for (const auto* layer : {&mount, &desired}) {
        for (const auto& [name, value] : *layer) {
            const auto p = composition_pointer_child(path, name);
            const auto found = contract.inputs.find(name);
            if (found == contract.inputs.end())
                return Result<CompositionInputs, Diagnostics>::failure(
                    invalid(p, "Unknown Composition input").error());
            if (auto checked = validate_composition_value(found->second.type, value, p, assets);
                !checked)
                return Result<CompositionInputs, Diagnostics>::failure(std::move(checked.error()));
            result.insert_or_assign(name, normalized(found->second.type, value));
        }
    }
    return Result<CompositionInputs, Diagnostics>::success(std::move(result));
}

std::optional<CompositionInputType> property_composition_type(const PropertyValueType& type)
{
    using K = CompositionInputKind;
    return std::visit(
        [](const auto& item) -> std::optional<CompositionInputType> {
            using P = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<P, BooleanPropertyType>)
                return CompositionInputType{K::Boolean};
            else if constexpr (std::is_same_v<P, IntegerPropertyType>)
                return CompositionInputType{K::Integer};
            else if constexpr (std::is_same_v<P, NumberPropertyType>)
                return CompositionInputType{K::Number};
            else if constexpr (std::is_same_v<P, StringPropertyType>)
                return CompositionInputType{K::String};
            else if constexpr (std::is_same_v<P, EnumPropertyType>)
                return CompositionInputType{K::Enum, item.values};
            else
                return std::nullopt;
        },
        type);
}

std::optional<CompositionValue> scalar_composition_value(const RuntimeValue& value)
{
    return std::visit(
        [](const auto& item) -> std::optional<CompositionValue> {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, std::int64_t> ||
                          std::is_same_v<T, double> || std::is_same_v<T, std::string>)
                return CompositionValue{item};
            return std::nullopt;
        },
        value);
}

bool composition_type_assignable(const CompositionInputType& source,
                                 const CompositionInputType& destination)
{
    using K = CompositionInputKind;
    if (source.kind == K::Integer && destination.kind == K::Number)
        return true;
    if (source.kind == K::Enum && destination.kind == K::String)
        return true;
    if (source.kind != destination.kind)
        return false;
    const auto subset = [](const auto& a, const auto& b) {
        return std::ranges::all_of(
            a, [&](const auto& v) { return std::ranges::find(b, v) != b.end(); });
    };
    return subset(source.enum_values, destination.enum_values) &&
           subset(source.allowed_kinds, destination.allowed_kinds) &&
           subset(source.allowed_styles, destination.allowed_styles);
}

CompositionInputKind
composition_response_endpoint_kind(const CompositionResponseEndpoint& endpoint) noexcept
{
    using K = CompositionInputKind;
    if (std::holds_alternative<double>(endpoint))
        return K::Number;
    if (std::holds_alternative<Vec2>(endpoint))
        return K::Vec2;
    if (std::holds_alternative<Vec3>(endpoint))
        return K::Vec3;
    return K::Color;
}

CompositionValue
composition_response_endpoint_value(const CompositionResponseEndpoint& endpoint) noexcept
{
    return std::visit([](const auto& item) -> CompositionValue { return item; }, endpoint);
}

double evaluate_material_curve(const MaterialCurveValue& curve, double t) noexcept
{
    if (curve.stops.empty())
        return t;
    const auto clamped = std::clamp(t, 0.0, 1.0);
    const auto& stops = curve.stops;
    const auto next = std::upper_bound(stops.begin(), stops.end(), clamped,
                                       [](double at, const auto& stop) { return at < stop.t; });
    if (next == stops.begin())
        return stops.front().value;
    const auto from = static_cast<std::size_t>(next - stops.begin()) - 1;
    if (next == stops.end())
        return stops[from].value;
    double progress = (clamped - stops[from].t) / (stops[from + 1].t - stops[from].t);
    if (stops[from].mode == MaterialCurveMode::Smooth)
        progress = progress * progress * (3.0 - 2.0 * progress);
    return std::lerp(stops[from].value, stops[from + 1].value, progress);
}

Result<void, Diagnostics> validate_response_mapping(const CompositionResponseMapping& mapping,
                                                    const CompositionInputType& source_type,
                                                    std::string_view path)
{
    if (!numeric(source_type.kind))
        return invalid(composition_pointer_child(path, "input"),
                       "Response Mapping requires a number or integer input");
    if (!std::isfinite(mapping.from[0]) || !std::isfinite(mapping.from[1]) ||
        !(mapping.from[0] < mapping.from[1]))
        return invalid(composition_pointer_child(path, "from"),
                       "Response Mapping requires from[0] < from[1]");
    if (mapping.to[0].index() != mapping.to[1].index())
        return invalid(composition_pointer_child(path, "to"),
                       "Response Mapping endpoints must have the same type");
    const auto endpoint_type =
        CompositionInputType{.kind = composition_response_endpoint_kind(mapping.to[0])};
    for (std::size_t i = 0; i < 2; ++i) {
        if (auto checked = validate_composition_value(
                endpoint_type, composition_response_endpoint_value(mapping.to[i]),
                composition_pointer_child(composition_pointer_child(path, "to"),
                                          std::to_string(i)));
            !checked)
            return checked;
    }
    if (mapping.curve && !valid_material_curve(*mapping.curve))
        return invalid(composition_pointer_child(path, "curve"),
                       "Response Mapping curve stops are invalid");
    return Result<void, Diagnostics>::success();
}

std::optional<CompositionValue> evaluate_response_mapping(const CompositionResponseMapping& mapping,
                                                          const CompositionValue& source) noexcept
{
    if (!(mapping.from[0] < mapping.from[1]) || mapping.to[0].index() != mapping.to[1].index())
        return std::nullopt;
    double raw = 0.0;
    if (const auto* number = std::get_if<double>(&source))
        raw = *number;
    else if (const auto* integer = std::get_if<std::int64_t>(&source))
        raw = static_cast<double>(*integer);
    else
        return std::nullopt;
    if (!std::isfinite(raw))
        return std::nullopt;
    double t = std::clamp((raw - mapping.from[0]) / (mapping.from[1] - mapping.from[0]), 0.0, 1.0);
    if (mapping.curve)
        t = std::clamp(evaluate_material_curve(*mapping.curve, t), 0.0, 1.0);
    if (const auto* from = std::get_if<double>(&mapping.to[0])) {
        const double to = std::get<double>(mapping.to[1]);
        return CompositionValue{std::lerp(*from, to, t)};
    }
    if (const auto* from = std::get_if<Vec2>(&mapping.to[0])) {
        const auto& to = std::get<Vec2>(mapping.to[1]);
        return CompositionValue{Vec2{static_cast<float>(std::lerp(from->x, to.x, t)),
                                     static_cast<float>(std::lerp(from->y, to.y, t))}};
    }
    if (const auto* from = std::get_if<Vec3>(&mapping.to[0])) {
        const auto& to = std::get<Vec3>(mapping.to[1]);
        return CompositionValue{Vec3{static_cast<float>(std::lerp(from->x, to.x, t)),
                                     static_cast<float>(std::lerp(from->y, to.y, t)),
                                     static_cast<float>(std::lerp(from->z, to.z, t))}};
    }
    const auto& from = std::get<Color>(mapping.to[0]);
    const auto& to = std::get<Color>(mapping.to[1]);
    return CompositionValue{Color{
        static_cast<float>(
            linear_to_srgb(std::lerp(srgb_to_linear(from.r), srgb_to_linear(to.r), t))),
        static_cast<float>(
            linear_to_srgb(std::lerp(srgb_to_linear(from.g), srgb_to_linear(to.g), t))),
        static_cast<float>(
            linear_to_srgb(std::lerp(srgb_to_linear(from.b), srgb_to_linear(to.b), t))),
        static_cast<float>(std::lerp(from.a, to.a, t)),
    }};
}

Result<CompositionInputs, Diagnostics>
resolve_composition_signal(const CompositionContract& contract, const CompositionInputs& inputs,
                           const CompositionSignalEmission& emission, std::string_view path,
                           const CompositionAssetKinds* assets)
{
    const auto fail = [&](std::string_view p, std::string message) {
        return Result<CompositionInputs, Diagnostics>::failure(
            invalid(p, std::move(message)).error());
    };
    const auto found = contract.signals.find(emission.name);
    if (found == contract.signals.end())
        return fail(composition_pointer_child(path, "name"), "Unknown Composition Signal");
    const auto payload_path = composition_pointer_child(path, "payload");
    CompositionInputs result;
    for (const auto& [name, source] : emission.payload) {
        const auto p = composition_pointer_child(payload_path, name);
        const auto field = found->second.find(name);
        if (field == found->second.end())
            return fail(p, "Unknown Composition Signal payload field");
        const CompositionValue* value = std::get_if<CompositionValue>(&source);
        if (!value) {
            const auto& reference = std::get<CompositionInputReference>(source);
            const auto input = contract.inputs.find(reference.input);
            const auto effective = inputs.find(reference.input);
            if (input == contract.inputs.end() || effective == inputs.end() ||
                !composition_type_assignable(input->second.type, field->second))
                return fail(composition_pointer_child(p, "input"), "Invalid signal input binding");
            value = &effective->second;
        }
        if (auto checked = validate_composition_value(
                field->second, *value,
                composition_pointer_child(
                    p, std::holds_alternative<CompositionValue>(source) ? "literal" : "input"),
                assets);
            !checked)
            return Result<CompositionInputs, Diagnostics>::failure(std::move(checked.error()));
        result.emplace(name, normalized(field->second, *value));
    }
    for (const auto& [name, type] : found->second) {
        (void)type;
        if (!result.contains(name))
            return fail(composition_pointer_child(payload_path, name),
                        "Missing Composition Signal payload field");
    }
    return Result<CompositionInputs, Diagnostics>::success(std::move(result));
}
} // namespace noveltea::core
