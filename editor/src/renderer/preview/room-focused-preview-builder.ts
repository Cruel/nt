import { animationDataSchema } from '../../shared/project-schema/authoring-animations';
import type {
  AuthoringDependencyGraphDiagnostic,
  AuthoringDependencyGraphSnapshot,
  AuthoringDependencyNodeKey,
} from '../../shared/authoring-dependency-contracts';
import {
  recordContributionKey,
  serializeAuthoringDependencyNodeKey,
} from '../../shared/authoring-graph-queries';
import type {
  PreviewResourceManifestEntry,
  RoomPreviewInputs,
} from '../../shared/focused-preview-contracts';
import { analyzeHookRegistry } from '../../shared/hook-registry-analysis';
import { lowerManagedLuaLocalizationForFocusedPreview } from '../../shared/authoring-lua-localization-lowering';
import type { NativeRendererGraphSnapshot } from '../project/native-authoring-graph-projection';
import { lowerLayoutContractForWire } from '../../shared/layout-contract-lowering';
import { resolveMessage } from '../../shared/message-resolution';
import {
  resolveStructuredMessageText,
  structuredMessageForPath,
} from '../../shared/authoring-structured-messages';
import { effectivePreviewDisplay } from '../../shared/preview-display';
import { effectivePreviewLocale, projectWithPreviewLocale } from '../../shared/preview-locale';
import {
  PSEUDO_PREVIEW_LOCALE,
  pseudoLocalizeRmlMessages,
  pseudoLocalizeText,
} from '../../shared/pseudo-localization';
import { parseAssetData } from '../../shared/project-schema/authoring-assets';
import type { CursorTarget } from '../../shared/project-schema/authoring-cursor-vocabulary';
import type {
  InteractableHotspotTarget,
  InteractionSubjectData,
  RoomHotspotTarget,
} from '../../shared/project-schema/authoring-features';
import {
  gameplayInstanceKindForCollection,
  resolveGameplayInstanceRecord,
} from '../../shared/project-schema/authoring-archetypes';
import {
  parseCharacterData,
  type CharacterData,
} from '../../shared/project-schema/authoring-characters';
import { resolveCharacterPresentationLayers } from '../../shared/project-schema/character-project';
import type { AuthoringCollectionKey } from '../../shared/project-schema/authoring-collections';
import type {
  AuthoringProject,
  AuthoringRecordBase,
} from '../../shared/project-schema/authoring-project';
import { parseInteractableData } from '../../shared/project-schema/authoring-interactables';
import { effectiveInteractableInstanceProperties } from '../../shared/project-schema/authoring-interactable-properties';
import {
  parseLayoutData,
  type LayoutLuaSourceData,
  type LayoutSourceData,
} from '../../shared/project-schema/authoring-layouts';
import { authoredLayoutSourceUrl } from '../../shared/project-schema/layout-source-url';
import type { AuthoringSourceAnalysisArtifact } from '../../shared/project-schema/authoring-lua-analysis';
import { resolveMaterialData } from '../../shared/project-schema/authoring-materials';
import type {
  MaterialApplication,
  MaterialApplicationParameterOverride,
} from '../../shared/project-schema/authoring-material-applications';
import { effectiveMaterialApplication } from '../../shared/project-schema/authoring-material-applications';
import { parseRoomData, type RoomData } from '../../shared/project-schema/authoring-rooms';
import {
  roomPreviewDocumentSchema,
  type RoomPreviewDocument,
} from '../../shared/project-schema/room-preview';
import { parseScriptModuleData } from '../../shared/project-schema/authoring-script-modules';
import { buildShaderMaterialProject } from '../../shared/project-schema/shader-material-project';
import { parseVariableData } from '../../shared/project-schema/authoring-variables';
import type { ShaderVariant } from '../../shared/shader-variants';
import type { ShaderCompileOutput } from '../../shared/editor-tooling';
import { parseShaderCompileResponse } from '../../shared/shader-compile-contract';

type Diagnostic = AuthoringDependencyGraphDiagnostic;
type FocusedCondition = RoomPreviewDocument['world']['cast'][number]['condition'];
type FocusedText = RoomPreviewDocument['ui']['description'];
type FocusedVisual = RoomPreviewDocument['world']['cast'][number]['visual'];
type FocusedHotspotTarget = RoomPreviewDocument['world']['hotspots'][number]['target'];
type FocusedMaterialParameter =
  RoomPreviewDocument['world']['background']['materialParameters'][number];

function focusedMaterialLiteral(
  override: MaterialApplicationParameterOverride,
): Extract<FocusedMaterialParameter['source'], { kind: 'literal' }>['value'] {
  if (override.source.kind !== 'literal' || override.source.value === null)
    throw new Error('Validated focused-preview Material Application literal cannot be null.');
  const value = override.source.value;
  switch (override.type) {
    case 'float':
      return { type: 'float', value: value as number };
    case 'vec2':
      return { type: 'vec2', value: value as [number, number] };
    case 'vec3':
      return { type: 'vec3', value: value as [number, number, number] };
    case 'vec4':
      return { type: 'vec4', value: value as [number, number, number, number] };
    case 'color':
      return { type: 'color', value: value as { r: number; g: number; b: number; a: number } };
    case 'int':
      return { type: 'int', value: value as number };
    case 'bool':
      return { type: 'bool', value: value as boolean };
  }
}

function focusedMaterialApplication(application: MaterialApplication | null) {
  const materialParameters = Object.entries(application?.parameters ?? {})
    .sort(([left], [right]) => left.localeCompare(right))
    .map(([name, override]) => ({
      name,
      type: override.type,
      source:
        override.source.kind === 'literal'
          ? { kind: 'literal' as const, value: focusedMaterialLiteral(override) }
          : override.source.kind === 'property'
            ? { kind: 'property' as const, property: override.source.property }
            : { kind: 'standard-facet' as const, facet: override.source.facet },
    }));
  const materialTextures = Object.entries(application?.textures ?? {})
    .sort(([left], [right]) => left.localeCompare(right))
    .map(([name, override]) => ({
      name,
      source: { kind: 'asset' as const, id: override.source.$ref.id },
    }));
  return { materialParameters, materialTextures };
}

export interface BuildFocusedRoomPreviewOptions {
  project: AuthoringProject;
  projectSessionId: string;
  roomId: string;
  inputs: RoomPreviewInputs;
  graph: AuthoringDependencyGraphSnapshot;
  sourceAnalysis: readonly AuthoringSourceAnalysisArtifact<Diagnostic>[];
  activeShaderVariant: ShaderVariant;
}

export interface FocusedRoomPreviewBuildResult {
  data: RoomPreviewDocument;
  resources: PreviewResourceManifestEntry[];
  diagnostics: Diagnostic[];
  stageMounts?: { slotId: string; stageId: string }[];
}

const ownerKindByCollection = {
  rooms: 'room',
  scenes: 'scene',
  dialogues: 'dialogue',
  characters: 'character',
  interactables: 'interactable',
  verbs: 'verb',
  interactions: 'interaction',
  maps: 'map',
} as const;

const definitionCollections = Object.keys(ownerKindByCollection) as Array<
  keyof typeof ownerKindByCollection
>;

function diagnostic(path: string, message: string, code = 'focused-room.invalid'): Diagnostic {
  return { severity: 'error', code, path, message };
}

function nodeText(key: AuthoringDependencyNodeKey): string {
  return serializeAuthoringDependencyNodeKey(key);
}

function roomClosure(
  snapshot: AuthoringDependencyGraphSnapshot,
  roomId: string,
): { nodeKeys: Set<string>; edgeIds: Set<string>; owningPaths: Set<string> } {
  const graph = snapshot.graph;
  const root = nodeText({ kind: 'record', collection: 'rooms', id: roomId });
  if (!graph.nodesByKey.has(root))
    throw new Error(
      `Focused Room '${roomId}' is absent from the current dependency graph snapshot.`,
    );
  const nodeKeys = new Set<string>([root]);
  const edgeIds = new Set<string>();
  const queue = [root];
  while (queue.length > 0) {
    const current = queue.shift()!;
    for (const edgeId of graph.outgoingEdgeIdsByNodeKey.get(current) ?? []) {
      const edge = graph.edgesById.get(edgeId);
      if (!edge) continue;
      edgeIds.add(edgeId);
      // Exit target Rooms are integrity dependencies, not visual closure.
      if (
        edge.role === 'room-exit-target' ||
        edge.role === 'lua-possible-reference' ||
        edge.role === 'lua-recognized-reference' ||
        edge.role === 'lua-explicit-reference'
      )
        continue;
      const target = nodeText(edge.target);
      if (!nodeKeys.has(target)) {
        nodeKeys.add(target);
        queue.push(target);
      }
    }
  }
  const owningPaths = new Set<string>();
  for (const key of nodeKeys) {
    const node = graph.nodesByKey.get(key);
    if (node) owningPaths.add(node.owningPath);
  }
  for (const edgeId of edgeIds) {
    const edge = graph.edgesById.get(edgeId);
    if (edge) owningPaths.add(edge.sourcePath);
  }
  return { nodeKeys, edgeIds, owningPaths };
}

function closureDiagnostics(
  snapshot: AuthoringDependencyGraphSnapshot,
  closure: ReturnType<typeof roomClosure>,
): Diagnostic[] {
  return snapshot.graph.diagnostics.filter((item) =>
    [...closure.owningPaths].some(
      (path) =>
        item.path === path || item.path.startsWith(`${path}/`) || path.startsWith(`${item.path}/`),
    ),
  );
}

function closureAnalysisOwnerKeys(
  snapshot: AuthoringDependencyGraphSnapshot,
  closure: ReturnType<typeof roomClosure>,
): Set<string> {
  const owners = new Set<string>();
  for (const keyText of closure.nodeKeys) {
    const key = snapshot.graph.nodesByKey.get(keyText)?.key;
    if (key?.kind === 'record') owners.add(recordContributionKey(key.collection, key.id));
    if (key?.kind === 'nested') owners.add(recordContributionKey(key.ownerCollection, key.ownerId));
  }
  return owners;
}

function focusedCondition(value: RoomData['overlays'][number]['condition']): FocusedCondition {
  switch (value.kind) {
    case 'always':
      return { kind: 'always' };
    case 'all':
      return { kind: 'all', conditions: value.conditions.map(focusedCondition) };
    case 'any':
      return { kind: 'any', conditions: value.conditions.map(focusedCondition) };
    case 'not':
      return { kind: 'not', condition: focusedCondition(value.condition) };
    case 'lua-predicate':
      return { kind: 'lua-predicate', source: value.source };
    case 'variable-comparison':
      return {
        kind: 'variable-comparison',
        variableId: value.variable.$ref.id,
        operator: value.operator,
        ...(value.value !== undefined ? { value: value.value } : {}),
      };
    case 'property-comparison':
    case 'trait-presence':
    case 'location-comparison':
    case 'inventory-quantity-comparison':
      return { kind: 'runtime-only', conditionKind: value.kind };
  }
}

function cursorName(target: CursorTarget): string {
  if (target.kind === 'system') return target.cursor;
  if (target.kind === 'named') return target.id;
  return 'none';
}

function projectHotspotCursorName(project: AuthoringProject): string {
  const target = project.settings.cursors.defaults.hotspot;
  return target.kind === 'inherit'
    ? cursorName(project.settings.cursors.defaults.pointer)
    : cursorName(target);
}

function focusedSubjectTarget(subject: InteractionSubjectData): FocusedHotspotTarget {
  if (subject.kind === 'character')
    return { kind: 'character', characterId: subject.character.$ref.id };
  if (subject.kind === 'interactable')
    return { kind: 'interactable', interactableId: subject.interactable.$ref.id };
  if (subject.feature.ownerKind === 'room')
    return {
      kind: 'room-feature',
      roomId: subject.feature.room.$ref.id,
      featureId: subject.feature.featureId,
    };
  return {
    kind: 'interactable-feature',
    interactableId: subject.feature.interactable.$ref.id,
    featureId: subject.feature.featureId,
  };
}

function focusedRoomHotspotTarget(roomId: string, target: RoomHotspotTarget): FocusedHotspotTarget {
  if (target.kind === 'none') return { kind: 'none' };
  if (target.kind === 'owner-feature')
    return { kind: 'room-feature', roomId, featureId: target.featureId };
  if (target.kind === 'exit') return { kind: 'exit', roomId, exitId: target.exitId };
  return focusedSubjectTarget(target.subject);
}

function focusedInteractableHotspotTarget(
  interactableId: string,
  target: InteractableHotspotTarget,
): FocusedHotspotTarget {
  if (target.kind === 'none') return { kind: 'none' };
  if (target.kind === 'owner') return { kind: 'interactable', interactableId };
  if (target.kind === 'owner-feature')
    return { kind: 'interactable-feature', interactableId, featureId: target.featureId };
  return focusedSubjectTarget(target.subject);
}

function localizedText(project: AuthoringProject, key: string): string {
  const locale = effectivePreviewLocale(project);
  const result = resolveMessage(project.localization, {
    key,
    locale: locale === PSEUDO_PREVIEW_LOCALE ? project.localization.sourceLocale : locale,
  });
  const text = result.resolved?.text ?? '';
  return locale === PSEUDO_PREVIEW_LOCALE ? pseudoLocalizeText(text).text : text;
}

function focusedStructuredString(
  project: AuthoringProject,
  semanticPath: string,
  fallback: string,
) {
  const message = structuredMessageForPath(project, semanticPath);
  if (!message) return fallback;
  const locale = effectivePreviewLocale(project);
  return locale === PSEUDO_PREVIEW_LOCALE
    ? pseudoLocalizeText(message.source).text
    : resolveStructuredMessageText(project, message, locale).text;
}

function focusedText(
  project: AuthoringProject,
  value: RoomData['description'],
  semanticPath?: string,
): FocusedText {
  if (value.source.kind === 'lua-expression')
    return {
      markup: value.markup,
      source: { kind: 'lua-expression', source: value.source.source },
    };
  return {
    markup: value.markup,
    source: {
      kind: 'resolved',
      text:
        value.source.kind === 'inline'
          ? semanticPath
            ? focusedStructuredString(project, semanticPath, value.source.text)
            : value.source.text
          : localizedText(project, value.source.key),
    },
  };
}

function characterVisual(
  data: CharacterData,
  requestedProfileId: string | null | undefined,
  requestedPoseId: string | null,
  expressionId: string | null,
  appearanceId: string | null | undefined,
  idleId: string | null,
  path: string,
  diagnostics: Diagnostic[],
): FocusedVisual {
  const profileId = requestedProfileId ?? data.defaults.profileId;
  const profile = data.profiles.find((item) => item.id === profileId) ?? data.profiles[0];
  const requestedPose = requestedPoseId ?? profile?.defaultPoseId ?? '';
  const selectedExpressionId = expressionId ?? data.defaults.expressionId;
  const expression =
    data.expressions.find((item) => item.id === selectedExpressionId) ?? data.expressions[0];
  const pose =
    profile?.poses.find((item) => item.id === requestedPose) ?? profile?.poses[0] ?? null;
  const resolvedPoseId = pose?.id ?? requestedPose;
  const selectedAppearanceId = appearanceId ?? data.defaults.appearanceId;
  const selectedIdleId = idleId ?? data.defaults.idleId;
  const idle = selectedIdleId ? data.idles.find((item) => item.id === selectedIdleId) : null;
  if (!profile) diagnostics.push(diagnostic(path, 'Character has no resolvable profile.'));
  if (!pose) diagnostics.push(diagnostic(path, 'Character has no resolvable pose.'));
  if (!expression) diagnostics.push(diagnostic(path, 'Character has no resolvable expression.'));
  if (selectedIdleId && !idle)
    diagnostics.push(diagnostic(path, `Character idle '${selectedIdleId}' is missing.`));
  return {
    profileId: profile?.id ?? profileId,
    requestedPoseId: requestedPose,
    resolvedPoseId,
    expressionId: expression?.id ?? selectedExpressionId,
    appearanceId: selectedAppearanceId,
    idleId: idle?.id ?? null,
    layers: resolveCharacterPresentationLayers(
      data,
      profile?.id ?? profileId,
      resolvedPoseId,
      expression?.id ?? selectedExpressionId,
      selectedAppearanceId,
    ).map((layer) => ({
      id: layer.id,
      role: layer.role,
      visual:
        layer.visual?.kind === 'image'
          ? { kind: 'image' as const, assetId: layer.visual.image.$ref.id }
          : layer.visual?.kind === 'animation'
            ? {
                kind: 'animation' as const,
                animationId: layer.visual.animation.$ref.id,
                motionId: layer.visual.motionId,
                playback: layer.visual.playback,
              }
            : null,
      materialId: layer.materialApplication?.material.$ref.id ?? null,
      ...focusedMaterialApplication(layer.materialApplication),
      offset: layer.offset,
      scale: layer.scale,
      anchor: layer.anchor,
      visible: layer.visible,
    })),
    idle: idle
      ? {
          kind: idle.kind,
          amplitude: idle.amplitude,
          periodMs: idle.periodMs,
          clock: idle.clock,
        }
      : null,
  };
}

function sourceComponent(
  project: AuthoringProject,
  value: LayoutSourceData,
  options: Readonly<{ pseudoLocalizeMessages?: boolean }> = {},
) {
  if (value.sourceMode === 'inline')
    return {
      kind: 'inline' as const,
      text: options.pseudoLocalizeMessages
        ? pseudoLocalizeRmlMessages(project, value.sourceText)
        : value.sourceText,
    };
  const assetId = value.sourceAsset?.$ref.id;
  const asset = assetId ? parseAssetData(project.assets[assetId]?.data) : null;
  return {
    kind: 'asset' as const,
    logicalPath: asset ? `project:/${asset.source.path}` : `project:/__missing/${assetId ?? ''}`,
  };
}

function luaSourceComponent(value: LayoutLuaSourceData) {
  return { kind: 'inline' as const, text: value.sourceText };
}

function layoutHasExecutableRmlLua(
  analyses: readonly AuthoringSourceAnalysisArtifact<Diagnostic>[],
  layoutId: string,
): boolean {
  const prefix = `/layouts/${layoutId}/`;
  return analyses.some(
    (artifact) =>
      artifact.complete &&
      artifact.regions.some(
        (region) => region.sourcePath.startsWith(prefix) && region.sourceKind !== 'lua-field',
      ),
  );
}

function gameHudLayoutId(project: AuthoringProject): string | null {
  return project.settings.ui.systemLayouts['game-hud']?.$ref.id ?? null;
}

function buildLayouts(
  project: AuthoringProject,
  room: RoomData,
  analyses: readonly AuthoringSourceAnalysisArtifact<Diagnostic>[],
  diagnostics: Diagnostic[],
) {
  const output: RoomPreviewDocument['layouts'] = [];
  const append = (
    layoutId: string | null,
    instanceId: string,
    mount: RoomPreviewDocument['layouts'][number]['mount'],
  ) => {
    if (layoutId === null) {
      output.push({
        instanceId,
        layoutId: null,
        mount,
        source: { kind: 'builtin-game-hud' },
        scriptEnabled: false,
        containsDedicatedLuaSource: false,
        containsExecutableRmlLua: false,
        contract: null,
        scalePolicy: { ui: 'inherit', text: 'inherit' },
      });
      return;
    }
    const record = project.layouts[layoutId];
    const data = parseLayoutData(record?.data);
    if (!data) {
      diagnostics.push(diagnostic(`/layouts/${layoutId}`, `Layout '${layoutId}' is invalid.`));
      return;
    }
    const lua = luaSourceComponent(data.lua);
    const rml = sourceComponent(project, data.rml, {
      pseudoLocalizeMessages: effectivePreviewLocale(project) === PSEUDO_PREVIEW_LOCALE,
    });
    output.push({
      instanceId,
      layoutId,
      mount,
      source: {
        kind: 'authored',
        layoutKind: data.layoutKind,
        templateId: data.layoutKind === 'fragment' ? 'layout-fragment-host-v1' : null,
        sourceUrl: authoredLayoutSourceUrl(project, layoutId, data.rml),
        defaultParent: data.mount.defaultParent ?? null,
        scopedStyles: data.mount.scopedStyles,
        scriptNamespace: data.script.namespace ?? null,
        rml,
        rcss: sourceComponent(project, data.rcss),
        lua,
      },
      scriptEnabled: data.script.enabled,
      containsDedicatedLuaSource:
        new TextEncoder().encode(lua.text.replace(/^\uFEFF/, '')).byteLength > 0,
      containsExecutableRmlLua: layoutHasExecutableRmlLua(analyses, layoutId),
      contract: lowerLayoutContractForWire(data.contract),
      scalePolicy: data.scalePolicy ?? { ui: 'inherit', text: 'inherit' },
    });
  };
  append(gameHudLayoutId(project), 'game-hud', { kind: 'game-hud' });
  room.overlays.forEach((overlay) =>
    append(overlay.layout.$ref.id, `room-overlay:${overlay.id}`, {
      kind: 'room-overlay',
      overlayId: overlay.id,
      order: overlay.order,
      visible: overlay.visible,
    }),
  );
  room.placements.forEach((placement) => {
    if (!placement.presentation.layout) return;
    append(placement.presentation.layout.$ref.id, `room-placement:${placement.id}`, {
      kind: 'room-placement',
      placementId: placement.id,
      order: placement.presentation.layoutOrder,
    });
  });
  return output.sort((left, right) => left.instanceId.localeCompare(right.instanceId));
}

function admissionTargetFromNode(
  key: AuthoringDependencyNodeKey,
): { kind: 'record'; collection: AuthoringCollectionKey; id: string } | null {
  if (key.kind === 'record') return { kind: 'record', collection: key.collection, id: key.id };
  return null;
}

type AdmissionTarget =
  | { kind: 'record'; collection: AuthoringCollectionKey; id: string }
  | {
      kind: 'property-value';
      owner: {
        kind: (typeof ownerKindByCollection)[keyof typeof ownerKindByCollection];
        id: string;
      };
      propertyId: string;
    };

function admissionTargets(
  snapshot: AuthoringDependencyGraphSnapshot,
  closure: ReturnType<typeof roomClosure>,
): AdmissionTarget[] {
  const targets: AdmissionTarget[] = [];
  const correlatedProperties = new Map<string, { owner: boolean; target: AdmissionTarget }>();
  for (const edgeId of closure.edgeIds) {
    const edge = snapshot.graph.edgesById.get(edgeId);
    if (
      !edge ||
      !['lua-possible-reference', 'lua-recognized-reference', 'lua-explicit-reference'].includes(
        edge.role,
      )
    )
      continue;
    if (!edge.facets.includes('preview-visual') && !edge.facets.includes('preview-ui')) continue;
    const propertyId = edge.detail?.propertyId;
    const propertyOwnerCollection = edge.detail?.propertyOwnerCollection as
      | keyof typeof ownerKindByCollection
      | undefined;
    const propertyOwnerId = edge.detail?.propertyOwnerId;
    if (propertyId && propertyOwnerCollection && propertyOwnerId) {
      const ownerKind = ownerKindByCollection[propertyOwnerCollection];
      if (!ownerKind) continue;
      const correlationKey = `${edge.role}:${edge.sourcePath}:${propertyOwnerCollection}:${propertyOwnerId}:${propertyId}:${edge.evidence?.map((item) => JSON.stringify(item)).join('|') ?? ''}`;
      const correlated = correlatedProperties.get(correlationKey) ?? {
        owner: false,
        target: {
          kind: 'property-value' as const,
          owner: { kind: ownerKind, id: propertyOwnerId },
          propertyId,
        },
      };
      if (
        edge.target.kind === 'record' &&
        edge.target.collection === propertyOwnerCollection &&
        edge.target.id === propertyOwnerId &&
        snapshot.graph.nodesByKey.has(nodeText(edge.target))
      )
        correlated.owner = true;
      correlatedProperties.set(correlationKey, correlated);
      continue;
    }
    const target = admissionTargetFromNode(edge.target);
    if (target) targets.push(target);
  }
  for (const correlation of correlatedProperties.values())
    if (correlation.owner) targets.push(correlation.target);
  const byKey = new Map<string, AdmissionTarget>();
  for (const target of targets) byKey.set(JSON.stringify(target), target);
  return [...byKey.values()].sort((a, b) => JSON.stringify(a).localeCompare(JSON.stringify(b)));
}

function compositionDraftTargets(
  snapshot: AuthoringDependencyGraphSnapshot,
  moduleId: string | null,
): AdmissionTarget[] {
  if (!moduleId) return [];
  const moduleSourcePrefix = `/scripts/${moduleId}/`;
  const targets: AdmissionTarget[] = [];
  for (const edge of snapshot.graph.edgesById.values()) {
    if (
      !['lua-possible-reference', 'lua-recognized-reference', 'lua-explicit-reference'].includes(
        edge.role,
      )
    )
      continue;
    const fromComposition =
      edge.sourcePath.startsWith(moduleSourcePrefix) ||
      edge.evidence?.some(
        (evidence) =>
          evidence.kind === 'lua-occurrence' &&
          evidence.occurrence.sourcePath.startsWith(moduleSourcePrefix),
      );
    if (!fromComposition) continue;
    const target = admissionTargetFromNode(edge.target);
    if (
      target?.kind === 'record' &&
      (target.collection === 'characters' || target.collection === 'interactables')
    )
      targets.push(target);
  }
  return [...new Map(targets.map((target) => [JSON.stringify(target), target])).values()].sort(
    (left, right) => JSON.stringify(left).localeCompare(JSON.stringify(right)),
  );
}

function recordForOwner(
  project: AuthoringProject,
  kind: string,
  id: string,
): AuthoringRecordBase | null {
  const collection = `${kind}s` as AuthoringCollectionKey;
  const record =
    (project[collection] as Record<string, AuthoringRecordBase> | undefined)?.[id] ?? null;
  if (!record) return null;
  const gameplayKind = gameplayInstanceKindForCollection(collection);
  return gameplayKind ? resolveGameplayInstanceRecord(project, gameplayKind, record) : record;
}

function resolvedProperty(
  project: AuthoringProject,
  kind: string,
  id: string,
  propertyId: string,
): { kind: 'value'; value: null | boolean | number | string } | { kind: 'missing' } {
  if (kind === 'interactable') {
    const instance = project.interactableInstances[id];
    if (instance) {
      const property = effectiveInteractableInstanceProperties(project, instance).find(
        (item) => item.id === propertyId,
      );
      if (!property?.hasValue || property.value === undefined || typeof property.value === 'object')
        return { kind: 'missing' };
      return { kind: 'value', value: property.value };
    }
  }
  const record = recordForOwner(project, kind, id);
  const local = record?.localProperties?.find((property) => property.id === propertyId);
  if (local)
    return typeof local.value === 'object'
      ? { kind: 'missing' }
      : { kind: 'value', value: local.value };
  for (const traitId of record?.traits ?? []) {
    const member = project.traits[traitId]?.properties.find(
      (property) => property.id === propertyId,
    );
    if (member?.defaultValue !== undefined)
      return typeof member.defaultValue === 'object'
        ? { kind: 'missing' }
        : { kind: 'value', value: member.defaultValue };
  }
  return { kind: 'missing' };
}

function buildAdmissionAndState(
  project: AuthoringProject,
  roomId: string,
  room: RoomData,
  targets: readonly AdmissionTarget[],
  compositionTargets: readonly AdmissionTarget[],
  structuredConditionVariableIds: readonly string[],
) {
  const definitions = new Map<
    string,
    { collection: (typeof definitionCollections)[number]; id: string }
  >();
  const variableIds = new Set<string>();
  const properties = new Map<string, { ownerKind: string; ownerId: string; propertyId: string }>();
  const interactableLocationIds = new Set<string>();
  for (const target of targets) {
    if (target.kind === 'record') {
      if (
        definitionCollections.includes(target.collection as (typeof definitionCollections)[number])
      )
        definitions.set(`${target.collection}:${target.id}`, {
          collection: target.collection as (typeof definitionCollections)[number],
          id: target.id,
        });
      if (target.collection === 'variables') variableIds.add(target.id);
      if (target.collection === 'interactables') interactableLocationIds.add(target.id);
    } else if (target.kind === 'property-value') {
      properties.set(`${target.owner.kind}:${target.owner.id}:${target.propertyId}`, {
        ownerKind: target.owner.kind,
        ownerId: target.owner.id,
        propertyId: target.propertyId,
      });
    }
  }
  for (const occurrence of room.interactables) {
    const interactableId = occurrence.interactable.$ref.id;
    const instance = project.interactableInstances[interactableId];
    if (instance) {
      const definitionId = instance.definition.$ref.id;
      definitions.set(`interactables:${definitionId}`, {
        collection: 'interactables',
        id: definitionId,
      });
      const definition = parseInteractableData(
        recordForOwner(project, 'interactable', definitionId)?.data,
      );
      const materialApplication = definition
        ? effectiveMaterialApplication(
            definition.presentation.materialApplication,
            instance.materialApplication,
          )
        : null;
      for (const override of Object.values(materialApplication?.parameters ?? {})) {
        if (override.source.kind !== 'property') continue;
        const propertyId = override.source.property;
        properties.set(`interactable:${interactableId}:${propertyId}`, {
          ownerKind: 'interactable',
          ownerId: interactableId,
          propertyId,
        });
      }
    }
    interactableLocationIds.add(interactableId);
  }
  const compositionDraftCharacterIds = new Set<string>();
  const compositionDraftInteractableIds = new Set<string>();
  for (const target of compositionTargets) {
    if (target.kind !== 'record') continue;
    if (target.collection === 'characters') compositionDraftCharacterIds.add(target.id);
    if (target.collection === 'interactables') compositionDraftInteractableIds.add(target.id);
  }
  const sortedDefinitions = [...definitions.values()].sort((a, b) =>
    `${a.collection}:${a.id}`.localeCompare(`${b.collection}:${b.id}`),
  );
  const sortedProperties = [...properties.values()].sort((a, b) =>
    `${a.ownerKind}:${a.ownerId}:${a.propertyId}`.localeCompare(
      `${b.ownerKind}:${b.ownerId}:${b.propertyId}`,
    ),
  );
  const sortedVariableIds = [...variableIds].sort();
  const sortedStateVariableIds = [
    ...new Set([...sortedVariableIds, ...structuredConditionVariableIds]),
  ].sort();
  const sortedLocationIds = [...interactableLocationIds].sort();
  return {
    admission: {
      definitions: sortedDefinitions,
      variableIds: sortedVariableIds,
      properties: sortedProperties,
      interactableLocationIds: sortedLocationIds,
      compositionDraftCharacterIds: [...compositionDraftCharacterIds].sort(),
      compositionDraftInteractableIds: [...compositionDraftInteractableIds].sort(),
    },
    state: {
      variables: sortedStateVariableIds.flatMap((id) => {
        const data = parseVariableData(project.variables[id]?.data);
        return data && data.type !== 'message' ? [{ id, type: data.type, value: data.value }] : [];
      }),
      properties: sortedProperties.map((property) => ({
        ...property,
        result: resolvedProperty(
          project,
          property.ownerKind,
          property.ownerId,
          property.propertyId,
        ),
      })),
      definitions: sortedDefinitions.map((item) => ({
        ...item,
        displayName:
          item.collection === 'rooms' ||
          item.collection === 'scenes' ||
          item.collection === 'dialogues' ||
          item.collection === 'characters' ||
          item.collection === 'interactables'
            ? (((project[item.collection][item.id]?.data as { displayName?: unknown } | undefined)
                ?.displayName as string | undefined) ?? null)
            : null,
      })),
      interactableLocations: sortedLocationIds.flatMap((interactableId) => {
        const instance = project.interactableInstances[interactableId];
        return instance ? [{ interactableId, location: structuredClone(instance.location) }] : [];
      }),
    },
  };
}

function structuredConditionVariableIds(room: RoomData): string[] {
  const values = [
    ...room.overlays.map((item) => item.condition),
    ...room.cast.map((item) => item.condition),
    ...room.props.map((item) => item.condition),
    ...room.environments.map((item) => item.condition),
    ...room.exits.map((item) => item.condition),
  ];
  const ids = new Set<string>();
  const collect = (condition: (typeof values)[number]) => {
    if (condition.kind === 'variable-comparison') ids.add(condition.variable.$ref.id);
    else if (condition.kind === 'all' || condition.kind === 'any')
      condition.conditions.forEach(collect);
    else if (condition.kind === 'not') collect(condition.condition);
  };
  values.forEach(collect);
  return [...ids].sort();
}

function collectVisualIds(data: RoomPreviewDocument) {
  const assets = new Set<string>();
  const materials = new Set<string>();
  const addAsset = (id: string | null) => id && !id.startsWith('prepared-video-') && assets.add(id);
  const addMaterial = (id: string | null) => id && materials.add(id);
  const addApplicationTextures = (
    textures: readonly RoomPreviewDocument['world']['background']['materialTextures'][number][],
  ) => textures.forEach((texture) => addAsset(texture.source.id));
  addAsset(data.world.background.assetId);
  addMaterial(data.world.background.materialId);
  addApplicationTextures(data.world.background.materialTextures);
  for (const item of [...data.world.persistentCharacters, ...data.world.cast]) {
    for (const layer of item.visual.layers) {
      if (layer.visual?.kind === 'image') addAsset(layer.visual.assetId);
      addMaterial(layer.materialId);
      addApplicationTextures(layer.materialTextures);
    }
  }
  for (const item of data.world.interactables) {
    if (item.visual?.kind === 'image') addAsset(item.visual.assetId);
    addMaterial(item.materialId);
    addApplicationTextures(item.materialTextures);
  }
  for (const item of data.world.props) {
    addAsset(item.assetId);
    addMaterial(item.materialId);
    addApplicationTextures(item.materialTextures);
  }
  for (const item of data.world.environments) {
    if (item.visual?.kind === 'image') addAsset(item.visual.assetId);
    addMaterial(item.materialId);
    addApplicationTextures(item.materialTextures);
  }
  for (const animation of data.world.animations)
    for (const motion of animation.motions)
      for (const frame of motion.frames) addAsset(frame.assetId);
  return { assets, materials };
}

function completeMaterialClosure(project: AuthoringProject, materialIds: Set<string>) {
  const assetIds = new Set<string>();
  for (const id of materialIds) {
    const resolved = resolveMaterialData(project, id).data;
    if (!resolved) continue;
    for (const texture of Object.values(resolved.textures))
      if (texture.source && '$ref' in texture.source) assetIds.add(texture.source.$ref.id);
  }
  return { assetIds };
}

function layoutResourceIds(project: AuthoringProject, layouts: RoomPreviewDocument['layouts']) {
  const assets = new Set<string>();
  const materials = new Set<string>();
  const scripts = new Set<string>();
  for (const layout of layouts) {
    if (!layout.layoutId) continue;
    const data = parseLayoutData(project.layouts[layout.layoutId]?.data);
    if (!data) continue;
    for (const family of ['images', 'fonts', 'stylesheets', 'templates', 'data'] as const)
      for (const ref of data.dependencies[family] ?? []) assets.add(ref.$ref.id);
    for (const path of data.dependencies.scripts) scripts.add(path);
    for (const application of data.dependencies.materials)
      materials.add(application.material.$ref.id);
    for (const source of [data.rml, data.rcss, data.lua])
      if (source.sourceMode === 'asset' && source.sourceAsset)
        assets.add(source.sourceAsset.$ref.id);
  }
  const defaultFont = project.settings.text.defaultFont?.$ref.id;
  if (defaultFont) assets.add(defaultFont);
  return { assets, materials, scripts };
}

async function resourceManifest(
  project: AuthoringProject,
  projectSessionId: string,
  assetIds: Set<string>,
  alphaCoverageAssetIds: Set<string>,
  projectSourcePaths: Set<string>,
  _variant: ShaderVariant,
  diagnostics: Diagnostic[],
): Promise<PreviewResourceManifestEntry[]> {
  const resources: PreviewResourceManifestEntry[] = [];
  for (const assetId of [...assetIds].sort()) {
    const data = parseAssetData(project.assets[assetId]?.data);
    if (!data) {
      diagnostics.push(
        diagnostic(`/assets/${assetId}`, `Focused resource '${assetId}' is missing or invalid.`),
      );
      continue;
    }
    const resolved = await window.noveltea.resolveProjectOriginalAssetUrl(
      projectSessionId,
      assetId,
    );
    if (!resolved.ok) {
      diagnostics.push(
        diagnostic(
          `/assets/${assetId}`,
          `Focused resource '${assetId}' could not be resolved from the active Project (${resolved.code}).`,
        ),
      );
      continue;
    }
    const base = {
      resourceId: `asset:${assetId}`,
      sourceKind: 'authoring-asset',
      assetId,
      usageRoles: ['room-preview'] as string[],
      fetchUrl: resolved.url,
      logicalPath: `project:/${data.source.path}`,
      contentHash: resolved.contentHash,
      byteSize: resolved.byteSize,
    } as const;
    resources.push(
      data.kind === 'image'
        ? {
            ...base,
            kind: 'image',
            sampling: data.sampling ?? 'linear',
            retainAlphaCoverage: alphaCoverageAssetIds.has(assetId),
          }
        : { ...base, kind: data.kind },
    );
  }
  if (projectSourcePaths.size > 0) {
    const paths = [...projectSourcePaths].sort();
    const response = await window.noveltea.readProjectTextSources({
      projectSessionId,
      entries: paths.map((projectRelativePath, index) => ({
        readKey: `room-preview-source:${index}`,
        projectRelativePath,
        expectedContentHash: null,
      })),
    });
    const byKey = new Map(response.entries.map((entry) => [entry.readKey, entry]));
    const encoder = new TextEncoder();
    paths.forEach((projectRelativePath, index) => {
      const entry = byKey.get(`room-preview-source:${index}`);
      if (!entry || entry.status !== 'ready') {
        diagnostics.push(
          diagnostic(`/layouts`, `Focused project source '${projectRelativePath}' is unavailable.`),
        );
        return;
      }
      resources.push({
        resourceId: `source:${projectRelativePath}`,
        sourceKind: 'project-source',
        usageRoles: ['room-preview'],
        fetchProjectRelativePath: projectRelativePath,
        logicalPath: `project:/${projectRelativePath}`,
        contentHash: entry.contentHash,
        byteSize: encoder.encode(entry.text).byteLength + (entry.hadUtf8Bom ? 3 : 0),
        kind: 'lua',
      });
    });
  }
  return resources.sort((a, b) => a.resourceId.localeCompare(b.resourceId));
}

export async function buildFocusedRoomPreview(
  options: BuildFocusedRoomPreviewOptions,
): Promise<FocusedRoomPreviewBuildResult> {
  const {
    project: authoredProject,
    projectSessionId,
    roomId,
    graph,
    sourceAnalysis,
    activeShaderVariant,
  } = options;
  const diagnostics: Diagnostic[] = [];
  const managedLua = lowerManagedLuaLocalizationForFocusedPreview(
    projectWithPreviewLocale(authoredProject),
  );
  const project = managedLua.project;
  diagnostics.push(
    ...managedLua.diagnostics.map((item) => ({
      severity: 'error' as const,
      code: item.code,
      path: item.path,
      message: item.message,
    })),
  );
  const sourceRecord = project.rooms[roomId];
  const record = recordForOwner(project, 'room', roomId);
  const room = parseRoomData(record?.data);
  if (!sourceRecord || !record || !room) throw new Error(`Room '${roomId}' is missing or invalid.`);
  const hookRegistry = analyzeHookRegistry(project);
  diagnostics.push(
    ...hookRegistry.diagnostics.map((item) => ({
      severity: item.severity === 'info' ? ('warning' as const) : item.severity,
      code: item.code,
      path: item.path,
      message: item.message,
    })),
  );
  const compositionHook = hookRegistry.explain('compose', roomId).winner ?? null;
  const closure = roomClosure(graph, roomId);
  const nativeGraph =
    'nativeGraph' in graph ? (graph as NativeRendererGraphSnapshot).nativeGraph : null;
  if (nativeGraph && !nativeGraph.complete) {
    const invalidInClosure = nativeGraph.incompleteOwners.find((owner) => {
      const path = `/${owner}`;
      return [...closure.owningPaths].some(
        (related) =>
          related === path || related.startsWith(`${path}/`) || path.startsWith(`${related}/`),
      );
    });
    if (invalidInClosure)
      throw new Error(
        `Focused Room '${roomId}' depends on an invalid Project Record '${invalidInClosure}'.`,
      );
  }
  const analysisOwnerKeys = closureAnalysisOwnerKeys(graph, closure);
  const relevantSourceAnalysis = sourceAnalysis.filter((artifact) =>
    analysisOwnerKeys.has(artifact.semanticOwnerKey),
  );
  diagnostics.push(...closureDiagnostics(graph, closure));
  for (const artifact of relevantSourceAnalysis)
    if (!artifact.complete)
      diagnostics.push(
        diagnostic(
          `/rooms/${roomId}`,
          'Room source analysis is incomplete; focused Lua admission cannot be built safely.',
          'focused-room.incomplete-source-analysis',
        ),
      );

  const persistentCharacters: RoomPreviewDocument['world']['persistentCharacters'] = [];
  const interactables = [...room.interactables]
    .sort((left, right) => left.id.localeCompare(right.id))
    .flatMap((occurrence) => {
      const instance = project.interactableInstances[occurrence.interactable.$ref.id];
      if (
        !instance ||
        instance.location.kind !== 'room' ||
        instance.location.room.$ref.id !== roomId
      )
        return [];
      const definition = parseInteractableData(
        recordForOwner(project, 'interactable', instance.definition.$ref.id)?.data,
      );
      if (!definition) return [];
      const materialApplication = effectiveMaterialApplication(
        definition.presentation.materialApplication,
        instance.materialApplication,
      );
      return [
        {
          occurrenceId: occurrence.id,
          interactableId: instance.id,
          condition: focusedCondition(occurrence.condition),
          placementId: occurrence.placementId,
          visual: definition.presentation.visual
            ? definition.presentation.visual.kind === 'image'
              ? { kind: 'image' as const, assetId: definition.presentation.visual.image.$ref.id }
              : {
                  kind: 'animation' as const,
                  animationId: definition.presentation.visual.animation.$ref.id,
                  motionId: definition.presentation.visual.motionId,
                  playback: definition.presentation.visual.playback,
                }
            : null,
          materialId: materialApplication?.material.$ref.id ?? null,
          ...focusedMaterialApplication(materialApplication),
          enabled: instance.enabled,
          visible: instance.visible,
          occurrenceVisible: occurrence.visible,
          order: occurrence.order,
        },
      ];
    });
  const hotspotSource = (assetId: string | null, path: string) => {
    const asset = assetId ? parseAssetData(project.assets[assetId]?.data) : null;
    if (
      asset?.kind === 'image' &&
      asset.imageMetadata &&
      asset.imageMetadata.width <= 65535 &&
      asset.imageMetadata.height <= 65535
    )
      return {
        sourceAssetId: assetId!,
        sourceWidth: asset.imageMetadata.width,
        sourceHeight: asset.imageMetadata.height,
      };
    diagnostics.push(
      diagnostic(
        path,
        'Focused Hotspot preview requires a dimensioned Image Asset no larger than 65535 pixels per axis.',
        'focused-room.hotspot-source-invalid',
      ),
    );
    return null;
  };
  const roomHotspotSource =
    room.hotspots.length > 0
      ? hotspotSource(
          room.background.asset?.$ref.id ?? null,
          `/rooms/${roomId}/data/background/asset`,
        )
      : null;
  const hotspots: RoomPreviewDocument['world']['hotspots'] = roomHotspotSource
    ? room.hotspots.map((hotspot) => ({
        ownerKind: 'room' as const,
        occurrenceId: null,
        ownerId: roomId,
        hotspotId: hotspot.id,
        label: hotspot.label,
        condition: focusedCondition(hotspot.condition),
        inputOrder: hotspot.inputOrder,
        shape: { kind: 'rect' as const, bounds: { ...hotspot.shape.bounds } },
        target: focusedRoomHotspotTarget(roomId, hotspot.target),
        cursor: hotspot.cursor ? cursorName(hotspot.cursor) : projectHotspotCursorName(project),
        ...roomHotspotSource,
        placementId: null,
      }))
    : [];
  for (const occurrence of interactables) {
    const instance = project.interactableInstances[occurrence.interactableId];
    const definition = instance
      ? parseInteractableData(
          recordForOwner(project, 'interactable', instance.definition.$ref.id)?.data,
        )
      : null;
    if (!definition || definition.presentation.hotspots.kind === 'none') continue;
    const visual = definition.presentation.visual;
    const animation =
      visual?.kind === 'animation'
        ? animationDataSchema.safeParse(project.animations[visual.animation.$ref.id]?.data)
        : null;
    const source = animation?.success
      ? {
          sourceAssetId: null,
          sourceWidth: animation.data.canvas.width,
          sourceHeight: animation.data.canvas.height,
        }
      : hotspotSource(
          visual?.kind === 'image' ? visual.image.$ref.id : null,
          `/interactables/${instance?.definition.$ref.id ?? occurrence.interactableId}/data/presentation/visual`,
        );
    if (!source) continue;
    const fallbackCursor = definition.presentation.cursor
      ? cursorName(definition.presentation.cursor)
      : projectHotspotCursorName(project);
    if (definition.presentation.hotspots.kind === 'visual-alpha') {
      const hotspot = definition.presentation.hotspots.hotspot;
      hotspots.push({
        ownerKind: 'interactable',
        occurrenceId: occurrence.occurrenceId,
        ownerId: occurrence.interactableId,
        hotspotId: hotspot.id,
        label: hotspot.label,
        condition: focusedCondition(hotspot.condition),
        inputOrder: hotspot.inputOrder,
        shape: { kind: 'alpha' },
        target: focusedInteractableHotspotTarget(occurrence.interactableId, hotspot.target),
        cursor: fallbackCursor,
        ...source,
        placementId: occurrence.placementId,
      });
      continue;
    }
    for (const hotspot of definition.presentation.hotspots.hotspots) {
      hotspots.push({
        ownerKind: 'interactable',
        occurrenceId: occurrence.occurrenceId,
        ownerId: occurrence.interactableId,
        hotspotId: hotspot.id,
        label: hotspot.label,
        condition: focusedCondition(hotspot.condition),
        inputOrder: hotspot.inputOrder,
        shape: { kind: 'rect', bounds: { ...hotspot.shape.bounds } },
        target: focusedInteractableHotspotTarget(occurrence.interactableId, hotspot.target),
        cursor: hotspot.cursor ? cursorName(hotspot.cursor) : fallbackCursor,
        ...source,
        placementId: occurrence.placementId,
      });
    }
  }
  const layouts = buildLayouts(project, room, relevantSourceAnalysis, diagnostics);
  const targets = admissionTargets(graph, closure);
  const { admission, state } = buildAdmissionAndState(
    project,
    roomId,
    room,
    targets,
    compositionDraftTargets(graph, compositionHook?.moduleId ?? null),
    structuredConditionVariableIds(room),
  );
  const profile = effectivePreviewDisplay(
    options.inputs.displayPreference,
    project.settings.display,
  );
  const cast = room.cast.flatMap((entry) => {
    const character = parseCharacterData(
      recordForOwner(project, 'character', entry.character.$ref.id)?.data,
    );
    if (!character) {
      diagnostics.push(
        diagnostic(
          `/rooms/${roomId}/data/cast/${entry.id}`,
          `Character '${entry.character.$ref.id}' is invalid.`,
        ),
      );
      return [];
    }
    if (
      character.initialWorldState.location.kind !== 'room' ||
      character.initialWorldState.location.room.$ref.id !== roomId
    )
      return [];
    return [
      {
        entryId: entry.id,
        characterId: entry.character.$ref.id,
        condition: focusedCondition(entry.condition),
        placementId: entry.placementId,
        enabled: character.initialWorldState.enabled,
        visible: character.initialWorldState.visible,
        occurrenceVisible: entry.visible,
        order: entry.order,
        visual: characterVisual(
          character,
          entry.profileId,
          entry.poseId,
          entry.expressionId,
          entry.appearanceId,
          entry.idleId,
          `/rooms/${roomId}/data/cast/${entry.id}`,
          diagnostics,
        ),
      },
    ];
  });
  const worldAnimationIds = [
    ...new Set([
      ...[...persistentCharacters, ...cast].flatMap((item) =>
        item.visual.layers.flatMap((layer) =>
          layer.visual?.kind === 'animation' ? [layer.visual.animationId] : [],
        ),
      ),
      ...room.environments.flatMap((item) =>
        item.visual?.kind === 'animation' ? [item.visual.animation.$ref.id] : [],
      ),
      ...interactables.flatMap((item) =>
        item.visual?.kind === 'animation' ? [item.visual.animationId] : [],
      ),
    ]),
  ].sort((left, right) => left.localeCompare(right));
  const preparedVideoMotions = new Map<
    string,
    Awaited<ReturnType<typeof window.noveltea.prepareOpaqueVideo>>
  >();
  const preparedVideoResources: PreviewResourceManifestEntry[] = [];
  for (const animationId of worldAnimationIds) {
    const animation = animationDataSchema.safeParse(project.animations[animationId]?.data);
    if (!animation.success) continue;
    for (const motion of animation.data.motions) {
      if (motion.kind !== 'video') continue;
      const assetId = motion.video.$ref.id;
      const asset = parseAssetData(project.assets[assetId]?.data);
      if (asset?.kind !== 'video')
        throw new Error(
          `Video Animation '${animationId}/${motion.id}' has an invalid Video Asset.`,
        );
      const prepared = await window.noveltea.prepareOpaqueVideo(projectSessionId, {
        animationId,
        motionId: motion.id,
        assetId,
        sourcePath: asset.source.path,
        canvas: { ...animation.data.canvas },
        ...(motion.sourceRange ? { sourceRange: { ...motion.sourceRange } } : {}),
        ...(motion.frameSampling ? { frameSampling: motion.frameSampling } : {}),
      });
      preparedVideoMotions.set(`${animationId}\n${motion.id}`, prepared);
      if (prepared.reducedColorPrecision)
        diagnostics.push({
          severity: 'warning',
          path: `/animations/${animationId}/data/motions`,
          message: `Video motion '${motion.id}' has HDR/high-bit-depth input converted to SDR/8-bit BT.709.`,
          code: 'focused-room.video-color-reduced',
        });
      if (prepared.hadAudio)
        diagnostics.push({
          severity: 'warning',
          path: `/animations/${animationId}/data/motions`,
          message: `Video motion '${motion.id}' contains audio. Generic Animation is visual-only; embedded audio is ignored.`,
          code: 'focused-room.video-audio-ignored',
        });
      const preparedAssetId = `prepared-video-${prepared.contentHash.slice(0, 16)}-stream`;
      preparedVideoResources.push({
        resourceId: `asset:${preparedAssetId}`,
        sourceKind: 'prepared-media',
        assetId: preparedAssetId,
        usageRoles: ['room-preview'],
        fetchProjectRelativePath: prepared.browserVideo.projectRelativePath,
        logicalPath: `project:/${prepared.browserVideo.projectRelativePath}`,
        contentHash: `sha256:${prepared.browserVideo.contentHash}`,
        byteSize: prepared.browserVideo.byteSize,
        kind: 'video',
        sampling: 'linear',
        width: prepared.browserVideo.width,
        height: prepared.browserVideo.height,
      });
      if (prepared.alphaWebp) {
        const alphaAssetId = `prepared-video-${prepared.contentHash.slice(0, 16)}-alpha`;
        preparedVideoResources.push({
          resourceId: `asset:${alphaAssetId}`,
          sourceKind: 'prepared-media',
          assetId: alphaAssetId,
          usageRoles: ['room-preview'],
          fetchProjectRelativePath: prepared.alphaWebp.projectRelativePath,
          logicalPath: `project:/${prepared.alphaWebp.projectRelativePath}`,
          contentHash: `sha256:${prepared.alphaWebp.contentHash}`,
          byteSize: prepared.alphaWebp.byteSize,
          kind: 'video-alpha',
          sampling: 'linear',
          width: prepared.alphaWebp.width,
          height: prepared.alphaWebp.height,
        });
      }
    }
  }
  const focusedAnimations: RoomPreviewDocument['world']['animations'] = worldAnimationIds.flatMap(
    (animationId) => {
      const animation = animationDataSchema.safeParse(project.animations[animationId]?.data);
      if (!animation.success) return [];
      return [
        {
          id: animationId,
          canvas: { ...animation.data.canvas },
          defaultMotionId: animation.data.defaultMotionId,
          motions: animation.data.motions.map((motion) => {
            if (motion.kind === 'sprite-sequence')
              return {
                markers: motion.markers,
                id: motion.id,
                kind: 'sprite-sequence' as const,
                frames: motion.frames.map((frame) => ({
                  assetId: frame.image.$ref.id,
                  durationMs: frame.durationMs,
                })),
              };
            const prepared = preparedVideoMotions.get(`${animationId}\n${motion.id}`);
            if (!prepared)
              throw new Error(`Video Animation '${animationId}/${motion.id}' was not prepared.`);
            return {
              markers: motion.markers,
              id: motion.id,
              kind: 'sprite-sequence' as const,
              frames: prepared.frameDurationsMs.map((durationMs) => ({
                assetId: `prepared-video-${prepared.contentHash.slice(0, 16)}-stream`,
                durationMs,
              })),
            };
          }),
        },
      ];
    },
  );
  const data: RoomPreviewDocument = {
    schema: 'noveltea.room-preview',
    environment: {
      profile: { name: profile.name, nativeResolution: profile.nativeResolution },
      project: {
        referenceResolution: project.settings.display.referenceResolution,
        worldRasterPolicy: project.settings.display.worldRasterPolicy,
        barColor: project.settings.display.barColor,
        accessibility: project.settings.accessibility,
      },
    },
    room: {
      roomId,
      recordLabel: sourceRecord.label,
      displayName: focusedStructuredString(
        project,
        `/rooms/${roomId}/data/displayName`,
        room.displayName,
      ),
      visit: { visitIndex: 1, sourceRoomId: null, entryExitId: null },
    },
    luaAdmission: admission as RoomPreviewDocument['luaAdmission'],
    queryState: state as RoomPreviewDocument['queryState'],
    shaderMaterials: { schema: 'noveltea.shader-materials', shaders: {}, materials: {} },
    cursors: {
      defaultCursor:
        project.settings.cursors.defaults.default.kind === 'system'
          ? project.settings.cursors.defaults.default.cursor
          : project.settings.cursors.defaults.default.kind === 'named'
            ? project.settings.cursors.defaults.default.id
            : 'none',
      pointerCursor:
        project.settings.cursors.defaults.pointer.kind === 'system'
          ? project.settings.cursors.defaults.pointer.cursor
          : project.settings.cursors.defaults.pointer.kind === 'named'
            ? project.settings.cursors.defaults.pointer.id
            : 'none',
      hotspotCursor:
        project.settings.cursors.defaults.hotspot.kind === 'inherit'
          ? project.settings.cursors.defaults.pointer.kind === 'system'
            ? project.settings.cursors.defaults.pointer.cursor
            : project.settings.cursors.defaults.pointer.kind === 'named'
              ? project.settings.cursors.defaults.pointer.id
              : 'none'
          : project.settings.cursors.defaults.hotspot.kind === 'system'
            ? project.settings.cursors.defaults.hotspot.cursor
            : project.settings.cursors.defaults.hotspot.kind === 'named'
              ? project.settings.cursors.defaults.hotspot.id
              : 'none',
      named: project.settings.cursors.named.flatMap((cursor) => {
        const asset = parseAssetData(project.assets[cursor.image.$ref.id]?.data);
        if (asset?.kind !== 'image' || !asset.imageMetadata) return [];
        return [
          {
            id: cursor.id,
            logicalPath: `project:/${asset.source.path}`,
            width: asset.imageMetadata.width,
            height: asset.imageMetadata.height,
            hotspotX: cursor.hotspotX,
            hotspotY: cursor.hotspotY,
          },
        ];
      }),
    },
    world: {
      animations: focusedAnimations,
      presentationSpace: {
        size: { ...room.presentationSpace.size },
        bounds: room.presentationSpace.bounds ? { ...room.presentationSpace.bounds } : null,
        edgePolicy: room.presentationSpace.edgePolicy,
        view: {
          center: { ...room.presentationSpace.defaultView.center },
          zoom: room.presentationSpace.defaultView.zoom,
          rotationDegrees: room.presentationSpace.defaultView.rotationDegrees,
        },
      },
      anchors: room.anchors.map((anchor) => ({ id: anchor.id, bounds: { ...anchor.bounds } })),
      background: {
        assetId: room.background.asset?.$ref.id ?? null,
        materialId: room.background.materialApplication?.material.$ref.id ?? null,
        ...focusedMaterialApplication(room.background.materialApplication),
        fit: room.background.fit,
        color: room.background.color,
      },
      placements: room.placements.map((placement) => ({
        id: placement.id,
        bounds: placement.bounds,
        layoutOrder: placement.presentation.layout ? placement.presentation.layoutOrder : null,
        label: placement.presentation.label
          ? focusedText(
              project,
              placement.presentation.label,
              `/rooms/${roomId}/data/placements/@${placement.id}/presentation/label`,
            )
          : null,
        layoutId: placement.presentation.layout?.$ref.id ?? null,
      })),
      persistentCharacters,
      cast,
      interactables,
      props: room.props.map((item) => ({
        propId: item.id,
        condition: focusedCondition(item.condition),
        placementId: item.placementId,
        assetId: item.asset?.$ref.id ?? null,
        materialId: item.materialApplication?.material.$ref.id ?? null,
        ...focusedMaterialApplication(item.materialApplication),
        visible: item.visible,
        order: item.order,
      })),
      environments: room.environments.map((item) => ({
        environmentId: item.id,
        condition: focusedCondition(item.condition),
        visual: item.visual
          ? item.visual.kind === 'image'
            ? { kind: 'image' as const, assetId: item.visual.image.$ref.id }
            : {
                kind: 'animation' as const,
                animationId: item.visual.animation.$ref.id,
                motionId: item.visual.motionId,
                playback: item.visual.playback,
              }
          : null,
        materialId: item.materialApplication.material.$ref.id,
        ...focusedMaterialApplication(item.materialApplication),
        bounds: item.bounds,
        plane: item.plane,
        order: item.order,
        clock: item.clock,
        scrollPerSecond: item.scrollPerSecond,
        opacity: item.opacity,
        visible: item.visible,
      })),
      overlays: room.overlays.map((item) => ({
        overlayId: item.id,
        condition: focusedCondition(item.condition),
        layoutId: item.layout.$ref.id,
        visible: item.visible,
        order: item.order,
      })),
      hotspots,
    },
    layouts,
    ui: {
      description: focusedText(project, room.description, `/rooms/${roomId}/data/description`),
      exits: room.exits.map((item) => ({
        exitId: item.id,
        label: focusedStructuredString(
          project,
          `/rooms/${roomId}/data/exits/@${item.id}/label`,
          item.label,
        ),
        direction: item.direction,
        targetRoomId: item.target.$ref.id,
        condition: focusedCondition(item.condition),
      })),
    },
    composition: compositionHook
      ? (() => {
          const moduleId = compositionHook.moduleId;
          const source = parseScriptModuleData(project.scripts[moduleId]?.data)?.source;
          if (!source) {
            diagnostics.push(
              diagnostic(
                `/scripts/${moduleId}`,
                `Composition Script Module '${moduleId}' is invalid.`,
              ),
            );
            return null;
          }
          if (source.kind === 'inline-lua')
            return {
              moduleId,
              exportName: compositionHook.exportName,
              source: { kind: 'inline' as const, text: source.source },
            };
          return {
            moduleId,
            exportName: compositionHook.exportName,
            source: { kind: 'project-file' as const, logicalPath: `project:/${source.path}` },
          };
        })()
      : null,
  };

  const visual = collectVisualIds(data);
  for (const artifact of relevantSourceAnalysis)
    for (const assetId of artifact.sourceAssetIds) visual.assets.add(assetId);
  const layoutIds = layoutResourceIds(project, layouts);
  for (const id of layoutIds.assets) visual.assets.add(id);
  for (const id of layoutIds.materials) visual.materials.add(id);
  const materialClosure = completeMaterialClosure(project, visual.materials);
  for (const id of materialClosure.assetIds) visual.assets.add(id);
  for (const cursor of project.settings.cursors.named) visual.assets.add(cursor.image.$ref.id);
  const materialSourceProject = await buildShaderMaterialProject(project, [], {
    materialIds: visual.materials,
  });
  let materialCompileOutputs: ShaderCompileOutput[] = [];
  if (Object.keys(materialSourceProject.compilation.programs).length > 0) {
    const response = parseShaderCompileResponse(
      await window.noveltea.compileShaders(projectSessionId, materialSourceProject.compilation, {
        shaderVariants: [activeShaderVariant],
      }),
    );
    if (!response.success)
      throw new Error(response.error ?? 'Focused Room Material shader compilation failed.');
    materialCompileOutputs = response.outputs;
  }
  const materialProject = await buildShaderMaterialProject(project, materialCompileOutputs, {
    materialIds: visual.materials,
  });
  diagnostics.push(
    ...materialProject.diagnostics.map((item) => ({
      severity: item.severity === 'info' ? ('warning' as const) : item.severity,
      path: item.path,
      message: item.message,
      code: 'focused-room.material',
    })),
  );
  data.shaderMaterials = materialProject.project;
  const resources = await resourceManifest(
    project,
    projectSessionId,
    visual.assets,
    new Set(
      interactables.flatMap((interactable) => {
        const instance = project.interactableInstances[interactable.interactableId];
        const source = instance
          ? parseInteractableData(
              recordForOwner(project, 'interactable', instance.definition.$ref.id)?.data,
            )
          : null;
        if (source?.presentation.hotspots.kind !== 'visual-alpha') return [];
        if (interactable.visual?.kind === 'image') return [interactable.visual.assetId];
        if (interactable.visual?.kind !== 'animation') return [];
        const selection = interactable.visual;
        const animation = data.world.animations.find(
          (animation) => animation.id === selection.animationId,
        );
        return (
          animation?.motions
            .find((motion) => motion.id === (selection.motionId ?? animation.defaultMotionId))
            ?.frames.map((frame) => frame.assetId) ?? []
        );
      }),
    ),
    layoutIds.scripts,
    activeShaderVariant,
    diagnostics,
  );
  resources.push(...preparedVideoResources);
  resources.push(
    ...materialCompileOutputs
      .filter((output) => output.variant === activeShaderVariant)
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
      })),
  );
  resources.sort((left, right) => left.resourceId.localeCompare(right.resourceId));
  return {
    data: roomPreviewDocumentSchema.parse(data),
    resources,
    diagnostics,
    ...(room.stages !== undefined
      ? {
          stageMounts: room.stages.map((mount) => ({
            slotId: mount.slotId,
            stageId: mount.stage.$ref.id,
          })),
        }
      : {}),
  };
}
