import { z } from 'zod';
import type {
  AuthoringDependencyGraphDiagnostic,
  AuthoringDependencyGraphSnapshot,
} from '../../shared/authoring-dependency-contracts';
import {
  focusedRecordPreviewDocumentSchema,
  layoutPreviewInputsSchema,
  projectNativeManifest,
  roomPreviewInputsSchema,
  stagePreviewInputsSchema,
  compositionPreviewInputsSchema,
  type FocusedPreviewDocumentKind,
  type FocusedPreviewHostCapabilities,
  type FocusedRecordPreviewDocument,
  type PreviewResourceManifestEntry,
  type PreviewRootKey,
} from '../../shared/focused-preview-contracts';
import { lowerLayoutContractForWire } from '../../shared/layout-contract-lowering';
import { effectivePreviewDisplay } from '../../shared/preview-display';
import { effectivePreviewLocale } from '../../shared/preview-locale';
import { PSEUDO_PREVIEW_LOCALE, pseudoLocalizeRmlMessages } from '../../shared/pseudo-localization';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import type { ShaderCompileOutput } from '../../shared/editor-tooling';
import type { AuthoringSourceAnalysisArtifact } from '../../shared/project-schema/authoring-lua-analysis';
import { parseAssetData } from '../../shared/project-schema/authoring-assets';
import {
  parseLayoutData,
  resolveLayoutScalePolicy,
} from '../../shared/project-schema/authoring-layouts';
import { authoredLayoutSourceUrl } from '../../shared/project-schema/layout-source-url';
import { resolveMaterialData } from '../../shared/project-schema/authoring-materials';
import { projectSettingsFromProject } from '../../shared/project-schema/authoring-project-settings';
import {
  buildShaderMaterialProject,
  SHADER_MATERIAL_SCHEMA,
} from '../../shared/project-schema/shader-material-project';
import type { ShaderVariant } from '../../shared/shader-variants';
import { parseShaderCompileResponse } from '../../shared/shader-compile-contract';
import { sha256PrefixedUtf8 } from '../../shared/web-crypto';
import { buildFocusedRoomPreview } from './room-focused-preview-builder';
import {
  lowerCompositionValue,
  lowerSpatialAuthoringProject,
} from '../../shared/authoring-compiler-shared-lowering';
import type { StageNodeWire } from '../../shared/project-schema/compiled-project';
import {
  focusedShaderMaterialProjectSchema,
  roomPreviewDocumentSchema,
} from '../../shared/project-schema/room-preview';

export interface FocusedPreviewBuildContext<TInputs> {
  project: AuthoringProject;
  projectSessionId: string | null;
  projectInstanceId: string;
  projectRevision: number;
  root: PreviewRootKey;
  inputs: TInputs;
  inputRevision: `sha256:${string}`;
  graph: AuthoringDependencyGraphSnapshot | null;
  sourceAnalysis: readonly AuthoringSourceAnalysisArtifact<AuthoringDependencyGraphDiagnostic>[];
  hostCapabilities: FocusedPreviewHostCapabilities;
}

export interface FocusedPreviewAdapter<TInputs = unknown> {
  kind: FocusedPreviewDocumentKind;
  inputSchema: z.ZodType<TInputs>;
  topologyDependent: boolean;
  owningPath(root: PreviewRootKey): string;
  build(context: FocusedPreviewBuildContext<TInputs>): Promise<FocusedRecordPreviewDocument>;
}

function canonicalize(value: unknown): unknown {
  if (Array.isArray(value)) return value.map(canonicalize);
  if (!value || typeof value !== 'object') return value;
  return Object.fromEntries(
    Object.entries(value as Record<string, unknown>)
      .sort(([left], [right]) => left.localeCompare(right))
      .map(([key, child]) => [key, canonicalize(child)]),
  );
}

export async function canonicalFocusedPreviewInputRevision(
  value: unknown,
): Promise<`sha256:${string}`> {
  return sha256PrefixedUtf8(JSON.stringify(canonicalize(value)));
}

async function assetManifestEntry(
  project: AuthoringProject,
  projectSessionId: string,
  assetId: string,
  usageRole: string,
): Promise<PreviewResourceManifestEntry> {
  const parsed = parseAssetData(project.assets[assetId]?.data);
  if (!parsed)
    throw new Error(`Focused preview Asset '${assetId}' is missing or structurally invalid.`);
  const resolved = await window.noveltea.resolveProjectOriginalAssetUrl(projectSessionId, assetId);
  if (!resolved.ok)
    throw new Error(
      `Focused preview Asset '${assetId}' could not be resolved from the active Project (${resolved.code}).`,
    );
  const base = {
    resourceId: `asset:${assetId}`,
    sourceKind: 'authoring-asset' as const,
    assetId,
    usageRoles: [usageRole],
    fetchUrl: resolved.url,
    logicalPath: `project:/${parsed.source.path}`,
    contentHash: resolved.contentHash,
    byteSize: resolved.byteSize,
  };
  return parsed.kind === 'image'
    ? { ...base, kind: 'image', sampling: parsed.sampling ?? 'linear' }
    : { ...base, kind: parsed.kind };
}

async function projectSourceManifestEntries(
  projectSessionId: string,
  projectRelativePaths: readonly string[],
  usageRole: string,
): Promise<PreviewResourceManifestEntry[]> {
  const paths = [...new Set(projectRelativePaths)].sort();
  if (paths.length === 0) return [];
  const response = await window.noveltea.readProjectTextSources({
    projectSessionId,
    entries: paths.map((projectRelativePath, index) => ({
      readKey: `preview-source:${index}`,
      projectRelativePath,
      expectedContentHash: null,
    })),
  });
  const byKey = new Map(response.entries.map((entry) => [entry.readKey, entry]));
  const encoder = new TextEncoder();
  return paths.map((projectRelativePath, index) => {
    const entry = byKey.get(`preview-source:${index}`);
    if (!entry || entry.status !== 'ready')
      throw new Error(`Focused preview source '${projectRelativePath}' is unavailable.`);
    return {
      resourceId: `source:${projectRelativePath}`,
      sourceKind: 'project-source' as const,
      usageRoles: [usageRole],
      fetchProjectRelativePath: projectRelativePath,
      logicalPath: `project:/${projectRelativePath}`,
      contentHash: entry.contentHash,
      byteSize: encoder.encode(entry.text).byteLength + (entry.hadUtf8Bom ? 3 : 0),
      kind: 'lua' as const,
    };
  });
}

function canonicalManifest(
  entries: readonly PreviewResourceManifestEntry[],
): PreviewResourceManifestEntry[] {
  const byId = new Map<string, PreviewResourceManifestEntry>();
  for (const entry of entries) {
    const current = byId.get(entry.resourceId);
    if (!current) {
      byId.set(entry.resourceId, entry);
      continue;
    }
    const identity = (resource: PreviewResourceManifestEntry) =>
      JSON.stringify(
        canonicalize({
          ...resource,
          usageRoles: undefined,
          // Alpha coverage is a preparation requirement, not resource identity.
          ...(resource.sourceKind === 'authoring-asset' && resource.kind === 'image'
            ? { retainAlphaCoverage: undefined }
            : {}),
        }),
      );
    const currentIdentity = identity(current);
    const nextIdentity = identity(entry);
    if (currentIdentity !== nextIdentity)
      throw new Error(`Focused preview resource '${entry.resourceId}' has conflicting identities.`);
    byId.set(entry.resourceId, {
      ...current,
      ...(current.sourceKind === 'authoring-asset' &&
      current.kind === 'image' &&
      entry.sourceKind === 'authoring-asset' &&
      entry.kind === 'image' &&
      (current.retainAlphaCoverage || entry.retainAlphaCoverage)
        ? { retainAlphaCoverage: true }
        : {}),
      usageRoles: [...new Set([...current.usageRoles, ...entry.usageRoles])].sort(),
    });
  }
  return [...byId.values()].sort((left, right) => left.resourceId.localeCompare(right.resourceId));
}

async function materialProjection(
  project: AuthoringProject,
  projectSessionId: string,
  initialMaterialIds: readonly string[],
  variant: ShaderVariant,
  scopeToSelection = false,
): Promise<{
  shaderMaterials: {
    schema: typeof SHADER_MATERIAL_SCHEMA;
    shaders: Record<string, unknown>;
    materials: Record<string, unknown>;
  };
  resources: PreviewResourceManifestEntry[];
}> {
  const options = scopeToSelection ? { materialIds: new Set(initialMaterialIds) } : {};
  const sourceProject = await buildShaderMaterialProject(project, [], options);
  let compileOutputs: ShaderCompileOutput[] = [];
  if (Object.keys(sourceProject.compilation.programs).length > 0) {
    const response = parseShaderCompileResponse(
      await window.noveltea.compileShaders(projectSessionId, sourceProject.compilation, {
        shaderVariants: [variant],
      }),
    );
    if (!response.success)
      throw new Error(response.error ?? 'Focused Material shader compilation failed.');
    compileOutputs = response.outputs;
  }
  const built = await buildShaderMaterialProject(project, compileOutputs, options);
  if (built.diagnostics.some((item) => item.severity === 'error'))
    throw new Error('Focused preview Material metadata could not be built.');
  const resources: PreviewResourceManifestEntry[] = compileOutputs
    .filter((output) => output.variant === variant)
    .map((output) => ({
      usageRoles: ['material-shader'],
      fetchProjectRelativePath: `.noveltea/build/${output.runtimePath.replace(/^project:\//, '')}`,
      logicalPath: output.runtimePath,
      contentHash: output.byteHash,
      byteSize: output.byteSize,
      resourceId: `shader:${output.program}:${output.stage}:${output.variant}`,
      sourceKind: 'shader-compiled-output' as const,
      shaderId: output.program,
      shaderStage: output.stage,
      shaderVariant: output.variant as ShaderVariant,
      kind: 'shader-binary' as const,
    }));
  for (const materialId of initialMaterialIds) {
    const resolved = resolveMaterialData(project, materialId);
    if (!resolved.data || resolved.diagnostics.some((item) => item.severity === 'error'))
      throw new Error(`Focused preview Material '${materialId}' could not be resolved.`);
    for (const texture of Object.values(resolved.data.textures))
      if (texture.source && '$ref' in texture.source)
        resources.push(
          await assetManifestEntry(
            project,
            projectSessionId,
            texture.source.$ref.id,
            'material-texture',
          ),
        );
  }
  return { shaderMaterials: built.project, resources };
}

function layoutSourceComponent(
  project: AuthoringProject,
  source:
    | NonNullable<ReturnType<typeof parseLayoutData>>['rml']
    | NonNullable<ReturnType<typeof parseLayoutData>>['lua'],
  options: Readonly<{ pseudoLocalizeMessages?: boolean }> = {},
) {
  if (source.sourceMode === 'inline')
    return {
      kind: 'inline' as const,
      text: options.pseudoLocalizeMessages
        ? pseudoLocalizeRmlMessages(project, source.sourceText)
        : source.sourceText,
    };
  const assetId = source.sourceAsset?.$ref.id;
  const asset = assetId ? parseAssetData(project.assets[assetId]?.data) : null;
  if (!asset) throw new Error(`Layout source Asset '${assetId ?? ''}' is missing or invalid.`);
  return { kind: 'asset' as const, logicalPath: `project:/${asset.source.path}` };
}

async function finishDocument(
  input: Omit<FocusedRecordPreviewDocument, 'revision' | 'resourceRevision'>,
): Promise<FocusedRecordPreviewDocument> {
  const resources = canonicalManifest(input.resources);
  const resourceRevision = await sha256PrefixedUtf8(
    JSON.stringify(canonicalize(projectNativeManifest(resources))),
  );
  const revision = await sha256PrefixedUtf8(
    JSON.stringify(
      canonicalize({
        kind: input.kind,
        recordId: input.recordId,
        inputRevision: input.inputRevision,
        resourceRevision,
        data: input.data,
      }),
    ),
  );
  return focusedRecordPreviewDocumentSchema.parse({
    ...input,
    resources,
    resourceRevision,
    revision,
  });
}

const layoutAdapter: FocusedPreviewAdapter<z.infer<typeof layoutPreviewInputsSchema>> = {
  kind: 'layout-preview',
  inputSchema: layoutPreviewInputsSchema,
  topologyDependent: false,
  owningPath: (root) => `/layouts/${root.recordId}`,
  build: async (context) => {
    if (!context.projectSessionId)
      throw new Error('Layout preview requires an active Project session.');
    const layout = parseLayoutData(context.project.layouts[context.root.recordId]?.data);
    if (!layout) throw new Error(`Layout '${context.root.recordId}' is missing or invalid.`);
    const settings = projectSettingsFromProject(context.project);
    const profile = effectivePreviewDisplay(context.inputs.displayPreference, settings.display);
    const scalePolicy = resolveLayoutScalePolicy(layout.target, layout.scalePolicy);
    const resources: PreviewResourceManifestEntry[] = [];
    for (const [name, source] of [
      ['rml-source', layout.rml],
      ['rcss-source', layout.rcss],
      ['lua-source', layout.lua],
    ] as const)
      if (source.sourceMode === 'asset' && source.sourceAsset)
        resources.push(
          await assetManifestEntry(
            context.project,
            context.projectSessionId,
            source.sourceAsset.$ref.id,
            name,
          ),
        );
    for (const [name, refs] of [
      ['layout-data', layout.dependencies.data],
      ['layout-template', layout.dependencies.templates],
      ['layout-stylesheet', layout.dependencies.stylesheets],
      ['layout-image', layout.dependencies.images],
      ['layout-font', layout.dependencies.fonts],
    ] as const)
      for (const ref of refs ?? [])
        resources.push(
          await assetManifestEntry(context.project, context.projectSessionId, ref.$ref.id, name),
        );
    resources.push(
      ...(await projectSourceManifestEntries(
        context.projectSessionId,
        layout.dependencies.scripts,
        'layout-script',
      )),
    );
    for (const cursor of settings.cursors.named)
      resources.push(
        await assetManifestEntry(
          context.project,
          context.projectSessionId,
          cursor.image.$ref.id,
          'project-cursor',
        ),
      );
    const material = await materialProjection(
      context.project,
      context.projectSessionId,
      layout.dependencies.materials.map((application) => application.material.$ref.id),
      context.hostCapabilities.activeShaderVariant,
    );
    resources.push(...material.resources);
    return finishDocument({
      kind: 'layout-preview',
      recordId: context.root.recordId,
      projectInstanceId: context.projectInstanceId,
      projectRevision: context.projectRevision,
      inputRevision: context.inputRevision,
      resources,
      data: {
        schema: 'noveltea.layout-preview',
        contentMode: 'layout',
        layoutId: context.root.recordId,
        layoutKind: layout.layoutKind,
        templateId: layout.layoutKind === 'fragment' ? 'layout-fragment-host-v1' : null,
        sourceUrl: authoredLayoutSourceUrl(context.project, context.root.recordId, layout.rml),
        defaultParent: layout.mount.defaultParent ?? null,
        scopedStyles: layout.mount.scopedStyles,
        script: {
          enabled: layout.script.enabled,
          namespace: layout.script.namespace ?? null,
        },
        rml: layoutSourceComponent(context.project, layout.rml, {
          pseudoLocalizeMessages: effectivePreviewLocale(context.project) === PSEUDO_PREVIEW_LOCALE,
        }),
        rcss: layoutSourceComponent(context.project, layout.rcss),
        lua: layoutSourceComponent(context.project, layout.lua),
        scalePolicy,
        contract: lowerLayoutContractForWire(layout.contract),
        sampleState: layout.sampleState,
        environment: {
          profile: {
            name: profile.name,
            nativeResolution: profile.nativeResolution,
            scalePolicy,
          },
          project: {
            referenceResolution: settings.display.referenceResolution,
            worldRasterPolicy: settings.display.worldRasterPolicy,
            barColor: settings.display.barColor,
            accessibility: settings.accessibility,
          },
        },
        cursors: {
          defaultCursor:
            settings.cursors.defaults.default.kind === 'system'
              ? settings.cursors.defaults.default.cursor
              : settings.cursors.defaults.default.kind === 'named'
                ? settings.cursors.defaults.default.id
                : 'none',
          pointerCursor:
            settings.cursors.defaults.pointer.kind === 'system'
              ? settings.cursors.defaults.pointer.cursor
              : settings.cursors.defaults.pointer.kind === 'named'
                ? settings.cursors.defaults.pointer.id
                : 'none',
          hotspotCursor:
            settings.cursors.defaults.hotspot.kind === 'inherit'
              ? settings.cursors.defaults.pointer.kind === 'system'
                ? settings.cursors.defaults.pointer.cursor
                : settings.cursors.defaults.pointer.kind === 'named'
                  ? settings.cursors.defaults.pointer.id
                  : 'none'
              : settings.cursors.defaults.hotspot.kind === 'system'
                ? settings.cursors.defaults.hotspot.cursor
                : settings.cursors.defaults.hotspot.kind === 'named'
                  ? settings.cursors.defaults.hotspot.id
                  : 'none',
          named: settings.cursors.named.map((cursor) => {
            const asset = parseAssetData(context.project.assets[cursor.image.$ref.id]?.data);
            if (asset?.kind !== 'image' || !asset.imageMetadata)
              throw new Error(
                `Cursor Image Asset '${cursor.image.$ref.id}' is missing or invalid.`,
              );
            return {
              id: cursor.id,
              logicalPath: `project:/${asset.source.path}`,
              width: asset.imageMetadata.width,
              height: asset.imageMetadata.height,
              hotspotX: cursor.hotspotX,
              hotspotY: cursor.hotspotY,
            };
          }),
        },
        shaderMaterials: material.shaderMaterials,
      },
    });
  },
};

const roomAdapter: FocusedPreviewAdapter<z.infer<typeof roomPreviewInputsSchema>> = {
  kind: 'room-preview',
  inputSchema: roomPreviewInputsSchema,
  topologyDependent: true,
  owningPath: (root) => `/rooms/${root.recordId}`,
  build: async (context) => {
    if (!context.graph) throw new Error('Room preview requires a current dependency graph.');
    if (!context.projectSessionId)
      throw new Error('Room preview requires an active Project session.');
    const built = await buildFocusedRoomPreview({
      project: context.project,
      projectSessionId: context.projectSessionId,
      roomId: context.root.recordId,
      inputs: context.inputs,
      graph: context.graph,
      sourceAnalysis: context.sourceAnalysis,
      activeShaderVariant: context.hostCapabilities.activeShaderVariant,
    });
    const blocking = built.diagnostics.filter((item) => item.severity === 'error');
    if (blocking.length > 0)
      throw new Error(blocking.map((item) => `${item.path}: ${item.message}`).join('\n'));
    if (built.stageMounts !== undefined) {
      const spatial = await buildSpatialPreviewContent(
        { ...context, inputs: { ...context.inputs, sampleTimeMs: null } },
        built.stageMounts,
      );
      const {
        schema: _schema,
        environment: _environment,
        shaderMaterials,
        sampleTimeMs: _sampleTime,
        ...stack
      } = spatial.data;
      // Both sources were projected from the same admitted Project revision.
      // Keep one Material/Shader catalog and one manifest for atomic admission.
      const mergeCatalog = <T>(left: Record<string, T>, right: Record<string, T>) => {
        for (const [id, definition] of Object.entries(right))
          if (
            id in left &&
            JSON.stringify(canonicalize(left[id])) !== JSON.stringify(canonicalize(definition))
          )
            throw new Error(`Conflicting focused Room catalog entry '${id}'.`);
        return { ...left, ...right };
      };
      const stageMaterials = focusedShaderMaterialProjectSchema.parse(shaderMaterials);
      return finishDocument({
        kind: 'room-preview',
        recordId: context.root.recordId,
        projectInstanceId: context.projectInstanceId,
        projectRevision: context.projectRevision,
        inputRevision: context.inputRevision,
        resources: [...built.resources, ...spatial.resources],
        data: roomPreviewDocumentSchema.parse({
          ...built.data,
          shaderMaterials: {
            schema: SHADER_MATERIAL_SCHEMA,
            shaders: mergeCatalog(built.data.shaderMaterials.shaders, stageMaterials.shaders),
            materials: mergeCatalog(built.data.shaderMaterials.materials, stageMaterials.materials),
          },
          spatial: stack,
        }),
      });
    }
    return finishDocument({
      kind: 'room-preview',
      recordId: context.root.recordId,
      projectInstanceId: context.projectInstanceId,
      projectRevision: context.projectRevision,
      inputRevision: context.inputRevision,
      resources: built.resources,
      data: built.data,
    });
  },
};

async function buildSpatialPreviewContent(
  context: FocusedPreviewBuildContext<
    z.infer<typeof stagePreviewInputsSchema> | z.infer<typeof compositionPreviewInputsSchema>
  >,
  roomMounts?: readonly { slotId: string; stageId: string }[],
) {
  const { project, projectSessionId } = context;
  if (!projectSessionId) throw new Error('Stage preview requires an active Project session.');
  const spatial = lowerSpatialAuthoringProject(project);
  const compositionContext =
    'testInputs' in context.inputs
      ? {
          compositionId: context.root.recordId,
          space: context.inputs.space,
          inputs: Object.fromEntries(
            Object.entries(context.inputs.testInputs).map(([name, value]) => [
              name,
              lowerCompositionValue(value),
            ]),
          ),
        }
      : null;
  const mounts = roomMounts ?? [{ slotId: context.root.recordId, stageId: context.root.recordId }];
  const stages = compositionContext
    ? []
    : [...new Set(mounts.map((mount) => mount.stageId))].map((id) => {
        const stage = spatial.stages?.find((item) => item.id === id);
        if (!stage) throw new Error(`Stage '${id}' is missing.`);
        return stage;
      });
  const compositions = new Map((spatial.compositions ?? []).map((item) => [item.id, item]));
  const included = new Set<string>();
  const assets = new Map<string, boolean>();
  const materials = new Set<string>();
  const animations = new Set<string>();
  const layouts = new Set<string>();
  const motionTracks = new Set<string>();
  const addImage = (id: string, alpha = false) => assets.set(id, alpha || assets.get(id) || false);
  const visitValue = (value: NonNullable<StageNodeWire['inputs']>[string]) => {
    if (typeof value !== 'object' || Array.isArray(value)) return;
    switch (value.kind) {
      case 'motion-track':
        motionTracks.add(value.id);
        break;
      case 'animation':
        animations.add(value.id);
        break;
      case 'material':
        materials.add(value.id);
        break;
      case 'asset':
        // A binding may use the image as an alpha-sampled Visual or texture.
        if (project.assets[value.id]?.data.kind === 'image') addImage(value.id, true);
        break;
    }
  };
  const visitComposition = (id: string) => {
    if (included.has(id)) return;
    const composition = compositions.get(id);
    if (!composition) throw new Error(`Missing Composition '${id}'.`);
    included.add(id);
    for (const input of Object.values(composition.inputs ?? {})) visitValue(input.default);
    composition.nodes.forEach(visit);
  };
  const visit = (node: StageNodeWire) => {
    if (node.motion) motionTracks.add(node.motion.track.id);
    Object.values(node.inputs ?? {}).forEach(visitValue);
    if (node.visual?.kind === 'image') addImage(node.visual.image.id, roomMounts !== undefined);
    if (node.visual?.kind === 'animation') animations.add(node.visual.animation.id);
    if (node.mesh?.texture)
      addImage(
        node.mesh.texture.id,
        roomMounts !== undefined || node.inputRegion?.sampleVisualAlpha,
      );
    if (node.inputRegion?.alphaMask) addImage(node.inputRegion.alphaMask.id, true);
    if (node.inputRegion?.sampleVisualAlpha && node.visual?.kind === 'image')
      addImage(node.visual.image.id, true);
    for (const application of [
      node.materialApplication,
      node.flattenMaterialApplication,
      node.mesh?.materialApplication,
      node.layoutSurface?.materialApplication,
    ]) {
      if (!application) continue;
      materials.add(application.material.id);
      for (const texture of application.textures) addImage(texture.source.id);
    }
    if (node.layoutSurface) layouts.add(node.layoutSurface.layout.id);
    if (node.composition) visitComposition(node.composition.id);
    node.children?.forEach(visit);
  };
  if (compositionContext) {
    visitComposition(compositionContext.compositionId);
    Object.values(compositionContext.inputs).forEach(visitValue);
  } else stages.forEach((stage) => stage.nodes.forEach(visit));
  const resources: PreviewResourceManifestEntry[] = [];
  const animationDefinitions = await Promise.all(
    [...animations].sort().map(async (id) => {
      const animation = project.animations[id]?.data;
      if (!animation) throw new Error(`Missing Animation '${id}'.`);
      return {
        id,
        canvas: animation.canvas,
        defaultMotionId: animation.defaultMotionId,
        motions: await Promise.all(
          animation.motions.map(async (motion) => {
            if (motion.kind === 'video') {
              const assetId = motion.video.$ref.id;
              const asset = parseAssetData(project.assets[assetId]?.data);
              if (asset?.kind !== 'video')
                throw new Error(`Stage Animation '${id}/${motion.id}' has an invalid Video Asset.`);
              const prepared = await window.noveltea.prepareOpaqueVideo(projectSessionId, {
                animationId: id,
                motionId: motion.id,
                assetId,
                sourcePath: asset.source.path,
                canvas: animation.canvas,
                ...(motion.sourceRange ? { sourceRange: motion.sourceRange } : {}),
                ...(motion.frameSampling ? { frameSampling: motion.frameSampling } : {}),
              });
              const prefix = `prepared-video-${prepared.contentHash.slice(0, 16)}`;
              const streamId = `${prefix}-stream`;
              const video = prepared.browserVideo;
              resources.push({
                resourceId: `asset:${streamId}`,
                sourceKind: 'prepared-media',
                assetId: streamId,
                usageRoles: ['stage-preview'],
                fetchProjectRelativePath: video.projectRelativePath,
                logicalPath: `project:/${video.projectRelativePath}`,
                contentHash: `sha256:${video.contentHash}`,
                byteSize: video.byteSize,
                kind: 'video',
                sampling: 'linear',
                width: video.width,
                height: video.height,
              });
              if (prepared.alphaWebp) {
                const alpha = prepared.alphaWebp;
                resources.push({
                  resourceId: `asset:${prefix}-alpha`,
                  sourceKind: 'prepared-media',
                  assetId: `${prefix}-alpha`,
                  usageRoles: ['stage-preview'],
                  fetchProjectRelativePath: alpha.projectRelativePath,
                  logicalPath: `project:/${alpha.projectRelativePath}`,
                  contentHash: `sha256:${alpha.contentHash}`,
                  byteSize: alpha.byteSize,
                  kind: 'video-alpha',
                  sampling: 'linear',
                  width: alpha.width,
                  height: alpha.height,
                });
              }
              return {
                id: motion.id,
                kind: 'sprite-sequence' as const,
                markers: motion.markers,
                frames: prepared.frameDurationsMs.map((durationMs) => ({
                  image: { kind: 'asset', id: streamId },
                  durationMs,
                })),
              };
            }
            return {
              id: motion.id,
              kind: motion.kind,
              markers: motion.markers,
              frames: motion.frames.map((frame) => {
                addImage(frame.image.$ref.id, true);
                return {
                  image: { kind: 'asset', id: frame.image.$ref.id },
                  durationMs: frame.durationMs,
                };
              }),
            };
          }),
        ),
      };
    }),
  );
  const layoutDocuments: Record<string, unknown>[] = [];
  for (const id of [...layouts].sort()) {
    const layout = parseLayoutData(project.layouts[id]?.data);
    if (!layout) throw new Error(`Missing Layout '${id}'.`);
    for (const application of layout.dependencies.materials)
      materials.add(application.material.$ref.id);
    const built = await layoutAdapter.build({
      ...context,
      root: { kind: 'layout-preview', recordId: id },
      inputs: { displayPreference: context.inputs.displayPreference },
    });
    resources.push(...built.resources);
    layoutDocuments.push(built.data);
  }
  const projection = await materialProjection(
    project,
    projectSessionId,
    [...materials].sort(),
    context.hostCapabilities.activeShaderVariant,
    true,
  );
  resources.push(...projection.resources);
  for (const [id, alpha] of assets) {
    const resource = await assetManifestEntry(project, projectSessionId, id, 'stage-preview');
    if (resource.sourceKind !== 'authoring-asset' || resource.kind !== 'image')
      throw new Error(`Stage image '${id}' is not an Image Asset.`);
    const existing = resources.findIndex((item) => item.resourceId === resource.resourceId);
    if (existing >= 0) {
      const old = resources[existing];
      if (old.sourceKind === 'authoring-asset' && old.kind === 'image' && alpha)
        resources[existing] = { ...old, retainAlphaCoverage: true };
    } else resources.push(alpha ? { ...resource, retainAlphaCoverage: true } : resource);
  }
  // A panel and a spatial attachment can reference the same image; alpha is
  // the union of their preparation requirements, not a conflicting identity.
  const alphaIds = new Set(
    resources.flatMap((item) =>
      item.sourceKind === 'authoring-asset' && item.kind === 'image' && item.retainAlphaCoverage
        ? [item.resourceId]
        : [],
    ),
  );
  const normalizedResources = resources.map((item) =>
    item.sourceKind === 'authoring-asset' && item.kind === 'image' && alphaIds.has(item.resourceId)
      ? { ...item, retainAlphaCoverage: true }
      : item,
  );
  const settings = projectSettingsFromProject(project);
  const profile = effectivePreviewDisplay(context.inputs.displayPreference, settings.display);
  return {
    resources: normalizedResources,
    data: {
      schema: compositionContext ? 'noveltea.composition-preview' : 'noveltea.stage-preview',
      environment: {
        profile: {
          name: profile.name,
          nativeResolution: profile.nativeResolution,
          scalePolicy: { ui: 'inherit', text: 'inherit' },
        },
        project: {
          referenceResolution: settings.display.referenceResolution,
          worldRasterPolicy: settings.display.worldRasterPolicy,
          barColor: settings.display.barColor,
          accessibility: settings.accessibility,
        },
      },
      ...(compositionContext ? { compositionContext } : { stages, mounts }),
      compositions: [...included].sort().map((id) => compositions.get(id)),
      motionTracks: (spatial.motionTracks ?? []).filter((track) => motionTracks.has(track.id)),
      animations: animationDefinitions,
      layouts: layoutDocuments,
      shaderMaterials: projection.shaderMaterials,
      sampleTimeMs: context.inputs.sampleTimeMs,
    },
  };
}

async function buildSpatialPreview(
  context: FocusedPreviewBuildContext<
    z.infer<typeof stagePreviewInputsSchema> | z.infer<typeof compositionPreviewInputsSchema>
  >,
): Promise<FocusedRecordPreviewDocument> {
  const built = await buildSpatialPreviewContent(context);
  return finishDocument({
    kind: 'testInputs' in context.inputs ? 'composition-preview' : 'stage-preview',
    recordId: context.root.recordId,
    projectInstanceId: context.projectInstanceId,
    projectRevision: context.projectRevision,
    inputRevision: context.inputRevision,
    ...built,
  });
}

const stageAdapter: FocusedPreviewAdapter<z.infer<typeof stagePreviewInputsSchema>> = {
  kind: 'stage-preview',
  inputSchema: stagePreviewInputsSchema,
  topologyDependent: true,
  owningPath: (root) => `/stages/${root.recordId}`,
  build: buildSpatialPreview,
};
const compositionAdapter: FocusedPreviewAdapter<z.infer<typeof compositionPreviewInputsSchema>> = {
  kind: 'composition-preview',
  inputSchema: compositionPreviewInputsSchema,
  topologyDependent: true,
  owningPath: (root) => `/compositions/${root.recordId}`,
  build: buildSpatialPreview,
};

const adapters = new Map<FocusedPreviewDocumentKind, FocusedPreviewAdapter>([
  [layoutAdapter.kind, layoutAdapter],
  [roomAdapter.kind, roomAdapter],
  [stageAdapter.kind, stageAdapter],
  [compositionAdapter.kind, compositionAdapter],
]);

export function focusedPreviewAdapterFor(kind: FocusedPreviewDocumentKind): FocusedPreviewAdapter {
  const adapter = adapters.get(kind);
  if (!adapter)
    throw new Error(`No production focused preview adapter is registered for '${kind}'.`);
  return adapter;
}

export function validateFocusedPreviewInputs(kind: FocusedPreviewDocumentKind, inputs: unknown) {
  return focusedPreviewAdapterFor(kind).inputSchema.parse(inputs);
}
