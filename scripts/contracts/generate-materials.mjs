#!/usr/bin/env node

import { createHash } from 'node:crypto';
import { readFile, writeFile } from 'node:fs/promises';
import path from 'node:path';
import process from 'node:process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const registryPath = path.join(root, 'engine', 'contracts', 'materials.json');
const tsOutputPath = path.join(
  root,
  'editor',
  'src',
  'shared',
  'project-schema',
  'material-contract-registry.generated.ts',
);
const cppOutputPath = path.join(
  root,
  'engine',
  'src',
  'render',
  'material_contract_registry.generated.hpp',
);
const checkOnly = process.argv.includes('--check');
const printTs = process.argv.includes('--print-ts');
const printCpp = process.argv.includes('--print-cpp');

function fail(message) {
  throw new Error(`Material contract registry: ${message}`);
}

function canonicalize(value) {
  if (Array.isArray(value)) return value.map(canonicalize);
  if (value && typeof value === 'object') {
    return Object.fromEntries(
      Object.keys(value)
        .sort()
        .map((key) => [key, canonicalize(value[key])]),
    );
  }
  return value;
}

function canonicalJson(value) {
  return JSON.stringify(canonicalize(value));
}

function sha256(value) {
  return `sha256:${createHash('sha256').update(value).digest('hex')}`;
}

function expectArray(value, label) {
  if (!Array.isArray(value)) fail(`${label} must be an array.`);
  return value;
}

function expectPolicy(value, supported, label) {
  if (expectArray(value, label).length < 1 || new Set(value).size !== value.length ||
      value.some((entry) => !supported.includes(entry)))
    fail(`${label} must list one or more of: ${supported.join(', ')}.`);
}

function expectObject(value, label) {
  if (!value || typeof value !== 'object' || Array.isArray(value)) fail(`${label} must be an object.`);
  return value;
}

function expectString(value, label) {
  if (typeof value !== 'string' || value.length === 0) fail(`${label} must be a non-empty string.`);
  return value;
}

function uniqueIds(values, label) {
  const ids = values.map((value, index) => expectString(value.id, `${label}[${index}].id`));
  if (new Set(ids).size !== ids.length) fail(`${label} ids must be unique.`);
  return ids;
}

function validateRegistry(registry) {
  expectObject(registry, 'root');
  if (registry.schema !== 'noveltea.material-contract-registry') fail('schema identity is invalid.');
  if (registry.version !== 1) fail('version must remain 1 while NovelTea is unreleased.');

  const fingerprint = expectObject(registry.fingerprint, 'fingerprint');
  if (fingerprint.algorithm !== 'sha256') fail('fingerprint.algorithm must be sha256.');
  if (fingerprint.encoding !== 'canonical-json-v1')
    fail('fingerprint.encoding must be canonical-json-v1.');
  const expectedIncludes = [
    'contractIdentity',
    'role.id',
    'role.reservedInterface',
    'role.standardSemanticAvailability',
    'role.pipelineState',
    'preset.capabilities',
    'preset.defaultParameters',
    'preset.shader',
    'preset.preview.fixture',
  ];
  if (JSON.stringify(fingerprint.includes) !== JSON.stringify(expectedIncludes))
    fail('fingerprint.includes does not match the supported canonical input set.');

  const roles = expectArray(registry.roles, 'roles');
  const presets = expectArray(registry.presets, 'presets');
  const roleIds = uniqueIds(roles, 'roles');
  const presetIds = uniqueIds(presets, 'presets');
  const expectedRoleIds = [
    'engine-2d',
    'active-text',
    'rmlui-decorator',
    'postprocess',
    'hotspot-overlay',
    'transition',
    'engine-3d',
    'simulation',
    'particle-process',
    'particle-draw',
  ];
  const expectedPresetIds = [
    'engine-2d',
    'active-text',
    'typewriter-fade',
    'fade-across',
    'wave',
    'shake',
    'tremble',
    'nod',
    'pop',
    'glow-pulse',
    'glitch',
    'dissolve',
    'rmlui-decorator',
    'postprocess-tint',
    'hotspot-overlay-alpha',
    'hotspot-overlay-custom',
    'transition-dissolve',
    'transition-rule-mask',
    'transition-wipe',
    'transition-iris',
    'engine-3d-unlit',
    'engine-3d-pbr',
    'engine-3d-toon',
    'engine-3d-mtoon',
    'simulation-shallow-water',
    'simulation-trail-fade',
    'particle-process-standard',
    'particle-draw-standard',
  ];
  if (JSON.stringify(roleIds) !== JSON.stringify(expectedRoleIds))
    fail('roles must define exactly the ten current Material roles in canonical order.');
  if (JSON.stringify(presetIds) !== JSON.stringify(expectedPresetIds))
    fail('presets must define exactly the twenty-eight current Material presets in canonical order.');

  const roleSet = new Set(roleIds);
  const stagedUniformRoleIds = [
    'engine-2d', 'engine-3d', 'simulation', 'particle-process', 'particle-draw',
  ];
  for (const [index, role] of roles.entries()) {
    const base = `roles[${index}]`;
    const reserved = expectObject(role.reservedInterface, `${base}.reservedInterface`);
    for (const key of [
      'attributes',
      'varyings',
      'predefinedUniforms',
      'rendererUniforms',
      'samplers',
    ])
      expectArray(reserved[key], `${base}.reservedInterface.${key}`);
    expectArray(role.standardSemanticAvailability, `${base}.standardSemanticAvailability`);
    expectObject(role.pipelineState, `${base}.pipelineState`);
    // Kept out of the fingerprint: only programs that declare a LUT parameter depend on it.
    if (!Number.isInteger(role.parameterLutStage) || role.parameterLutStage < 0 ||
        role.parameterLutStage > 15)
      fail(`${base}.parameterLutStage must be a WebGL 2 sampler stage.`);
    if (reserved.samplers.some((sampler) =>
        sampler.stage === role.parameterLutStage && sampler.sourceOwnership === 'renderer'))
      fail(`${base}.parameterLutStage collides with a renderer sampler.`);

    if (stagedUniformRoleIds.includes(role.id)) {
      for (const uniform of reserved.rendererUniforms) {
        if (!['vertex', 'fragment'].includes(uniform.stage))
          fail(`${base}: ${role.id} renderer uniform '${uniform.name}' requires a stage.`);
        if (!Number.isInteger(uniform.arraySize) || uniform.arraySize < 1 ||
            uniform.arraySize > (uniform.physicalType === 'mat4' ? 4 : 12) ||
            !['vec4', 'mat4'].includes(uniform.physicalType))
          fail(`${base}: ${role.id} renderer uniform '${uniform.name}' has an invalid physical ABI.`);
      }
    }

    const samplerNames = new Set();
    const samplerStages = new Map();
    for (const [samplerIndex, sampler] of reserved.samplers.entries()) {
      const samplerBase = `${base}.reservedInterface.samplers[${samplerIndex}]`;
      expectString(sampler.name, `${samplerBase}.name`);
      expectString(sampler.semantic, `${samplerBase}.semantic`);
      expectString(sampler.physicalType, `${samplerBase}.physicalType`);
      expectString(sampler.sourceOwnership, `${samplerBase}.sourceOwnership`);
      if (!Number.isInteger(sampler.stage) || sampler.stage < 0 || sampler.stage > 255)
        fail(`${samplerBase}.stage must be a uint8 stage.`);
      expectArray(sampler.addressPolicy, `${samplerBase}.addressPolicy`);
      expectArray(sampler.filterPolicy, `${samplerBase}.filterPolicy`);
      if (sampler.addressPolicy.length < 1 || sampler.addressPolicy.length > 3)
        fail(`${samplerBase}.addressPolicy must contain one to three values.`);
      if (sampler.filterPolicy.length < 1 || sampler.filterPolicy.length > 3)
        fail(`${samplerBase}.filterPolicy must contain one to three values.`);
      if (sampler.sourceOwnership === 'author') {
        expectPolicy(sampler.colorSpacePolicy, ['linear', 'srgb'], `${samplerBase}.colorSpacePolicy`);
        expectPolicy(sampler.alphaPolicy, ['straight', 'premultiplied'], `${samplerBase}.alphaPolicy`);
      } else if ('colorSpacePolicy' in sampler || 'alphaPolicy' in sampler) {
        fail(`${samplerBase}: the renderer owns how its own textures are interpreted.`);
      }
      if (samplerNames.has(sampler.name)) fail(`${base} reuses reserved sampler name '${sampler.name}'.`);
      // Renderer samplers may share a stage only when no program can declare both.
      const occupant = samplerStages.get(sampler.stage);
      if ('alternativeTo' in sampler) {
        if (
          occupant?.name !== sampler.alternativeTo ||
          occupant.sourceOwnership !== 'renderer' ||
          sampler.sourceOwnership !== 'renderer'
        )
          fail(`${samplerBase}.alternativeTo must name an earlier renderer sampler at the same stage.`);
      } else if (occupant) fail(`${base} reuses reserved sampler stage ${sampler.stage}.`);
      samplerNames.add(sampler.name);
      samplerStages.set(sampler.stage, sampler);
    }
  }

  for (const [index, preset] of presets.entries()) {
    const base = `presets[${index}]`;
    const id = expectString(preset.id, `${base}.id`);
    const role = expectString(preset.role, `${base}.role`);
    if (!roleSet.has(role)) fail(`${base}.role references unknown role '${role}'.`);
    if (preset.contractIdentity !== `noveltea.material-preset:${id}:1`)
      fail(`${base}.contractIdentity must preserve the current V1 identity.`);
    expectObject(preset.shader, `${base}.shader`);
    expectObject(preset.shader.standardUniforms, `${base}.shader.standardUniforms`);
    expectObject(preset.capabilities, `${base}.capabilities`);
    expectObject(preset.defaultParameters, `${base}.defaultParameters`);
    expectObject(preset.preview, `${base}.preview`);

    const roleContract = roles.find((candidate) => candidate.id === role);
    if ('parameterLut' in preset && preset.parameterLut !== false)
      fail(`${base}.parameterLut may only be false.`);
    if (preset.parameterLut !== false && roleContract.reservedInterface.samplers.some((sampler) =>
        sampler.stage === roleContract.parameterLutStage &&
        ['required', 'optional'].includes(preset.capabilities.samplers?.[sampler.name])))
      fail(`${base} enables a sampler on the parameter LUT stage.`);
    const standardSemantics = new Set(
      roleContract.standardSemanticAvailability.map((entry) => entry.semantic),
    );
    for (const [name, semantic] of Object.entries(preset.shader.standardUniforms)) {
      expectString(name, `${base}.shader.standardUniforms name`);
      expectString(semantic, `${base}.shader.standardUniforms.${name}`);
      if (!standardSemantics.has(semantic))
        fail(`${base}.shader.standardUniforms.${name} references unavailable semantic '${semantic}'.`);
    }
    const reservedSamplers = new Set(roleContract.reservedInterface.samplers.map((sampler) => sampler.name));
    for (const [slot, state] of Object.entries(preset.capabilities.samplers ?? {})) {
      if (!reservedSamplers.has(slot)) fail(`${base} declares unknown reserved sampler '${slot}'.`);
      if (!['required', 'optional', 'disabled'].includes(state))
        fail(`${base}.capabilities.samplers.${slot} has invalid state '${state}'.`);
    }
    const reservedUniforms = new Set(roleContract.reservedInterface.rendererUniforms.map((uniform) => uniform.name));
    for (const [slot, state] of Object.entries(preset.capabilities.uniforms ?? {})) {
      if (!reservedUniforms.has(slot)) fail(`${base} declares unknown renderer uniform '${slot}'.`);
      if (!['optional', 'disabled'].includes(state))
        fail(`${base}.capabilities.uniforms.${slot} has invalid state '${state}'.`);
    }
    if (stagedUniformRoleIds.includes(preset.role) &&
        Object.keys(preset.capabilities.uniforms ?? {}).length !== reservedUniforms.size)
      fail(`${base} must declare every ${preset.role} renderer uniform capability.`);
  }

  return { roles, presets, roleIds, presetIds };
}

function fingerprintInput(role, preset) {
  return {
    contractIdentity: preset.contractIdentity,
    role: {
      id: role.id,
      reservedInterface: role.reservedInterface,
      standardSemanticAvailability: role.standardSemanticAvailability,
      pipelineState: role.pipelineState,
    },
    preset: {
      capabilities: preset.capabilities,
      defaultParameters: preset.defaultParameters,
      shader: preset.shader,
      preview: { fixture: preset.preview.fixture },
    },
  };
}

function withFingerprints(registry) {
  const rolesById = new Map(registry.roles.map((role) => [role.id, role]));
  return {
    ...registry,
    presets: registry.presets.map((preset) => ({
      ...preset,
      contractFingerprint: sha256(canonicalJson(fingerprintInput(rolesById.get(preset.role), preset))),
    })),
  };
}

function tsString(value) {
  return `'${String(value).replaceAll('\\', '\\\\').replaceAll("'", "\\'")}'`;
}

function tsTuple(values) {
  return `[\n${values.map((value) => `  ${tsString(value)},`).join('\n')}\n]`;
}

function generatedTs(registry) {
  const roleIds = registry.roles.map((role) => role.id);
  const presetIds = registry.presets.map((preset) => preset.id);
  const fingerprintEntries = registry.presets
    .map((preset) => {
      const key = /^[A-Za-z_$][\w$]*$/.test(preset.id) ? preset.id : tsString(preset.id);
      const line = `  ${key}: ${tsString(preset.contractFingerprint)},`;
      return line.length <= 100
        ? line
        : `  ${key}:\n    ${tsString(preset.contractFingerprint)},`;
    })
    .join('\n');
  const projectedPresets = registry.presets
    .map(
      (preset, index) =>
        `    {\n      ...registry.presets[${index}],\n      contractFingerprint: materialContractFingerprints[${tsString(preset.id)}],\n    },`,
    )
    .join('\n');
  return `// AUTO-GENERATED by scripts/contracts/generate-materials.mjs. DO NOT EDIT.\n\nimport registry from '../../../../engine/contracts/materials.json';\n\nexport const materialContractRoleIds = ${tsTuple(roleIds)} as const;\n\nexport const materialContractPresetIds = ${tsTuple(presetIds)} as const;\n\nexport const materialContractFingerprints = {\n${fingerprintEntries}\n} as const;\n\nexport const materialContractRegistry = {\n  ...registry,\n  presets: [\n${projectedPresets}\n  ],\n} as const;\n\nexport type MaterialContractRoleId = (typeof materialContractRoleIds)[number];\nexport type MaterialContractPresetId = (typeof materialContractPresetIds)[number];\n`;
}

function cppString(value) {
  return JSON.stringify(String(value));
}

function identifier(value) {
  return value.replace(/[^A-Za-z0-9_]/gu, '_');
}

function policyInitializer(values) {
  const padded = [...values, '', '', ''].slice(0, 3);
  return `MaterialContractPolicyValues{.values = {${padded.map(cppString).join(', ')}}, .count = ${values.length}}`;
}

function interfaceSlotInitializer(slot) {
  const extra = slot.arraySize === undefined ? '' : `, .array_size = ${slot.arraySize}, .stage = ${cppString(slot.stage)}`;
  return `{.name = ${cppString(slot.name)}, .physical_type = ${cppString(slot.physicalType)}, .semantic = ${cppString(slot.semantic)}${extra}}`;
}

function generatedCpp(registry) {
  const lines = [
    '// AUTO-GENERATED by scripts/contracts/generate-materials.mjs. DO NOT EDIT.',
    '#pragma once',
    '',
    '#include "noveltea/render/material_contract.hpp"',
    '',
    '#include <array>',
    '#include <string_view>',
    '',
    '// clang-format off',
    'namespace noveltea::generated_material_contracts {',
    '',
    `inline constexpr std::string_view fingerprint_algorithm = ${cppString(registry.fingerprint.algorithm)};`,
    `inline constexpr std::string_view fingerprint_encoding = ${cppString(registry.fingerprint.encoding)};`,
    '',
  ];

  for (const role of registry.roles) {
    const id = identifier(role.id);
    const groups = [
      ['attributes', role.reservedInterface.attributes],
      ['varyings', role.reservedInterface.varyings],
      ['predefined_uniforms', role.reservedInterface.predefinedUniforms],
      ['renderer_uniforms', role.reservedInterface.rendererUniforms],
    ];
    for (const [name, values] of groups) {
      lines.push(`inline constexpr std::array<MaterialContractInterfaceSlot, ${values.length}> role_${id}_${name}{{`);
      for (const value of values) lines.push(`    ${interfaceSlotInitializer(value)},`);
      lines.push('}};', '');
    }

    lines.push(`inline constexpr std::array<MaterialContractSamplerSlot, ${role.reservedInterface.samplers.length}> role_${id}_samplers{{`);
    for (const sampler of role.reservedInterface.samplers) {
      lines.push('    {');
      lines.push(`        .name = ${cppString(sampler.name)},`);
      lines.push(`        .semantic = ${cppString(sampler.semantic)},`);
      lines.push(`        .physical_type = ${cppString(sampler.physicalType)},`);
      lines.push(`        .stage = ${sampler.stage},`);
      lines.push(`        .source_ownership = ${cppString(sampler.sourceOwnership)},`);
      lines.push(`        .address_policy = ${policyInitializer(sampler.addressPolicy)},`);
      lines.push(`        .filter_policy = ${policyInitializer(sampler.filterPolicy)},`);
      lines.push(`        .color_space_policy = ${policyInitializer(sampler.colorSpacePolicy ?? [])},`);
      lines.push(`        .alpha_policy = ${policyInitializer(sampler.alphaPolicy ?? [])},`);
      lines.push(`        .observation = ${cppString(sampler.observation)},`);
      lines.push('    },');
    }
    lines.push('}};', '');

    lines.push(`inline constexpr std::array<MaterialContractStandardSemantic, ${role.standardSemanticAvailability.length}> role_${id}_standard_semantics{{`);
    for (const semantic of role.standardSemanticAvailability)
      lines.push(`    {.semantic = ${cppString(semantic.semantic)}, .logical_type = ${cppString(semantic.logicalType)}},`);
    lines.push('}};', '');
  }

  lines.push(`inline constexpr std::array<MaterialRoleContract, ${registry.roles.length}> roles{{`);
  for (const role of registry.roles) {
    const id = identifier(role.id);
    lines.push('    {');
    lines.push(`        .id = ${cppString(role.id)},`);
    lines.push(`        .attributes = role_${id}_attributes,`);
    lines.push(`        .varyings = role_${id}_varyings,`);
    lines.push(`        .predefined_uniforms = role_${id}_predefined_uniforms,`);
    lines.push(`        .renderer_uniforms = role_${id}_renderer_uniforms,`);
    lines.push(`        .samplers = role_${id}_samplers,`);
    lines.push(`        .standard_semantics = role_${id}_standard_semantics,`);
    lines.push(`        .parameter_lut_stage = ${role.parameterLutStage},`);
    lines.push('        .pipeline_state = {');
    lines.push(`            .blend = ${cppString(role.pipelineState.blend)},`);
    lines.push(`            .output_alpha = ${cppString(role.pipelineState.outputAlpha)},`);
    lines.push('        },');
    lines.push('    },');
  }
  lines.push('}};', '');

  for (const preset of registry.presets) {
    const id = identifier(preset.id);
    const capabilities = Object.entries(preset.capabilities.samplers ?? {});
    lines.push(`inline constexpr std::array<MaterialContractCapability, ${capabilities.length}> preset_${id}_sampler_capabilities{{`);
    for (const [slot, state] of capabilities)
      lines.push(`    {.slot = ${cppString(slot)}, .state = ${cppString(state)}},`);
    lines.push('}};', '');
    if (preset.capabilities.uniforms) {
      const uniforms = Object.entries(preset.capabilities.uniforms);
      lines.push(`inline constexpr std::array<MaterialContractCapability, ${uniforms.length}> preset_${id}_uniform_capabilities{{`);
      for (const [slot, state] of uniforms)
        lines.push(`    {.slot = ${cppString(slot)}, .state = ${cppString(state)}},`);
      lines.push('}};', '');
    }
  }

  lines.push(`inline constexpr std::array<MaterialPresetContract, ${registry.presets.length}> presets{{`);
  for (const preset of registry.presets) {
    const id = identifier(preset.id);
    lines.push('    {');
    lines.push(`        .id = ${cppString(preset.id)},`);
    lines.push(`        .label = ${cppString(preset.label)},`);
    lines.push(`        .role = ${cppString(preset.role)},`);
    lines.push(`        .contract_identity = ${cppString(preset.contractIdentity)},`);
    lines.push(`        .contract_fingerprint = ${cppString(preset.contractFingerprint)},`);
    lines.push(`        .vertex_source = ${cppString(preset.shader.vertexSource)},`);
    lines.push(`        .fragment_source = ${cppString(preset.shader.fragmentSource)},`);
    lines.push(`        .varying_definition = ${cppString(preset.shader.varyingDefinition)},`);
    lines.push(`        .program_name = ${cppString(preset.shader.programName)},`);
    lines.push(`        .sampler_capabilities = preset_${id}_sampler_capabilities,`);
    if (preset.capabilities.uniforms)
      lines.push(`        .uniform_capabilities = preset_${id}_uniform_capabilities,`);
    if (preset.parameterLut === false) lines.push('        .parameter_lut = false,');
    lines.push(`        .default_parameters_json = ${cppString(canonicalJson(preset.defaultParameters))},`);
    lines.push('        .preview = {');
    lines.push(`            .fixture = ${cppString(preset.preview.fixture)},`);
    lines.push(`            .geometry = ${cppString(preset.preview.geometry)},`);
    lines.push(`            .background = ${cppString(preset.preview.background)},`);
    lines.push('        },');
    lines.push('    },');
  }
  lines.push(
    '}};',
    '',
    '} // namespace noveltea::generated_material_contracts',
    '// clang-format on',
  );
  return `${lines.join('\n')}\n`;
}

async function updateOutput(filename, expected) {
  let current = null;
  try {
    current = await readFile(filename, 'utf8');
  } catch (error) {
    if (error?.code !== 'ENOENT') throw error;
  }
  if (current === expected) return false;
  if (checkOnly) {
    process.stderr.write(`Generated Material contract output is stale: ${path.relative(root, filename)}\n`);
    process.exitCode = 1;
    return true;
  }
  await writeFile(filename, expected, 'utf8');
  return true;
}

const raw = JSON.parse(await readFile(registryPath, 'utf8'));
validateRegistry(raw);
const registry = withFingerprints(raw);
if (printTs) {
  process.stdout.write(generatedTs(registry));
} else if (printCpp) {
  process.stdout.write(generatedCpp(registry));
} else {
  await updateOutput(tsOutputPath, generatedTs(registry));
  await updateOutput(cppOutputPath, generatedCpp(registry));
}
