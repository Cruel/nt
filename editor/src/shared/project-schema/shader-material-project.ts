import { z } from 'zod';
import type { ShaderCompileOutput } from '../editor-tooling';
import { sha256HexUtf8 } from '../web-crypto';
import { parseAssetData } from './authoring-assets';
import type { AuthoringProject } from './authoring-project';
import { materialContractRegistry } from './material-contract-registry.generated';
import {
  materialShaderOutputValues,
  materialTextureAddressValues,
  materialTextureAlphaValues,
  materialTextureColorSpaceValues,
  materialTextureFilterValues,
  resolvedMaterialUsesCustomFragment,
  resolvedMaterialUsesCustomShader,
  resolveMaterialAuthoredOverrides,
  resolveMaterialData,
  type MaterialAuthoredOverrides,
  type MaterialTextureSource,
  type ResolvedMaterialData,
} from './authoring-materials';
import {
  isUniformValueCompatible,
  shaderInputBindingValues,
  shaderRoleValues,
  shaderSamplerBindingValues,
  shaderUniformTypeValues,
  shaderUniformValueSchema,
  type ShaderUniformType,
  type ShaderUniformValue,
} from './authoring-shaders';

export const SHADER_MATERIAL_SCHEMA = 'noveltea.shader-materials' as const;
export const SHADER_SOURCE_PROGRAMS_SCHEMA = 'noveltea.shader-source-programs' as const;
export const SHADER_PREVIEW_SCHEMA = 'noveltea.shader-preview' as const;
const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();

const runtimeTrustedSystemShaderOutputSchema = strict({
  runtimePath: z.string().regex(/^system:\/.+/),
});
const runtimeProjectShaderOutputSchema = strict({
  runtimePath: z.string().regex(/^project:\/.+/),
  byteHash: z.string().regex(/^sha256:[0-9a-f]{64}$/),
  byteSize: z.number().int().nonnegative(),
});
export const runtimeShaderCompiledOutputSchema = z.union([
  runtimeTrustedSystemShaderOutputSchema,
  runtimeProjectShaderOutputSchema,
]);
const runtimeShaderStageSchema = strict({
  source: z.string().min(1).optional(),
  source_text: z.string().optional(),
  compiled: z.record(z.string(), runtimeShaderCompiledOutputSchema).optional(),
}).superRefine((stage, context) => {
  if (stage.source !== undefined && stage.source_text !== undefined)
    context.addIssue({
      code: 'custom',
      message: 'Runtime Shader stage cannot contain both source and source_text.',
    });
});
const runtimeShaderUniformSchema = strict({
  type: z.enum(shaderUniformTypeValues),
  default: shaderUniformValueSchema.optional(),
  range: z.tuple([z.number().finite(), z.number().finite()]).optional(),
  binding: z.enum(shaderInputBindingValues).optional(),
  editor: strict({ label: z.string() }).optional(),
});
const runtimeShaderRoleBindingSchema = strict({
  vertex: z.string().min(1).optional(),
  fragment: z.string().min(1).optional(),
}).refine((binding) => binding.vertex !== undefined || binding.fragment !== undefined, {
  message: 'Runtime Shader role binding must select at least one stage.',
});
export const runtimeShaderDefinitionSchema = strict({
  display_name: z.string(),
  interface_contract: z.string().min(1),
  interface_fingerprint: z.string().regex(/^sha256:[0-9a-f]{64}$/u),
  stages: strict({
    vertex: runtimeShaderStageSchema.optional(),
    fragment: runtimeShaderStageSchema.optional(),
  }),
  uniforms: z.record(z.string().min(1), runtimeShaderUniformSchema),
  samplers: z.record(
    z.string().min(1),
    strict({
      type: z.literal('texture2d'),
      stage: z.number().int().min(0).max(255),
      binding: z.enum(shaderSamplerBindingValues).nullable(),
    }),
  ),
  roles: z.array(z.enum(shaderRoleValues)),
  role_bindings: z.record(z.string(), runtimeShaderRoleBindingSchema),
}).superRefine((shader, context) => {
  const declaredRoles = new Set<string>();
  shader.roles.forEach((role, index) => {
    if (declaredRoles.has(role))
      context.addIssue({
        code: 'custom',
        path: ['roles', index],
        message: `Runtime Shader role '${role}' is duplicated.`,
      });
    declaredRoles.add(role);
  });
  for (const role of Object.keys(shader.role_bindings)) {
    if (!shaderRoleValues.includes(role as (typeof shaderRoleValues)[number]))
      context.addIssue({
        code: 'custom',
        path: ['role_bindings', role],
        message: `Runtime Shader role binding '${role}' is unknown.`,
      });
    else if (!declaredRoles.has(role))
      context.addIssue({
        code: 'custom',
        path: ['role_bindings', role],
        message: `Runtime Shader role binding '${role}' is not declared in roles.`,
      });
  }
});
export const runtimeMaterialDefinitionSchema = strict({
  display_name: z.string(),
  role: z.enum(shaderRoleValues),
  shader: z.string().min(1),
  alphaMode: z.enum(['opaque', 'mask', 'blend']).optional(),
  alphaCutoff: z.number().finite().min(0).max(1).optional(),
  doubleSided: z.boolean().optional(),
  shaderOutput: z.enum(materialShaderOutputValues).optional(),
  uniforms: z.record(z.string().min(1), shaderUniformValueSchema),
  textures: z.record(
    z.string().min(1),
    strict({
      source: z.string().min(1).optional(),
      address: z.enum(materialTextureAddressValues),
      filter: z.enum(materialTextureFilterValues),
      colorSpace: z.enum(materialTextureColorSpaceValues).optional(),
      alphaInterpretation: z.enum(materialTextureAlphaValues).optional(),
    }).superRefine((texture, context) => {
      for (const field of ['colorSpace', 'alphaInterpretation'] as const)
        if ((texture[field] === undefined) !== (texture.source === undefined))
          context.addIssue({
            code: 'custom',
            path: [field],
            message: `Texture ${field} belongs to author-owned slots, which require it.`,
          });
    }),
  ),
}).superRefine((material, context) => {
  for (const key of ['alphaMode', 'alphaCutoff', 'doubleSided'] as const)
    if (material[key] !== undefined && material.role !== 'engine-3d')
      context.addIssue({
        code: 'custom',
        path: [key],
        message: '3D pipeline fields require the Engine3D role.',
      });
  if (
    material.shaderOutput !== undefined &&
    material.role !== 'engine-2d' &&
    material.role !== 'engine-3d'
  )
    context.addIssue({
      code: 'custom',
      path: ['shaderOutput'],
      message: 'shaderOutput requires the Engine2D or Engine3D role.',
    });
});
export const shaderMaterialProjectWireSchema = strict({
  schema: z.literal(SHADER_MATERIAL_SCHEMA),
  shaders: z.record(z.string().min(1), runtimeShaderDefinitionSchema),
  materials: z.record(z.string().min(1), runtimeMaterialDefinitionSchema),
});

export const shaderSourceProgramRequestSchema = strict({
  vertexSource: z.string().min(1),
  fragmentSource: z.string().min(1),
  varyingDefinition: z.string().min(1),
  interfaceContract: z.string().min(1),
  interfaceFingerprint: z.string().regex(/^sha256:[0-9a-f]{64}$/u),
  shaderOutput: z.enum(materialShaderOutputValues).optional(),
});
export const shaderSourceProgramsSchema = strict({
  schema: z.literal(SHADER_SOURCE_PROGRAMS_SCHEMA),
  programs: z.record(z.string().min(1), shaderSourceProgramRequestSchema),
});
export type ShaderSourcePrograms = z.infer<typeof shaderSourceProgramsSchema>;

export interface ShaderMaterialProjectDiagnostic {
  severity: 'error' | 'warning' | 'info';
  path: string;
  message: string;
  category?: string;
}
export interface ShaderMaterialProjectBuildResult {
  project: z.infer<typeof shaderMaterialProjectWireSchema>;
  compilation: ShaderSourcePrograms;
  diagnostics: ShaderMaterialProjectDiagnostic[];
}
export interface ShaderMaterialProjectBuildOptions {
  certifyPresetPrograms?: boolean;
  certifyActiveTextPresets?: boolean;
  materialIds?: ReadonlySet<string>;
}
type RuntimeShaderDefinition = z.infer<typeof runtimeShaderDefinitionSchema>;
type RuntimeMaterialDefinition = z.infer<typeof runtimeMaterialDefinitionSchema>;
export interface MaterialDerivedInterface {
  uniforms: RuntimeShaderDefinition['uniforms'];
  samplers: RuntimeShaderDefinition['samplers'];
}

export function materialDerivedInterface(
  project: z.infer<typeof shaderMaterialProjectWireSchema>,
  materialId: string,
): MaterialDerivedInterface | null {
  const material = project.materials[materialId];
  if (!material) return null;
  const shader = project.shaders[material.shader];
  return shader ? { uniforms: shader.uniforms, samplers: shader.samplers } : null;
}
function diagnostic(
  path: string,
  message: string,
  severity: 'error' | 'warning' | 'info' = 'error',
): ShaderMaterialProjectDiagnostic {
  return { severity, path, message, category: 'shader-material-project' };
}

const variants = ['glsl-330', 'essl-300', 'metal'] as const;
function systemStage(program: string, stage: 'vertex' | 'fragment') {
  const suffix = stage === 'vertex' ? 'vs' : 'fs';
  return {
    compiled: Object.fromEntries(
      variants.map((variant) => [
        variant,
        { runtimePath: `system:/shaders/bgfx/${variant}/${program}.${suffix}.bin` },
      ]),
    ) as Record<string, { runtimePath: string }>,
  };
}
function customProgramRequest(resolved: ResolvedMaterialData) {
  const dualModeCustomFragment =
    resolvedMaterialUsesCustomFragment(resolved) && resolved.shaderOutput === 'sdr-and-linear-hdr';
  return {
    vertexSource: resolved.vertexSource,
    fragmentSource: resolved.fragmentSource,
    varyingDefinition: resolved.varyingDefinition,
    interfaceContract: resolved.interfaceContract,
    interfaceFingerprint: resolved.interfaceFingerprint,
    ...(dualModeCustomFragment ? { shaderOutput: 'sdr-and-linear-hdr' as const } : {}),
  };
}
async function programKey(resolved: ResolvedMaterialData): Promise<string> {
  return `program-${(await sha256HexUtf8(JSON.stringify(customProgramRequest(resolved)))).slice(0, 24)}`;
}
function isCustomProgram(resolved: ResolvedMaterialData): boolean {
  return resolvedMaterialUsesCustomShader(resolved);
}
function runtimeTextureSource(
  project: AuthoringProject,
  source: MaterialTextureSource,
): string | null {
  if ('$ref' in source) {
    const asset = parseAssetData(project.assets[source.$ref.id]?.data);
    return asset ? `project:/${asset.source.path}` : null;
  }
  if ('alias' in source) return `alias:${source.alias}`;
  return source.uri;
}
function runtimeTextureFilter(
  project: AuthoringProject,
  source: MaterialTextureSource | undefined,
  filter: ResolvedMaterialData['textures'][string]['filter'],
): 'inherit' | 'nearest' | 'linear' {
  if (filter !== 'inherit' || !source) return filter;
  let assetId: string | null = null;
  if ('$ref' in source) assetId = source.$ref.id;
  else if ('alias' in source) {
    assetId =
      Object.entries(project.assets).find(([, record]) =>
        parseAssetData(record.data)?.aliases.includes(source.alias),
      )?.[0] ?? null;
  } else if (source.uri.startsWith('project:/')) {
    const path = source.uri.slice('project:/'.length);
    assetId =
      Object.entries(project.assets).find(
        ([, record]) => parseAssetData(record.data)?.source.path === path,
      )?.[0] ?? null;
  }
  const asset = assetId ? parseAssetData(project.assets[assetId]?.data) : null;
  return asset?.kind === 'image' && asset.sampling === 'nearest' ? 'nearest' : 'linear';
}
function runtimeUniformValue(
  value: ShaderUniformValue | undefined,
): ShaderUniformValue | undefined {
  return value === undefined || value === null ? undefined : value;
}
const bgfxPredefinedUniformNames = new Set([
  'u_viewRect',
  'u_viewTexel',
  'u_view',
  'u_invView',
  'u_proj',
  'u_invProj',
  'u_viewProj',
  'u_invViewProj',
  'u_model',
  'u_modelView',
  'u_modelViewProj',
  'u_alphaRef4',
]);

function isBgfxPredefinedUniform(name: string): boolean {
  return bgfxPredefinedUniformNames.has(name);
}

function implicitUniformDefault(type: ShaderUniformType): ShaderUniformValue {
  switch (type) {
    case 'float':
    case 'int':
      return 0;
    case 'bool':
      return false;
    case 'vec2':
      return [0, 0];
    case 'vec3':
      return [0, 0, 0];
    case 'vec4':
    case 'color':
      return [0, 0, 0, 0];
  }
}

export async function buildShaderMaterialProject(
  project: AuthoringProject,
  compiledOutputs: readonly ShaderCompileOutput[] = [],
  options: ShaderMaterialProjectBuildOptions = {},
): Promise<ShaderMaterialProjectBuildResult> {
  const diagnostics: ShaderMaterialProjectDiagnostic[] = [];
  const shaders: Record<string, RuntimeShaderDefinition> = {};
  const materials: Record<string, RuntimeMaterialDefinition> = {};
  const programs: ShaderSourcePrograms['programs'] = {};
  const compiledByProgram = new Map<string, ShaderCompileOutput[]>();
  for (const output of compiledOutputs) {
    const bucket = compiledByProgram.get(output.program) ?? [];
    bucket.push(output);
    compiledByProgram.set(output.program, bucket);
  }

  for (const [materialId, record] of Object.entries(project.materials)) {
    if (options.materialIds && !options.materialIds.has(materialId)) continue;
    const resolution = resolveMaterialData(project, materialId);
    diagnostics.push(...resolution.diagnostics);
    const resolved = resolution.data;
    if (!resolved) continue;
    const custom = isCustomProgram(resolved);
    const authoredOverrides = resolveMaterialAuthoredOverrides(project, materialId) ?? {
      parameters: {},
      textures: {},
    };
    const program = custom ? await programKey(resolved) : `preset-${resolved.preset.id}`;
    if (
      custom ||
      options.certifyPresetPrograms ||
      (options.certifyActiveTextPresets && resolved.role === 'active-text')
    )
      programs[program] ??= customProgramRequest(resolved);
    const shaderId = custom ? `${program}-material-${materialId}` : program;
    if (!shaders[shaderId]) {
      const built = buildRuntimeShader(
        materialId,
        resolved,
        shaderId,
        compiledByProgram.get(program) ?? [],
        authoredOverrides,
        diagnostics,
      );
      if (built) shaders[shaderId] = built;
    }
    const shader = shaders[shaderId];
    const uniforms: Record<string, ShaderUniformValue> = {};
    for (const [name, parameter] of Object.entries(
      custom ? authoredOverrides.parameters : resolved.parameters,
    )) {
      const declaration = shader?.uniforms[name];
      const value = runtimeUniformValue(parameter.value);
      if (
        declaration &&
        declaration.binding == null &&
        value !== undefined &&
        isUniformValueCompatible(declaration.type, value)
      )
        uniforms[name] = value;
    }
    const textures: RuntimeMaterialDefinition['textures'] = {};
    for (const [name, texture] of Object.entries(resolved.textures)) {
      const declaration = shader?.samplers[name];
      if (!declaration) continue;
      const rendererOwned =
        materialContractRegistry.roles
          .find((role) => role.id === resolved.role)
          ?.reservedInterface.samplers.some(
            (sampler) => sampler.name === name && sampler.sourceOwnership === 'renderer',
          ) ?? false;
      const source = texture.source ? runtimeTextureSource(project, texture.source) : null;
      if (texture.source && !source) {
        diagnostics.push(
          diagnostic(
            `/materials/${materialId}/data/textures/${name}/source`,
            'Material texture source could not be lowered.',
          ),
        );
        continue;
      }
      if (!source && !rendererOwned) {
        if (resolved.role === 'transition') {
          diagnostics.push(
            diagnostic(
              `/materials/${materialId}/data/textures/${name}/source`,
              `Transition Material texture '${name}' requires an authored source.`,
            ),
          );
        }
        continue;
      }
      textures[name] = {
        ...(source ? { source } : {}),
        address: texture.address,
        filter: source
          ? runtimeTextureFilter(project, texture.source, texture.filter)
          : texture.filter,
        ...(source
          ? {
              colorSpace: texture.colorSpace,
              alphaInterpretation: texture.alphaInterpretation,
            }
          : {}),
      };
    }
    const parsedMaterial = runtimeMaterialDefinitionSchema.safeParse({
      display_name: record.label,
      role: resolved.role,
      shader: shaderId,
      ...(resolved.role === 'engine-2d' || resolved.role === 'engine-3d'
        ? { shaderOutput: resolved.shaderOutput }
        : {}),
      ...(resolved.role === 'engine-3d'
        ? {
            ...(resolved.provenance.alphaMode?.kind === 'material'
              ? { alphaMode: resolved.alphaMode }
              : {}),
            ...(resolved.provenance.alphaCutoff?.kind === 'material'
              ? { alphaCutoff: resolved.alphaCutoff }
              : {}),
            ...(resolved.provenance.doubleSided?.kind === 'material'
              ? { doubleSided: resolved.doubleSided }
              : {}),
          }
        : {}),
      uniforms,
      textures,
    });
    if (!parsedMaterial.success) {
      diagnostics.push(
        diagnostic(`/materials/${materialId}/data`, 'Generated Material wire data is invalid.'),
      );
      continue;
    }
    materials[materialId] = parsedMaterial.data;
  }
  return {
    project: { schema: SHADER_MATERIAL_SCHEMA, shaders, materials },
    compilation: { schema: SHADER_SOURCE_PROGRAMS_SCHEMA, programs },
    diagnostics,
  };
}

function buildRuntimeShader(
  materialId: string,
  resolved: ResolvedMaterialData,
  key: string,
  outputs: readonly ShaderCompileOutput[],
  authoredOverrides: MaterialAuthoredOverrides,
  diagnostics: ShaderMaterialProjectDiagnostic[],
): RuntimeShaderDefinition | null {
  const custom = isCustomProgram(resolved);
  const stages: RuntimeShaderDefinition['stages'] = custom
    ? {
        vertex: { source: resolved.vertexSource, compiled: {} },
        fragment: { source: resolved.fragmentSource, compiled: {} },
      }
    : {
        vertex: systemStage(resolved.preset.programName, 'vertex'),
        fragment: systemStage(resolved.preset.programName, 'fragment'),
      };
  for (const output of outputs) {
    const stage = output.stage === 'vertex' ? stages.vertex : stages.fragment;
    if (!stage) continue;
    stage.compiled ??= {};
    stage.compiled[output.variant] = {
      runtimePath: output.runtimePath,
      byteHash: output.byteHash,
      byteSize: output.byteSize,
    };
  }
  const reflected = new Map<
    string,
    {
      kind: 'uniform' | 'sampled-image';
      type: string;
      arraySize: number;
      registerIndex?: number;
      registerCount?: number;
    }
  >();
  const reflectionConflicts = new Set<string>();
  const requireDualModeOutput =
    custom &&
    resolvedMaterialUsesCustomFragment(resolved) &&
    resolved.shaderOutput === 'sdr-and-linear-hdr';
  for (const output of outputs) {
    const inputs = output.reflectedInputs ?? [];
    if (output.stage === 'vertex') {
      const badVertexOutputPipeline = inputs.find((input) => input.name === 'u_outputPipeline');
      if (badVertexOutputPipeline)
        diagnostics.push(
          diagnostic(
            `/materials/${materialId}/data/shader`,
            `Target '${output.variant}' declares renderer-owned 'u_outputPipeline' in the vertex stage instead of the fragment stage.`,
          ),
        );
    } else if (requireDualModeOutput) {
      const outputPipeline = inputs.find((input) => input.name === 'u_outputPipeline');
      if (
        !outputPipeline ||
        outputPipeline.kind !== 'uniform' ||
        outputPipeline.type !== 'vec4' ||
        outputPipeline.arraySize !== 1
      )
        diagnostics.push(
          diagnostic(
            `/materials/${materialId}/data/shader`,
            `Dual-mode (sdr-and-linear-hdr) fragment shader for target '${output.variant}' requires a live, non-array vec4 u_outputPipeline uniform.`,
          ),
        );
    }
    for (const input of inputs) {
      if (input.kind === 'uniform' && isBgfxPredefinedUniform(input.name)) continue;
      const existing = reflected.get(input.name);
      const samplerRegisterConflict =
        existing?.kind === 'sampled-image' &&
        input.kind === 'sampled-image' &&
        (existing.registerIndex !== input.registerIndex ||
          existing.registerCount !== input.registerCount);
      if (
        existing &&
        (existing.kind !== input.kind ||
          existing.type !== input.type ||
          existing.arraySize !== input.arraySize ||
          samplerRegisterConflict)
      ) {
        if (!reflectionConflicts.has(input.name))
          diagnostics.push(
            diagnostic(
              `/materials/${materialId}/data/parameters/${input.name}`,
              `Reflected input '${input.name}' has inconsistent declarations across compiled shader stages or variants.`,
            ),
          );
        reflectionConflicts.add(input.name);
        continue;
      }
      reflected.set(input.name, {
        kind: input.kind,
        type: input.type,
        arraySize: input.arraySize,
        registerIndex: input.registerIndex,
        registerCount: input.registerCount,
      });
    }
  }

  const uniforms: RuntimeShaderDefinition['uniforms'] = {};
  const samplers: RuntimeShaderDefinition['samplers'] = {};
  if (custom) {
    const roleContract = materialContractRegistry.roles.find((role) => role.id === resolved.role);
    const rendererUniformNames = new Set(
      roleContract?.reservedInterface.rendererUniforms.map((uniform) => uniform.name) ?? [],
    );
    const migratedRendererSamplerContract =
      resolved.role === 'engine-2d' ||
      resolved.role === 'active-text' ||
      resolved.role === 'rmlui-decorator' ||
      resolved.role === 'postprocess' ||
      resolved.role === 'hotspot-overlay' ||
      resolved.role === 'transition' ||
      resolved.role === 'engine-3d';
    const rendererSamplerNames = new Set(
      migratedRendererSamplerContract
        ? (roleContract?.reservedInterface.samplers
            .filter((sampler) => sampler.sourceOwnership === 'renderer')
            .map((sampler) => sampler.name) ?? [])
        : [],
    );
    const standardSemanticTypes = new Map(
      roleContract?.standardSemanticAvailability.map((entry) => [
        entry.semantic,
        entry.logicalType,
      ]) ?? [],
    );
    for (const [name, input] of reflected) {
      if (reflectionConflicts.has(name)) continue;
      if (input.kind === 'uniform' && rendererUniformNames.has(name)) {
        if (authoredOverrides.parameters[name])
          diagnostics.push(
            diagnostic(
              `/materials/${materialId}/data/parameters/${name}`,
              'Renderer-owned uniform cannot have an authored override.',
            ),
          );
        continue;
      }
      if (input.arraySize !== 1) {
        diagnostics.push(
          diagnostic(
            `/materials/${materialId}/data/parameters/${name}`,
            `Reflected input '${name}' uses unsupported array size ${input.arraySize}.`,
          ),
        );
        continue;
      }
      if (input.kind === 'sampled-image') {
        const texture = authoredOverrides.textures[name];
        const contractSampler = roleContract?.reservedInterface.samplers.find(
          (sampler) => sampler.name === name,
        );
        const contractBinding = shaderSamplerBindingValues.includes(
          contractSampler?.semantic as (typeof shaderSamplerBindingValues)[number],
        )
          ? (contractSampler?.semantic as (typeof shaderSamplerBindingValues)[number])
          : null;
        const binding = texture?.binding !== undefined ? texture.binding : contractBinding;
        if (texture?.source !== undefined && (binding !== null || rendererSamplerNames.has(name)))
          diagnostics.push(
            diagnostic(
              `/materials/${materialId}/data/textures/${name}/source`,
              `Renderer-owned reflected texture '${name}' cannot have an authored source.`,
            ),
          );
        if (input.registerIndex === undefined) {
          diagnostics.push(
            diagnostic(
              `/materials/${materialId}/data/textures/${name}`,
              `Reflected sampler '${name}' is missing its compiled sampler stage.`,
            ),
          );
          continue;
        }
        samplers[name] = { type: 'texture2d', stage: input.registerIndex, binding };
        continue;
      }
      if (input.type !== 'vec4') {
        diagnostics.push(
          diagnostic(
            `/materials/${materialId}/data/parameters/${name}`,
            `Author Material uniform '${name}' must use physical vec4, not '${input.type}'.`,
          ),
        );
        continue;
      }
      const parameter = authoredOverrides.parameters[name];
      const effectiveParameter = resolved.parameters[name];
      const binding =
        (resolved.role === 'transition' ? resolved.preset.standardUniforms[name] : undefined) ??
        parameter?.binding ??
        effectiveParameter?.binding ??
        null;
      const boundLogicalType = binding ? standardSemanticTypes.get(binding) : undefined;
      if (binding && boundLogicalType === undefined)
        diagnostics.push(
          diagnostic(
            `/materials/${materialId}/data/parameters/${name}/binding`,
            `Standard semantic '${binding}' is not available to Material role '${resolved.role}'.`,
          ),
        );
      const type = (boundLogicalType ??
        effectiveParameter?.type ??
        parameter?.type ??
        'vec4') as ShaderUniformType;
      if (
        effectiveParameter?.type !== undefined &&
        boundLogicalType !== undefined &&
        effectiveParameter.type !== boundLogicalType
      )
        diagnostics.push(
          diagnostic(
            `/materials/${materialId}/data/parameters/${name}/type`,
            `Logical type '${effectiveParameter.type}' does not match standard semantic '${binding}' type '${boundLogicalType}'.`,
          ),
        );
      const value = effectiveParameter?.value;
      if (value !== undefined && !isUniformValueCompatible(type, value))
        diagnostics.push(
          diagnostic(
            `/materials/${materialId}/data/parameters/${name}/value`,
            `Material parameter '${name}' does not match logical shader type '${type}'.`,
          ),
        );
      if (value !== undefined && binding !== null)
        diagnostics.push(
          diagnostic(
            `/materials/${materialId}/data/parameters/${name}/value`,
            `Renderer-bound reflected parameter '${name}' cannot have an authored value.`,
          ),
        );
      const editor = effectiveParameter?.editor;
      uniforms[name] = {
        type,
        ...(binding === null
          ? {
              default:
                value !== undefined && isUniformValueCompatible(type, value)
                  ? value
                  : implicitUniformDefault(type),
            }
          : {}),
        ...(editor?.range ? { range: [...editor.range] as [number, number] } : {}),
        ...(binding !== null ? { binding } : {}),
        ...(editor?.label ? { editor: { label: editor.label } } : {}),
      };
    }
    if (outputs.length > 0) {
      for (const name of Object.keys(authoredOverrides.parameters))
        if (rendererUniformNames.has(name)) {
          if (!reflected.has(name))
            diagnostics.push(
              diagnostic(
                `/materials/${materialId}/data/parameters/${name}`,
                'Renderer-owned uniform cannot have an authored override.',
              ),
            );
        } else if (!reflected.has(name))
          diagnostics.push(
            diagnostic(
              `/materials/${materialId}/data/parameters/${name}`,
              `Material parameter '${name}' is not present in the reflected shader interface and remains orphaned.`,
              'warning',
            ),
          );
      for (const name of Object.keys(authoredOverrides.textures))
        if (!reflected.has(name))
          diagnostics.push(
            diagnostic(
              `/materials/${materialId}/data/textures/${name}`,
              `Material texture '${name}' is not present in the reflected shader interface and remains orphaned.`,
              'warning',
            ),
          );
    }
  } else {
    for (const [name, value] of Object.entries(resolved.preset.uniforms))
      uniforms[name] = {
        type: value.type,
        ...(value.default !== undefined ? { default: value.default } : {}),
        ...(value.range ? { range: [...value.range] as [number, number] } : {}),
        ...(value.binding !== undefined ? { binding: value.binding } : {}),
        ...(value.label ? { editor: { label: value.label } } : {}),
      };
    const roleContract = materialContractRegistry.roles.find((role) => role.id === resolved.role);
    const standardSemanticTypes = new Map(
      roleContract?.standardSemanticAvailability.map((entry) => [
        entry.semantic,
        entry.logicalType,
      ]) ?? [],
    );
    for (const [name, semantic] of Object.entries(resolved.preset.standardUniforms)) {
      const type = standardSemanticTypes.get(semantic);
      if (
        !type ||
        !shaderInputBindingValues.includes(semantic as (typeof shaderInputBindingValues)[number])
      ) {
        diagnostics.push(
          diagnostic(
            `/materials/${materialId}/data`,
            `Preset standard uniform '${name}' uses unavailable semantic '${semantic}'.`,
          ),
        );
        continue;
      }
      uniforms[name] = {
        type: type as ShaderUniformType,
        binding: semantic as (typeof shaderInputBindingValues)[number],
      };
    }
    for (const [name, state] of Object.entries(resolved.preset.samplerCapabilities)) {
      if (state === 'disabled') continue;
      const contractSampler = roleContract?.reservedInterface.samplers.find(
        (sampler) => sampler.name === name,
      );
      if (!contractSampler) {
        diagnostics.push(
          diagnostic(
            `/materials/${materialId}/data`,
            `Preset sampler '${name}' is missing from Material role '${resolved.role}' contract.`,
          ),
        );
        continue;
      }
      const binding = shaderSamplerBindingValues.includes(
        contractSampler.semantic as (typeof shaderSamplerBindingValues)[number],
      )
        ? (contractSampler.semantic as (typeof shaderSamplerBindingValues)[number])
        : null;
      samplers[name] = { type: 'texture2d', stage: contractSampler.stage, binding };
    }
  }
  const candidate = {
    display_name: custom ? `Derived ${resolved.preset.label}` : resolved.preset.label,
    interface_contract: resolved.preset.interfaceContract,
    interface_fingerprint: resolved.preset.interfaceFingerprint,
    stages,
    uniforms,
    samplers,
    roles: [resolved.role],
    role_bindings: { [resolved.role]: { vertex: key, fragment: key } },
  };
  const parsed = runtimeShaderDefinitionSchema.safeParse(candidate);
  if (!parsed.success) {
    diagnostics.push(
      diagnostic(`/materials/${materialId}/data`, 'Generated runtime shader metadata is invalid.'),
    );
    return null;
  }
  return parsed.data;
}

export function materialPreviewRevision(project: AuthoringProject, materialId: string): string {
  const resolved = resolveMaterialData(project, materialId);
  return JSON.stringify({ record: project.materials[materialId] ?? null, resolved: resolved.data });
}
export async function buildMaterialPreviewDocumentData(
  project: AuthoringProject,
  materialId: string,
  compiledOutputs: readonly ShaderCompileOutput[] = [],
) {
  const built = await buildShaderMaterialProject(project, compiledOutputs);
  return {
    schema: SHADER_PREVIEW_SCHEMA,
    material: materialId,
    shaderMaterials: built.project,
    diagnostics: built.diagnostics,
    previewAssets: compiledOutputs
      .filter((output) => output.variant === 'essl-300')
      .map((output) => ({
        sourcePath: `.noveltea/build/${output.runtimePath.replace(/^project:\//, '')}`,
        runtimePath: output.runtimePath.replace(/^project:\//, ''),
      })),
  };
}
export function shaderForMaterial(project: AuthoringProject, materialId: string) {
  return resolveMaterialData(project, materialId).data;
}
