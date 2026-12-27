#!/usr/bin/env node
import { readFile, writeFile } from 'node:fs/promises';

const root = new URL('../../', import.meta.url);
const registry = JSON.parse(
  await readFile(new URL('engine/contracts/stage-node-attachments.json', root), 'utf8'),
);
const { spaceRules, gridMesh, attachments, parameters } = registry;
const validContexts = new Set(['empty', 'drawable', 'cameraLight', 'composition']);
const ids = attachments.map((r) => r.id);
if (new Set(ids).size !== ids.length) throw new Error('Duplicate attachment ID');
for (const r of attachments) {
  for (const id of [...r.conflicts, ...r.requires, ...(r.requiresAny ?? []), ...(r.autoPairRequires ?? [])])
    if (!ids.includes(id)) throw new Error('Unknown attachment: ' + id);
  for (const id of r.autoPairRequires ?? [])
    if (!r.requires.includes(id)) throw new Error('autoPairRequires must be a subset of requires: ' + id);
  for (const context of r.commonContexts ?? [])
    if (!validContexts.has(context)) throw new Error('Unknown editor context: ' + context);
}

const layoutPairing = attachments.find((r) => r.id === 'layoutSurface')?.pairing;
if (!layoutPairing) throw new Error('Missing layoutSurface pairing contract');

const blendModes = attachments.find((r) => r.id === 'compositing')?.blendModes;
if (!blendModes) throw new Error('Missing compositing Blend Mode contract');
const compositing = attachments.find((r) => r.id === 'compositing');
if (!(compositing.maximumLocalEdge > 0) || !compositing.childClip?.spaces.length)
  throw new Error('Invalid compositing clip contract');
if (compositing.blur?.requires !== 'flatten' || !(compositing.blur.maximumRadius > 0))
  throw new Error('Invalid blur contract');
const { visualMask, emission } = compositing;
if (!visualMask.channels.includes(emission.defaultChannel))
  throw new Error('Invalid emission channel');
for (const [values, fallback] of [
  ['channels', 'defaultChannel'],
  ['coordinates', 'defaultCoordinates'],
  ['coverage', 'defaultCoverage'],
])
  if (!visualMask?.[values]?.includes(visualMask[fallback]))
    throw new Error('Invalid Visual Mask contract: ' + values);
const maskEnum = (name, table, values, fallback) => `enum class ${name} : std::uint8_t { ${values.join(', ')} };
inline constexpr std::array<std::string_view, ${values.length}> ${table}{{${values.map((v) => `"${v}"`).join(', ')}}};
inline constexpr ${name} default_${table} = ${name}::${fallback};`;
for (const mode of [blendModes.default, ...blendModes.requiresTransparentMesh])
  if (!blendModes.values.includes(mode)) throw new Error('Unknown Blend Mode: ' + mode);
const gridFits = ({ columns, rows }) =>
  [columns, rows].every(
    (axis) => Number.isInteger(axis) && axis >= 1 && axis <= gridMesh.maxCellsPerAxis,
  ) && (columns + 1) * (rows + 1) <= gridMesh.maxVertices;
// Index 0xffff is the WebGL2 primitive-restart marker.
if (gridMesh.maxVertices > 65535) throw new Error('gridMesh must stay below index 0xffff');
if (!gridMesh.suggested.every(gridFits)) throw new Error('Invalid suggested gridMesh');
for (const host of gridMesh.hosts) {
  const rule = attachments.find((r) => r.id === host.attachment);
  if (!rule?.spaces.includes(host.space))
    throw new Error('Invalid gridMesh host: ' + host.attachment);
}

const deformation = attachments.find((r) => r.id === 'deformation');
if (
  !deformation?.behaviors?.length ||
  !deformation.clocks.includes(deformation.defaultClock) ||
  !deformation.influence.channels.includes(deformation.influence.defaultChannel) ||
  deformation.displacement.defaultChannels.length !== 3 ||
  !deformation.displacement.defaultChannels.every((id) =>
    deformation.displacement.channels.includes(id),
  ) ||
  !deformation.ripple?.centerModes?.includes(deformation.ripple.defaultCenterMode)
)
  throw new Error('Invalid deformation contract');

// One typed description of every numeric control. A parameter ID is its path inside the attachment.
const parameterKey = (d) => [d.attachment, d.behavior ?? '', d.parameter].join('/');
const components = { number: 1, vector2: 2, rgb: 3 };
const parameterValues = (d) => (Array.isArray(d.default) ? d.default : [d.default]);
if (new Set(parameters.descriptors.map(parameterKey)).size !== parameters.descriptors.length)
  throw new Error('Duplicate Stage parameter');
for (const d of parameters.descriptors) {
  const rule = attachments.find((r) => r.id === d.attachment);
  const { minimum, exclusiveMinimum, maximum, nonzero, ...unknown } = d.domain;
  const values = parameterValues(d);
  if (
    !rule ||
    (rule.behaviors ? !rule.behaviors.includes(d.behavior) : d.behavior !== undefined) ||
    !components[d.type] ||
    values.length !== components[d.type] ||
    Array.isArray(d.default) !== components[d.type] > 1 ||
    !parameters.units.includes(d.unit) ||
    !(d.influences ?? []).every((slot) => parameters.influences.includes(slot)) ||
    !d.writers.length ||
    !d.writers.every((writer) => parameters.writers.includes(writer)) ||
    Object.keys(unknown).length ||
    (minimum !== undefined && exclusiveMinimum !== undefined) ||
    !values.every(
      (value) =>
        Number.isFinite(value) &&
        !(value < minimum) &&
        !(value <= exclusiveMinimum) &&
        !(value > maximum),
    ) ||
    (nonzero && values.every((value) => value === 0))
  )
    throw new Error('Invalid Stage parameter: ' + parameterKey(d));
}
// The attachment rule owns the blur limit; the descriptor must not drift from it.
const blurRule = attachments.find((r) => r.id === 'compositing').blur;
if (
  parameters.descriptors.find((d) => d.attachment === 'compositing' && d.parameter === 'blurRadius')
    ?.domain.maximum !== blurRule.maximumRadius
)
  throw new Error('Invalid Stage parameter: blurRadius must match the blur limit');
const emissionParameter = (id) =>
  parameters.descriptors.find((d) => d.attachment === 'compositing' && d.parameter === id);
const emissionStrength = emissionParameter('emission.strength');
const emissionTint = emissionParameter('emission.tint');
if (
  emissionStrength?.domain.maximum !== emission.maximumStrength ||
  emissionStrength.default !== emission.defaultStrength ||
  '#' +
    emissionTint?.default
      .map((v) =>
        Math.round(v * 255)
          .toString(16)
          .padStart(2, '0'),
      )
      .join('') !==
    emission.defaultTint
)
  throw new Error('Invalid Stage parameter: emission must match the attachment rule');
const cppName = (id) => id.replace(/-(.)/g, (_, letter) => letter.toUpperCase());
const cppNumber = (value) => (Number.isInteger(value) ? value + '.0' : String(value));
const cppBits = (names, all) => names.reduce((n, id) => n | (1 << all.indexOf(id)), 0) + 'u';

const mask = (names) => names.reduce((n, id) => n | (1 << ids.indexOf(id)), 0);

const cpp = `// Generated by scripts/contracts/generate-stage-node-attachments.mjs. Do not edit.
#pragma once
#ifndef NOVELTEA_CORE_STAGE_NODE_ATTACHMENT_REGISTRY_GENERATED_HPP
#define NOVELTEA_CORE_STAGE_NODE_ATTACHMENT_REGISTRY_GENERATED_HPP
// clang-format off
#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

namespace noveltea::stage_node_registry {
enum class Attachment { ${ids.join(', ')} };
struct Rule {
    std::string_view id;
    bool canvas, world, multi, billboard, primary;
    std::uint32_t conflicts, requires_mask, requires_any;
    bool requires_grid_mesh;
};
inline constexpr std::array<Rule, ${ids.length}> rules{{
${attachments
  .map((r) => {
    const conflictIds = ids.filter(
      (id) =>
        id !== r.id &&
        (r.conflicts.includes(id) ||
          attachments.find((x) => x.id === id).conflicts.includes(r.id) ||
          (r.group && attachments.find((x) => x.id === id).group === r.group)),
    );
    return `    {"${r.id}", ${[
      r.spaces.includes('canvas-2d'),
      r.spaces.includes('world-3d'),
      r.cardinality === 'multi',
      r.billboard,
      r.group === 'primary',
      mask(conflictIds),
      mask(r.requires),
      mask(r.requiresAny ?? []),
      Boolean(r.requiresGridMesh),
    ].join(', ')}},`;
  })
  .join('\n')}
}};
inline constexpr bool canvas_allows_billboard = ${Boolean(spaceRules['canvas-2d'].billboard)};
inline constexpr bool world_allows_billboard = ${Boolean(spaceRules['world-3d'].billboard)};
inline constexpr std::string_view layout_mesh_primitive = "${layoutPairing.meshPrimitive}";
inline constexpr bool layout_allows_mesh_material = ${Boolean(layoutPairing.meshMaterial)};
inline constexpr unsigned layout_max_regions = ${layoutPairing.maxInputRegions};
inline constexpr bool layout_requires_rectangular_regions = ${Boolean(layoutPairing.rectangularRegions)};
enum class BlendMode : std::uint8_t { ${blendModes.values.join(', ')} };
struct BlendModeRule {
    std::string_view id;
    BlendMode mode;
    bool requires_transparent_mesh;
};
inline constexpr std::array<BlendModeRule, ${blendModes.values.length}> blend_modes{{
${blendModes.values
  .map((mode) => `    {"${mode}", BlendMode::${mode}, ${blendModes.requiresTransparentMesh.includes(mode)}},`)
  .join('\n')}
}};
inline constexpr BlendMode default_blend_mode = BlendMode::${blendModes.default};
// Farthest edge of a node-local clip or group rectangle that keeps subpixel precision.
inline constexpr float maximum_local_edge = ${compositing.maximumLocalEdge}.0f;
// Blur radius limit in logical pixels of the group's drawing frame.
inline constexpr float maximum_blur_radius = ${compositing.blur.maximumRadius}.0f;
inline constexpr bool canvas_allows_child_clip = ${compositing.childClip.spaces.includes('canvas-2d')};
inline constexpr bool world_allows_child_clip = ${compositing.childClip.spaces.includes('world-3d')};
${maskEnum('VisualMaskChannel', 'visual_mask_channel', visualMask.channels, visualMask.defaultChannel)}
${maskEnum('VisualMaskCoordinates', 'visual_mask_coordinates', visualMask.coordinates, visualMask.defaultCoordinates)}
${maskEnum('VisualMaskCoverage', 'visual_mask_coverage', visualMask.coverage, visualMask.defaultCoverage)}
inline constexpr auto default_emission_channel = VisualMaskChannel::${emission.defaultChannel};
inline constexpr float maximum_emission_strength = ${emission.maximumStrength}.0f;
inline constexpr float default_emission_strength = ${emission.defaultStrength}.0f;
inline constexpr bool emission_requires_unmaterialed_mesh = ${emission.requiresUnmaterialedMesh};
inline constexpr bool visual_mask_requires_transparent_mesh = ${Boolean(visualMask.requiresTransparentMesh)};
${maskEnum('DeformationBehavior', 'deformation_behavior', deformation.behaviors, deformation.behaviors[0])}
${maskEnum('InfluenceChannel', 'influence_channel', deformation.influence.channels, deformation.influence.defaultChannel)}
${maskEnum('RippleCenterMode', 'ripple_center_mode', deformation.ripple.centerModes, deformation.ripple.defaultCenterMode)}
// Signed colors a Displacement Map may read, and the ones that move x, y and z by default.
inline constexpr std::array<std::string_view, ${deformation.displacement.channels.length}> displacement_channel{{${deformation.displacement.channels.map((v) => `"${v}"`).join(', ')}}};
inline constexpr std::array<std::uint8_t, 3> default_displacement_channels{{${deformation.displacement.defaultChannels.map((v) => deformation.displacement.channels.indexOf(v)).join(', ')}}};
inline constexpr std::array<std::string_view, ${deformation.clocks.length}> deformation_clock{{${deformation.clocks.map((v) => `"${v}"`).join(', ')}}};
inline constexpr std::string_view default_deformation_clock = "${deformation.defaultClock}";
enum class ParameterType : std::uint8_t { ${Object.keys(components).join(', ')} };
enum class ParameterWriter : std::uint8_t { ${parameters.writers.map(cppName).join(', ')} };
inline constexpr std::array<std::string_view, ${parameters.influences.length}> parameter_influences{{${parameters.influences.map((v) => `"${v}"`).join(', ')}}};
inline constexpr unsigned parameter_components(ParameterType type) noexcept
{
    constexpr std::array<unsigned, ${Object.keys(components).length}> counts{{${Object.values(components).join(', ')}}};
    return counts[static_cast<unsigned>(type)];
}
struct ParameterDescriptor {
    // The parameter is also its path inside the attachment.
    std::string_view attachment, behavior, parameter;
    ParameterType type;
    std::string_view unit;
    std::array<double, 3> default_value;
    double minimum, maximum;
    bool exclusive_minimum, nonzero;
    // Bits in parameter_influences order. Zero means the parameter takes no influence slot.
    std::uint32_t influences;
    std::uint32_t writers;
};
inline constexpr double unbounded_parameter = std::numeric_limits<double>::max();
inline constexpr std::array<ParameterDescriptor, ${parameters.descriptors.length}> parameters{{
${parameters.descriptors
  .map((d) => {
    const { minimum, exclusiveMinimum, maximum, nonzero } = d.domain;
    const low = minimum ?? exclusiveMinimum;
    return `    {"${d.attachment}", "${d.behavior ?? ''}", "${d.parameter}", ParameterType::${d.type}, "${d.unit}", {${parameterValues(d).map(cppNumber).join(', ')}}, ${low === undefined ? '-unbounded_parameter' : cppNumber(low)}, ${maximum === undefined ? 'unbounded_parameter' : cppNumber(maximum)}, ${exclusiveMinimum !== undefined}, ${Boolean(nonzero)}, ${cppBits(d.influences ?? [], parameters.influences)}, ${cppBits(d.writers, parameters.writers)}},`;
  })
  .join('\n')}
}};
// Names one numeric control. Leave behavior or influence empty where they do not apply.
struct ParameterAddress {
    std::string_view attachment, behavior, influence, parameter;
};
enum class ParameterError : std::uint8_t { none, unknown_address, invalid_influence, unsupported_writer };
struct ParameterLookup {
    const ParameterDescriptor* descriptor = nullptr;
    ParameterError error = ParameterError::unknown_address;
};
inline constexpr ParameterLookup resolve_parameter(const ParameterAddress& address,
                                                   ParameterWriter writer) noexcept
{
    for (const auto& item : parameters) {
        if (item.attachment != address.attachment || item.behavior != address.behavior ||
            item.parameter != address.parameter)
            continue;
        if (address.influence.empty() != (item.influences == 0))
            return {nullptr, ParameterError::invalid_influence};
        if (item.influences) {
            unsigned slot = 0;
            while (slot < parameter_influences.size() &&
                   parameter_influences[slot] != address.influence)
                ++slot;
            if (slot == parameter_influences.size() || !(item.influences & (1u << slot)))
                return {nullptr, ParameterError::invalid_influence};
        }
        if (!(item.writers & (1u << static_cast<unsigned>(writer))))
            return {nullptr, ParameterError::unsupported_writer};
        return {&item, ParameterError::none};
    }
    return {};
}
// A canonical path joins the present address parts with dots, attachment first.
inline constexpr ParameterLookup resolve_parameter_path(std::string_view path,
                                                        ParameterWriter writer) noexcept
{
    const auto take = [](std::string_view& rest, std::string_view part) {
        if (rest.size() <= part.size() || !rest.starts_with(part) || rest[part.size()] != '.')
            return false;
        rest.remove_prefix(part.size() + 1);
        return true;
    };
    for (const auto& item : parameters) {
        auto rest = path;
        if (!take(rest, item.attachment) || (!item.behavior.empty() && !take(rest, item.behavior)))
            continue;
        std::string_view influence;
        if (item.influences)
            for (const auto slot : parameter_influences)
                if (take(rest, slot)) {
                    influence = slot;
                    break;
                }
        if (rest == item.parameter)
            return resolve_parameter({item.attachment, item.behavior, influence, item.parameter},
                                     writer);
    }
    return {};
}
inline constexpr bool parameter_accepts(const ParameterDescriptor& item,
                                        std::span<const double> value) noexcept
{
    if (value.size() != parameter_components(item.type))
        return false;
    bool zero = true;
    for (const double component : value) {
        // Written so that NaN fails.
        if (!(component >= item.minimum && component <= item.maximum) ||
            (item.exclusive_minimum && component == item.minimum))
            return false;
        zero = zero && component == 0;
    }
    return !item.nonzero || !zero;
}
inline constexpr bool blend_mode_requires_transparent_mesh(BlendMode mode) noexcept
{
    return blend_modes[static_cast<unsigned>(mode)].requires_transparent_mesh;
}
using Counts = std::array<unsigned, rules.size()>;
struct GridMeshHost {
    Attachment attachment;
    bool canvas, world;
    std::string_view mesh_primitive;
};
inline constexpr std::uint32_t grid_mesh_max_cells = ${gridMesh.maxCellsPerAxis};
inline constexpr std::uint32_t grid_mesh_max_vertices = ${gridMesh.maxVertices};
inline constexpr std::array<GridMeshHost, ${gridMesh.hosts.length}> grid_mesh_hosts{{
${gridMesh.hosts
  .map(
    (host) =>
      `    {Attachment::${host.attachment}, ${host.space === 'canvas-2d'}, ${host.space === 'world-3d'}, "${host.meshPrimitive ?? ''}"},`,
  )
  .join('\n')}
}};
inline constexpr bool valid_grid_mesh(std::uint64_t columns, std::uint64_t rows) noexcept
{
    return columns && rows && columns <= grid_mesh_max_cells && rows <= grid_mesh_max_cells &&
           (columns + 1) * (rows + 1) <= grid_mesh_max_vertices;
}
// Neither space is set for a Composition, which is checked again when mounted.
inline constexpr bool grid_mesh_eligible(const Counts& counts, bool canvas, bool world,
                                         std::string_view mesh_primitive) noexcept
{
    for (const auto& host : grid_mesh_hosts)
        if (counts[static_cast<unsigned>(host.attachment)] && (!canvas || host.canvas) &&
            (!world || host.world) &&
            (host.mesh_primitive.empty() || host.mesh_primitive == mesh_primitive))
            return true;
    return false;
}
inline constexpr bool valid_billboard(bool canvas, bool world, bool billboard) noexcept
{
    if (!billboard)
        return true;
    if (canvas && !canvas_allows_billboard)
        return false;
    if (world && !world_allows_billboard)
        return false;
    return true;
}
inline constexpr bool valid_layout_panel_pairing(std::string_view mesh_primitive,
                                                 bool has_mesh_material, unsigned region_count,
                                                 bool all_regions_rectangular) noexcept
{
    if (mesh_primitive != layout_mesh_primitive)
        return false;
    if (!layout_allows_mesh_material && has_mesh_material)
        return false;
    if (region_count > layout_max_regions)
        return false;
    if (layout_requires_rectangular_regions && !all_regions_rectangular)
        return false;
    return true;
}
struct InvalidAttachment {
    std::string_view id;
    std::string_view conflicts_with;
    bool primary_pair = false;

    constexpr bool empty() const noexcept { return id.empty(); }
};
inline constexpr InvalidAttachment validate(const Counts& counts, bool canvas, bool world,
                                            bool billboard) noexcept
{
    std::uint32_t present = 0;
    for (unsigned i = 0; i < counts.size(); ++i)
        if (counts[i])
            present |= 1u << i;
    for (unsigned i = 0; i < counts.size(); ++i) {
        const auto& r = rules[i];
        if (!counts[i])
            continue;
        if (present & r.conflicts)
            for (unsigned j = 0; j < counts.size(); ++j)
                if ((present & r.conflicts) & (1u << j))
                    return {r.id, rules[j].id, r.primary && rules[j].primary};
        if ((!r.multi && counts[i] > 1) || (canvas && !r.canvas) || (world && !r.world) ||
            (billboard && !r.billboard) || (present & r.requires_mask) != r.requires_mask ||
            (r.requires_any && !(present & r.requires_any)))
            return {r.id, {}};
    }
    return {};
}
} // namespace noveltea::stage_node_registry
// clang-format on
#endif // NOVELTEA_CORE_STAGE_NODE_ATTACHMENT_REGISTRY_GENERATED_HPP
`;

function formatTsKey(key) {
  return /^[A-Za-z_$][A-Za-z0-9_$]*$/u.test(key) ? key : `'${key}'`;
}

function formatTs(value, indent = 0) {
  const pad = ' '.repeat(indent);
  const nextPad = ' '.repeat(indent + 2);
  if (typeof value === 'string') return `'${value.replace(/\\/gu, '\\\\').replace(/'/gu, "\\'")}'`;
  if (typeof value === 'number' || typeof value === 'boolean' || value === null)
    return String(value);
  if (Array.isArray(value)) {
    if (value.length === 0) return '[]';
    const inline = `[${value.map((item) => formatTs(item, indent + 2)).join(', ')}]`;
    if (!inline.includes('\n') && indent + inline.length <= 86) return inline;
    return `[\n${value.map((item) => `${nextPad}${formatTs(item, indent + 2)},`).join('\n')}\n${pad}]`;
  }
  const entries = Object.entries(value);
  if (entries.length === 0) return '{}';
  return `{\n${entries
    .map(([key, item]) => `${nextPad}${formatTsKey(key)}: ${formatTs(item, indent + 2)},`)
    .join('\n')}\n${pad}}`;
}

const ts = `// Generated by scripts/contracts/generate-stage-node-attachments.mjs. Do not edit.

export const stageNodeSpaceRules = ${formatTs(spaceRules)} as const;

export const stageNodeGridMeshRules = ${formatTs(gridMesh)} as const;

export const stageNodeParameterContract = ${formatTs(parameters)} as const;

export const stageNodeAttachmentRegistry = ${formatTs(attachments)} as const;
`;

for (const [path, content] of [
  ['engine/include/noveltea/core/stage_node_attachment_registry.generated.hpp', cpp],
  ['editor/src/shared/project-schema/stage-node-attachment-registry.generated.ts', ts],
]) {
  const url = new URL(path, root);
  if (process.argv.includes('--check')) {
    if ((await readFile(url, 'utf8')) !== content) throw new Error('Stale generated file: ' + path);
  } else {
    await writeFile(url, content);
  }
}
