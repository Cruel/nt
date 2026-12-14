import { parseAssetData } from './project-schema/authoring-assets';
import {
  resolveArchetypeConfiguration,
  resolveGameplayInstanceRecord,
} from './project-schema/authoring-archetypes';
import { parseCharacterData, type Model3dProfileData } from './project-schema/authoring-characters';
import {
  lowerLayoutContractForWire,
  lowerLayoutStateShapeForWire,
} from './layout-contract-lowering';
import type {
  CompiledProjectWire,
  CompiledText,
  StageNodeWire,
} from './project-schema/compiled-project';
import {
  normalizeInlineStage,
  roomStageIdentity,
  roomStageSlotId,
  type StageData,
  type StageNodeData,
} from './project-schema/authoring-spatial';
import type { MotionTrackData } from './project-schema/authoring-motion-tracks';
import {
  COMPILED_PROJECT_SCHEMA,
  COMPILED_PROJECT_FORMAT_VERSION,
} from './project-schema/compiled-project';
import type { TextContent } from './project-schema/authoring-flow';
import {
  compileLocalization,
  compileMessageText,
  packageMessageIdForNamedKey,
  packageMessageIds,
} from './authoring-message-lowering';
import { lowerRmlLocalization } from './authoring-rml-localization-lowering';
import { compileCondition } from './authoring-condition-lowering';
import type {
  FeatureData,
  InteractionSubjectData,
  InteractableHotspotTarget,
  RoomHotspotTarget,
} from './project-schema/authoring-features';
import {
  systemLayoutRoleValues,
  parseLayoutData,
  resolveLayoutScalePolicy,
  type LayoutLuaSourceData,
  type LayoutSourceData,
} from './project-schema/authoring-layouts';
import { parseMapData } from './project-schema/authoring-maps';
import { resolveMaterialData } from './project-schema/authoring-materials';
import {
  parseInteractableData,
  type InteractableInstanceData,
  type InteractableData,
} from './project-schema/authoring-interactables';
import {
  effectiveInteractableDefinitionProperties,
  effectiveInteractableInstanceProperties,
} from './project-schema/authoring-interactable-properties';
import type { InventoryReferenceData } from './project-schema/authoring-inventories';
import { PROJECT_INVENTORY_ID } from './project-schema/authoring-inventories';
import type { AuthoringProject, AuthoringRecordBase } from './project-schema/authoring-project';
import type { AuthoredPropertyValue } from './project-schema/authoring-properties';
import type {
  MaterialApplication,
  MaterialApplicationParameterOverride,
} from './project-schema/authoring-material-applications';
import { normalizedShaderColorValue } from './project-schema/authoring-shaders';
import {
  compileRoomNavigationTransition,
  parseRoomData,
  type RoomData,
} from './project-schema/authoring-rooms';
import { parseSceneData } from './project-schema/authoring-scenes';
import { parseDialogueData } from './project-schema/authoring-dialogues';
import { parseInteractionData } from './project-schema/authoring-interactions';
import { parseScriptModuleData } from './project-schema/authoring-script-modules';
import { parseVariableData } from './project-schema/authoring-variables';
import { parseVerbData, type SubjectSelector } from './project-schema/authoring-verbs';

type WireDefinitions = CompiledProjectWire['definitions'];
type WireResources = CompiledProjectWire['resources'];

export type SharedCharacterDefinition = WireDefinitions['characters'][number];
export type SharedRoomDefinition = Omit<WireDefinitions['rooms'][number], 'lifecycle'> & {
  lifecycle: Omit<WireDefinitions['rooms'][number]['lifecycle'], 'hooks'>;
};
export type SharedInteractableDefinition = WireDefinitions['interactables'][number];
type CompiledMaterialApplicationParameter = NonNullable<
  SharedInteractableDefinition['presentation']['materialParameters']
>[number];
type CompiledMaterialApplicationTexture = NonNullable<
  SharedInteractableDefinition['presentation']['materialTextures']
>[number];
export type SharedVerbDefinition = Omit<
  WireDefinitions['verbs'][number],
  'availability' | 'defaultProgram'
>;
export type SharedInteractionDefinition = Omit<WireDefinitions['interactions'][number], 'rules'>;
export type SharedSceneDefinition = Omit<WireDefinitions['scenes'][number], 'program' | 'terminal'>;
export type SharedDialogueDefinition = Omit<
  WireDefinitions['dialogues'][number],
  'program' | 'completion'
>;
export type SharedMapDefinition = WireDefinitions['maps'][number];

/**
 * Deterministic, non-publishable intermediate. Specialized programs and
 * terminal controls extend it before the strict wire validator is allowed to see
 * the current compiled-project wire shape.
 */
export interface CompiledProjectSharedDraft {
  schema: typeof COMPILED_PROJECT_SCHEMA;
  schemaVersion: typeof COMPILED_PROJECT_FORMAT_VERSION;
  project: CompiledProjectWire['project'];
  settings: CompiledProjectWire['settings'];
  typography?: CompiledProjectWire['typography'];
  profiles?: CompiledProjectWire['profiles'];
  unlocks?: CompiledProjectWire['unlocks'];
  profileProperties?: CompiledProjectWire['profileProperties'];
  inputActions?: CompiledProjectWire['inputActions'];
  bootstrapModule: CompiledProjectWire['bootstrapModule'];
  entrypoint: CompiledProjectWire['entrypoint'];
  properties: CompiledProjectWire['properties'];
  traits: CompiledProjectWire['traits'];
  archetypes: CompiledProjectWire['archetypes'];
  inventories: CompiledProjectWire['inventories'];
  interactableInstances: CompiledProjectWire['interactableInstances'];
  localization: CompiledProjectWire['localization'];
  resources: WireResources;
  saveContract: CompiledProjectWire['saveContract'];
  definitions: {
    characters: SharedCharacterDefinition[];
    rooms: SharedRoomDefinition[];
    interactables: SharedInteractableDefinition[];
    verbs: SharedVerbDefinition[];
    interactions: SharedInteractionDefinition[];
    scenes: SharedSceneDefinition[];
    dialogues: SharedDialogueDefinition[];
    maps: SharedMapDefinition[];
  };
}

export interface SharedLoweringDiagnostic {
  code: string;
  path: string;
  message: string;
}

export interface SharedLoweringResult {
  diagnostics: SharedLoweringDiagnostic[];
  draft?: CompiledProjectSharedDraft;
}

function sortedEntries<T>(records: Record<string, T>): Array<[string, T]> {
  return Object.entries(records).sort(([left], [right]) =>
    left < right ? -1 : left > right ? 1 : 0,
  );
}

function assetRef(ref: { $ref: { id: string } } | null | undefined) {
  return ref ? { kind: 'asset' as const, id: ref.$ref.id } : null;
}

function compileVisual(visual: import('./project-schema/authoring-animations').Visual | null) {
  if (!visual) return null;
  return visual.kind === 'image'
    ? { kind: 'image' as const, image: { kind: 'asset' as const, id: visual.image.$ref.id } }
    : {
        kind: 'animation' as const,
        animation: { kind: 'animation' as const, id: visual.animation.$ref.id },
        motionId: visual.motionId,
        playback: visual.playback,
      };
}

function compileHighlight(
  highlight:
    | { kind: 'default' | 'none' }
    | { kind: 'material'; materialApplication: MaterialApplication },
) {
  if (highlight.kind === 'material')
    return {
      kind: 'material' as const,
      ...compileMaterialApplicationFields(highlight.materialApplication),
    };
  return { kind: highlight.kind };
}

export function compileInteractionSubject(subject: InteractionSubjectData) {
  if (subject.kind === 'character')
    return { kind: 'character' as const, character: characterRef(subject.character)! };
  if (subject.kind === 'interactable')
    return {
      kind: 'interactable' as const,
      interactable: { kind: 'interactable' as const, id: subject.interactable.$ref.id },
    };
  return {
    kind: 'feature' as const,
    feature:
      subject.feature.ownerKind === 'room'
        ? {
            ownerKind: 'room' as const,
            room: roomRef(subject.feature.room.$ref.id),
            featureId: subject.feature.featureId,
          }
        : {
            ownerKind: 'interactable' as const,
            interactable: {
              kind: 'interactable' as const,
              id: subject.feature.interactable.$ref.id,
            },
            featureId: subject.feature.featureId,
          },
  };
}

export function compileSubjectSelector(selector: SubjectSelector) {
  if (selector.kind === 'any-subject') return { kind: 'any-subject' as const };
  if (selector.kind === 'family') return { kind: 'family' as const, family: selector.family };
  if (selector.kind === 'trait')
    return {
      kind: 'trait' as const,
      trait: { kind: 'trait' as const, id: selector.trait.$ref.id },
    };
  if (selector.kind === 'interactable-definition')
    return {
      kind: 'interactable-definition' as const,
      interactableDefinition: {
        kind: 'interactable-definition' as const,
        id: selector.interactableDefinition.$ref.id,
      },
    };
  if (selector.kind === 'interactable-feature')
    return {
      kind: 'interactable-feature' as const,
      interactableDefinition: {
        kind: 'interactable-definition' as const,
        id: selector.interactableDefinition.$ref.id,
      },
      featureId: selector.featureId,
    };
  if (selector.kind === 'qualified-pattern')
    return {
      kind: 'qualified-pattern' as const,
      family: selector.family,
      pattern: selector.pattern,
    };
  return { kind: 'exact' as const, subject: compileInteractionSubject(selector.subject) };
}

function compileReachability(rules: NonNullable<RoomData['reachability']>) {
  return rules.map((rule) => {
    const match =
      'subject' in rule.match
        ? { subject: compileInteractionSubject(rule.match.subject) }
        : 'room' in rule.match
          ? { room: { kind: 'room' as const, id: rule.match.room.$ref.id } }
          : { slotGroup: rule.match.slotGroup };
    if ('verbs' in rule)
      return {
        match,
        mode: rule.mode,
        verbs: rule.verbs.map((verb) => ({ kind: 'verb' as const, id: verb.$ref.id })),
      };
    if ('approachExit' in rule) return { match, mode: rule.mode, approachExit: rule.approachExit };
    return { match, mode: rule.mode };
  });
}

function compileRoomHotspotTarget(target: RoomHotspotTarget) {
  if (target.kind === 'none') return { ...target };
  if (target.kind === 'owner-feature') return { ...target };
  if (target.kind === 'exit') return { ...target };
  return { kind: 'subject' as const, subject: compileInteractionSubject(target.subject) };
}

function compileInteractableHotspotTarget(target: InteractableHotspotTarget) {
  if (target.kind === 'none' || target.kind === 'owner' || target.kind === 'owner-feature')
    return { ...target };
  return { kind: 'subject' as const, subject: compileInteractionSubject(target.subject) };
}

function compileInteractableInputRegions(
  regions: NonNullable<InteractableData['presentation']['inputRegions']>,
) {
  return regions.map(({ alphaMask, condition, highlight, target, shape, cursor, ...region }) => ({
    ...region,
    condition: compileCondition(condition),
    highlight: compileHighlight(highlight),
    target: compileInteractableHotspotTarget(target),
    shape: shape.kind === 'rect' ? { ...shape, motionTracks: shape.motionTracks ?? [] } : shape,
    cursor: cursor ?? null,
    ...(alphaMask ? { alphaMask: assetRef(alphaMask)! } : {}),
  }));
}

function compileInteractableMesh(mesh: NonNullable<InteractableData['presentation']['mesh']>) {
  const { texture, ...fields } = mesh;
  return { ...fields, ...(texture ? { texture: assetRef(texture)! } : {}) };
}

function materialRef(ref: { $ref: { id: string } } | null | undefined) {
  return ref ? { kind: 'material' as const, id: ref.$ref.id } : null;
}

function compileMaterialApplicationValue(
  override: MaterialApplicationParameterOverride,
): Extract<CompiledMaterialApplicationParameter['source'], { kind: 'literal' }>['value'] {
  if (override.source.kind !== 'literal' || override.source.value === null)
    throw new Error('Validated Material Application literal cannot lower a null value.');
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
      return { type: 'color', value: normalizedShaderColorValue(value) };
    case 'int':
      return { type: 'int', value: value as number };
    case 'bool':
      return { type: 'bool', value: value as boolean };
  }
}

function compileMaterialApplicationOverrides(
  parametersByName: MaterialApplication['parameters'],
  texturesByName: MaterialApplication['textures'],
) {
  const parameters: CompiledMaterialApplicationParameter[] = Object.entries(parametersByName)
    .sort(([left], [right]) => left.localeCompare(right))
    .map(([name, override]) => ({
      name,
      type: override.type,
      source:
        override.source.kind === 'literal'
          ? { kind: 'literal' as const, value: compileMaterialApplicationValue(override) }
          : override.source.kind === 'property'
            ? { kind: 'property' as const, property: override.source.property }
            : { kind: 'standard-facet' as const, facet: override.source.facet },
    }));
  const textures: CompiledMaterialApplicationTexture[] = Object.entries(texturesByName)
    .sort(([left], [right]) => left.localeCompare(right))
    .map(([name, override]) => ({ name, source: assetRef(override.source)! }));
  return {
    ...(parameters.length > 0 ? { materialParameters: parameters } : {}),
    ...(textures.length > 0 ? { materialTextures: textures } : {}),
  };
}

function compileMaterialApplicationFields(application: MaterialApplication) {
  return {
    material: materialRef(application.material)!,
    ...compileMaterialApplicationOverrides(application.parameters, application.textures),
  };
}

function compileTypography(project: AuthoringProject): CompiledProjectWire['typography'] {
  const typography = project.typography;
  if (!typography) return undefined;
  return {
    ...typography,
    fontFamilies: Object.fromEntries(
      Object.entries(typography.fontFamilies).map(([id, family]) => [
        id,
        {
          regular: assetRef(family.regular)!,
          ...(family.bold ? { bold: assetRef(family.bold)! } : {}),
          ...(family.italic ? { italic: assetRef(family.italic)! } : {}),
          ...(family.boldItalic ? { boldItalic: assetRef(family.boldItalic)! } : {}),
          syntheticStyles: family.syntheticStyles,
        },
      ]),
    ),
    styles: Object.fromEntries(
      Object.entries(typography.styles).map(([id, { material, ...style }]) => {
        if (!material) return [id, style];
        const application = compileMaterialApplicationFields(material);
        return [
          id,
          {
            ...style,
            material: {
              material: application.material,
              parameters: application.materialParameters ?? [],
              textures: application.materialTextures ?? [],
            },
          },
        ];
      }),
    ),
  };
}

type AuthoredCompositionValue = NonNullable<StageNodeData['inputs']>[string];
type CompiledCompositionValue = NonNullable<StageNodeWire['inputs']>[string];
export function lowerCompositionValue(value: AuthoredCompositionValue): CompiledCompositionValue {
  if (typeof value !== 'object' || Array.isArray(value)) return value;
  if ('kind' in value) return value;
  const { collection, id } = value.$ref;
  switch (collection) {
    case 'assets':
      return { kind: 'asset', id };
    case 'animations':
      return { kind: 'animation', id };
    case 'materials':
      return { kind: 'material', id };
    case 'motion-tracks':
      return { kind: 'motion-track', id };
  }
}
function visitRoomStacks(
  project: AuthoringProject,
  visit: (id: string, data: ReturnType<typeof parseRoomData>, archetype: boolean) => void,
) {
  for (const [id, record] of sortedEntries(project.rooms))
    visit(id, parseRoomData(resolveGameplayInstanceRecord(project, 'room', record)?.data), false);
  for (const [id, record] of sortedEntries(project.archetypes)) {
    const configuration = resolveArchetypeConfiguration(project, id);
    if (record.data.instanceKind === 'room' && configuration)
      visit(id, parseRoomData(configuration.data), true);
  }
}

export function visitProjectModels(
  project: AuthoringProject,
  visit: (model: NonNullable<StageNodeData['model']>) => void,
) {
  const visitNodes = (nodes: readonly StageNodeData[]) => {
    for (const { model, children } of nodes) {
      if (model) visit(model);
      if (children) visitNodes(children);
    }
  };
  for (const { data } of Object.values(project.stages ?? {})) visitNodes(data.nodes);
  for (const { data } of Object.values(project.compositions ?? {})) visitNodes(data.nodes);
  visitRoomStacks(project, (_, room) => {
    for (const mount of room?.stages ?? []) if ('inline' in mount) visitNodes(mount.inline.nodes);
  });
}

export type ModelLowerer = (
  model: NonNullable<StageNodeData['model']>,
) => NonNullable<StageNodeWire['model']>;
export function lowerSpatialAuthoringProject(
  project: AuthoringProject,
  lowerModel?: ModelLowerer,
): Pick<
  CompiledProjectWire,
  | 'stages'
  | 'sessionStages'
  | 'compositions'
  | 'roomStageMounts'
  | 'roomDropSurfaces'
  | 'roomArchetypeStageMounts'
  | 'roomArchetypeDropSurfaces'
  | 'motionTracks'
> {
  type AuthoredSignal = NonNullable<NonNullable<StageNodeData['inputRegion']>['signal']>;
  const lowerSignal = (signal: AuthoredSignal) => ({
    name: signal.name,
    payload: Object.fromEntries(
      Object.entries(signal.payload).map(([name, source]) => [
        name,
        'literal' in source ? { literal: lowerCompositionValue(source.literal) } : source,
      ]),
    ),
  });
  const lowerTrack = <T extends Omit<MotionTrackData, 'kind'>>(track: T) => {
    const { markers, ...rest } = track;
    return {
      ...rest,
      ...(markers
        ? {
            markers: markers.map(({ signal, ...marker }) => ({
              ...marker,
              ...(signal
                ? { signal: typeof signal === 'string' ? signal : lowerSignal(signal) }
                : {}),
            })),
          }
        : {}),
    };
  };
  const lowerApplication = (application: MaterialApplication, node: StageNodeData) => {
    const parameters = { ...application.parameters };
    const drivers = (node.reactiveDrivers ?? []).filter(
      (driver) => driver.property === 'materialParameter',
    );
    if (drivers.length) {
      const material = resolveMaterialData(project, application.material.$ref.id).data;
      for (const driver of drivers) {
        const parameter = material?.parameters[driver.parameter];
        if (!parameters[driver.parameter] && parameter?.type === 'float' && !parameter.binding)
          parameters[driver.parameter] = {
            type: 'float',
            source: {
              kind: 'literal',
              value: typeof parameter.value === 'number' ? parameter.value : 0,
            },
          };
      }
    }
    const fields = compileMaterialApplicationFields({ ...application, parameters });
    return {
      material: fields.material,
      parameters: fields.materialParameters ?? [],
      textures: fields.materialTextures ?? [],
    };
  };
  const lowerRegion = <T extends NonNullable<StageNodeData['inputRegion']>>(region: T) => {
    const { alphaMask, target, signal, highlight, ...geometry } = region;
    return {
      ...geometry,
      ...(alphaMask ? { alphaMask: assetRef(alphaMask)! } : {}),
      ...(target ? { target: { ...target, room: roomRef(target.room.$ref.id) } } : {}),
      ...(signal ? { signal: lowerSignal(signal) } : {}),
      ...(highlight ? { highlight: compileHighlight(highlight) } : {}),
    };
  };
  // Resolve structured messages by authored owner path, not object identity:
  // Room normalization and archetype resolution can recreate node objects.
  const escapePointer = (value: string) => value.replaceAll('~', '~0').replaceAll('/', '~1');
  const lowerNode = (node: StageNodeData, path: string): StageNodeWire => {
    const {
      visual,
      materialApplication,
      flattenMaterialApplication,
      mesh,
      model,
      inputRegion,
      inputRegions,
      layoutSurface,
      canvasLayout,
      dropSurface,
      text,
      composition,
      inputs,
      motion,
      controller,
      children,
      ...common
    } = node;
    if (model && !lowerModel)
      throw new Error('Model attachments require the native physical compiler.');
    return {
      ...common,
      ...(model && lowerModel
        ? {
            model: {
              ...lowerModel(model),
              ...(model.castShadows !== undefined ? { castShadows: model.castShadows } : {}),
              ...(model.receiveShadows !== undefined
                ? { receiveShadows: model.receiveShadows }
                : {}),
            },
          }
        : {}),
      ...(controller
        ? {
            controller: (() => {
              const { script, dependencies, ...settings } = controller;
              const lower = <K extends string>(
                kind: K,
                refs: { $ref: { id: string } }[] | undefined,
              ) => refs?.map((ref) => ({ kind, id: ref.$ref.id }));
              return {
                ...settings,
                script: { kind: 'script' as const, id: script.$ref.id },
                ...(dependencies
                  ? {
                      dependencies: {
                        assets: lower('asset', dependencies.assets),
                        models: lower('asset', dependencies.models),
                        materials: lower('material', dependencies.materials),
                        animations: lower('animation', dependencies.animations),
                        textStyles: dependencies.textStyles,
                        compositions: lower('composition', dependencies.compositions),
                        audio: lower('asset', dependencies.audio),
                        stages: lower('stage', dependencies.stages),
                      },
                    }
                  : {}),
              };
            })(),
          }
        : {}),
      ...(canvasLayout
        ? {
            canvasLayout: {
              layout: { kind: 'layout' as const, id: canvasLayout.layout.$ref.id },
              mode: canvasLayout.mode,
              ...(canvasLayout.order !== undefined ? { order: canvasLayout.order } : {}),
              ...(canvasLayout.condition
                ? { condition: compileCondition(canvasLayout.condition) }
                : {}),
            },
          }
        : {}),
      ...(text
        ? {
            text: {
              ...text,
              content: (() => {
                const content = compileMessageText(project, text.content, `${path}/text/content`);
                if (content.source.kind === 'lua-expression')
                  throw new Error('Stage Text cannot execute Lua.');
                return { markup: content.markup, source: content.source };
              })(),
            },
          }
        : {}),
      ...(visual ? { visual: compileVisual(visual)! } : {}),
      ...(materialApplication
        ? { materialApplication: lowerApplication(materialApplication, node) }
        : {}),
      ...(flattenMaterialApplication
        ? { flattenMaterialApplication: lowerApplication(flattenMaterialApplication, node) }
        : {}),
      ...(composition ? { composition: { kind: 'composition', id: composition.$ref.id } } : {}),
      ...(motion
        ? { motion: { ...motion, track: { kind: 'motion-track', id: motion.track.$ref.id } } }
        : {}),
      ...(inputs
        ? {
            inputs: Object.fromEntries(
              Object.entries(inputs).map(([name, value]) => [name, lowerCompositionValue(value)]),
            ),
          }
        : {}),
      ...(mesh
        ? {
            mesh: (() => {
              const { texture, materialApplication, ...geometry } = mesh;
              return {
                ...geometry,
                ...(texture ? { texture: assetRef(texture)! } : {}),
                ...(materialApplication
                  ? { materialApplication: lowerApplication(materialApplication, node) }
                  : {}),
              };
            })(),
          }
        : {}),
      ...(inputRegion ? { inputRegion: lowerRegion(inputRegion) } : {}),
      ...(inputRegions ? { inputRegions: inputRegions.map(lowerRegion) } : {}),
      ...(dropSurface
        ? {
            dropSurface: (() => {
              if (dropSurface.kind === 'world-slots') return dropSurface;
              if (dropSurface.kind === 'world-plane') {
                const { mask, ...geometry } = dropSurface;
                return { ...geometry, ...(mask ? { mask: assetRef(mask)! } : {}) };
              }
              const { mask, depthMask, ...geometry } = dropSurface;
              return {
                ...geometry,
                ...(mask ? { mask: assetRef(mask)! } : {}),
                ...(depthMask
                  ? { depthMask: { ...depthMask, image: assetRef(depthMask.image)! } }
                  : {}),
              };
            })(),
          }
        : {}),
      ...(layoutSurface
        ? {
            layoutSurface: (() => {
              const { layout, materialApplication, ...geometry } = layoutSurface;
              return {
                ...geometry,
                layout: layoutRef(layout)!,
                ...(materialApplication
                  ? { materialApplication: lowerApplication(materialApplication, node) }
                  : {}),
              };
            })(),
          }
        : {}),
      ...(children
        ? {
            children: children.map((child) =>
              lowerNode(child, `${path}/children/@${escapePointer(child.id)}`),
            ),
          }
        : {}),
    };
  };
  const lowerStage = (id: string, data: StageData, base: string) => {
    const { kind: _kind, nodes, motionTracks, cast, ...rest } = data;
    return {
      id,
      ...rest,
      nodes: nodes.map((node) => lowerNode(node, `${base}/nodes/@${escapePointer(node.id)}`)),
      ...(cast
        ? {
            cast: cast.map((entry) => ({
              ...entry,
              character: { kind: 'character' as const, id: entry.character.$ref.id },
              condition: compileCondition(entry.condition),
            })),
          }
        : {}),
      ...(motionTracks?.length ? { motionTracks: motionTracks.map(lowerTrack) } : {}),
    };
  };
  const stages = sortedEntries(project.stages ?? {}).map(([id, { data }]) =>
    lowerStage(id, data, `/stages/${escapePointer(id)}/data`),
  );
  const compositions = sortedEntries(project.compositions ?? {}).map(([id, { data }]) => ({
    id,
    nodes: data.nodes.map((node) =>
      lowerNode(node, `/compositions/${escapePointer(id)}/data/nodes/@${escapePointer(node.id)}`),
    ),
    ...(data.motionTracks?.length ? { motionTracks: data.motionTracks.map(lowerTrack) } : {}),
    ...(data.inputs && Object.keys(data.inputs).length
      ? {
          inputs: Object.fromEntries(
            Object.entries(data.inputs).map(([name, input]) => [
              name,
              { ...input, default: lowerCompositionValue(input.default) },
            ]),
          ),
        }
      : {}),
    ...(data.signals && Object.keys(data.signals).length ? { signals: data.signals } : {}),
  }));
  const motionTracks = sortedEntries(project['motion-tracks'] ?? {}).map(([id, { data }]) => {
    const { kind: _kind, ...track } = data;
    return { id, ...lowerTrack(track) };
  });
  const roomStageMounts: NonNullable<CompiledProjectWire['roomStageMounts']> = {};
  const roomDropSurfaces: NonNullable<CompiledProjectWire['roomDropSurfaces']> = {};
  const roomArchetypeStageMounts: NonNullable<CompiledProjectWire['roomArchetypeStageMounts']> = {};
  const roomArchetypeDropSurfaces: NonNullable<CompiledProjectWire['roomArchetypeDropSurfaces']> =
    {};
  const lowerRoomStack = (
    id: string,
    data: ReturnType<typeof parseRoomData>,
    archetype: boolean,
  ) => {
    const mounts = archetype ? roomArchetypeStageMounts : roomStageMounts;
    const drops = archetype ? roomArchetypeDropSurfaces : roomDropSurfaces;
    const base = archetype
      ? `/archetypes/${escapePointer(id)}/configuration`
      : `/rooms/${escapePointer(id)}/data`;
    if (data?.dropSurfaces !== undefined) drops[id] = data.dropSurfaces;
    if (data?.stages !== undefined)
      mounts[id] = data.stages.map((mount) => {
        const stageId =
          archetype && 'inline' in mount
            ? `archetype:${id}:${mount.inline.id}`
            : roomStageIdentity(id, mount);
        if ('inline' in mount)
          stages.push(
            lowerStage(
              stageId,
              normalizeInlineStage(mount.inline),
              `${base}/stages/@${escapePointer(mount.inline.id)}/inline`,
            ),
          );
        return {
          slotId: roomStageSlotId(mount),
          stage: { kind: 'stage' as const, id: stageId },
          ...(mount.camera !== undefined ? { camera: mount.camera } : {}),
          ...(mount.slotClaims !== undefined
            ? {
                slotClaims: mount.slotClaims.map(({ occupants, label, ...claim }) => ({
                  ...claim,
                  ...(label
                    ? {
                        label: compileMessageText(
                          project,
                          label,
                          `${base}/stages/@${escapePointer(roomStageSlotId(mount))}/slotClaims/@${escapePointer(claim.placementId)}/label`,
                        ),
                      }
                    : {}),
                  ...(occupants
                    ? {
                        occupants: occupants.map((occupant) => ({
                          ...occupant,
                          interactable: {
                            kind: 'interactable' as const,
                            id: occupant.interactable.$ref.id,
                          },
                          condition: compileCondition(occupant.condition),
                        })),
                      }
                    : {}),
                })),
              }
            : {}),
          ...(mount.signalBindings?.length ? { signalBindings: mount.signalBindings } : {}),
          ...(data.regionBindings?.some((binding) => binding.slotId === roomStageSlotId(mount))
            ? {
                regionBindings: data.regionBindings
                  .filter((binding) => binding.slotId === roomStageSlotId(mount))
                  .map(({ slotId: _slot, target, ...binding }) => ({
                    ...binding,
                    target: compileRoomHotspotTarget(target),
                  })),
              }
            : {}),
        };
      });
  };
  visitRoomStacks(project, lowerRoomStack);
  return {
    ...(project.sessionStages?.length
      ? {
          sessionStages: project.sessionStages.map(({ stage, ...mount }) => ({
            ...mount,
            stage: { kind: 'stage' as const, id: stage.$ref.id },
          })),
        }
      : {}),
    ...(stages.length ? { stages } : {}),
    ...(compositions.length ? { compositions } : {}),
    ...(motionTracks.length ? { motionTracks } : {}),
    ...(Object.keys(roomStageMounts).length ? { roomStageMounts } : {}),
    ...(Object.keys(roomDropSurfaces).length ? { roomDropSurfaces } : {}),
    ...(Object.keys(roomArchetypeStageMounts).length ? { roomArchetypeStageMounts } : {}),
    ...(Object.keys(roomArchetypeDropSurfaces).length ? { roomArchetypeDropSurfaces } : {}),
  };
}

function layoutRef(ref: { $ref: { id: string } } | null | undefined) {
  return ref ? { kind: 'layout' as const, id: ref.$ref.id } : null;
}

function characterRef(ref: { $ref: { id: string } } | null | undefined) {
  return ref ? { kind: 'character' as const, id: ref.$ref.id } : null;
}

function roomRef(id: string) {
  return { kind: 'room' as const, id };
}

function compilePropertyValue(project: AuthoringProject, value: AuthoredPropertyValue) {
  if (value && typeof value === 'object' && '$message' in value) {
    const id = packageMessageIdForNamedKey(project, value.$message);
    if (id === null)
      throw new Error(
        `Named Message '${value.$message}' could not be lowered as a Property value.`,
      );
    return { kind: 'message' as const, id };
  }
  return value;
}

function propertyAssignments(
  project: AuthoringProject,
  record: Partial<Pick<AuthoringRecordBase, 'localProperties'>>,
) {
  return (record.localProperties ?? []).map((property) => ({
    propertyId: property.id,
    value: compilePropertyValue(project, property.value),
  }));
}

function defaultPropertyAssignments(
  project: AuthoringProject,
  properties: readonly { id: string; defaultValue?: AuthoredPropertyValue }[],
) {
  return properties.flatMap((property) =>
    property.defaultValue === undefined
      ? []
      : [{ propertyId: property.id, value: compilePropertyValue(project, property.defaultValue) }],
  );
}

function definitionBase(id: string) {
  return { id };
}

function propertyBase(
  project: AuthoringProject,
  id: string,
  record: Pick<AuthoringRecordBase, 'traits'> &
    Partial<Pick<AuthoringRecordBase, 'localProperties'>>,
) {
  return {
    id,
    traits: [...(record.traits ?? [])].sort(),
    propertyAssignments: propertyAssignments(project, record),
  };
}

function compileInventories(inventories: readonly { id: string; label: string }[]) {
  return inventories.map((inventory) => ({ ...inventory }));
}

function usesPlayerInventoryOperand(value: unknown): boolean {
  if (Array.isArray(value)) return value.some(usesPlayerInventoryOperand);
  if (!value || typeof value !== 'object') return false;
  const object = value as Record<string, unknown>;
  if (object.kind === 'player-inventory') return true;
  return Object.values(object).some(usesPlayerInventoryOperand);
}

function usesProjectInventory(value: unknown): boolean {
  if (usesPlayerInventoryOperand(value)) return true;
  if (Array.isArray(value)) return value.some(usesProjectInventory);
  if (!value || typeof value !== 'object') return false;
  const object = value as Record<string, unknown>;
  if (
    object.inventoryId === PROJECT_INVENTORY_ID &&
    object.owner &&
    typeof object.owner === 'object' &&
    (object.owner as Record<string, unknown>).kind === 'project'
  )
    return true;
  return Object.values(object).some(usesProjectInventory);
}

function compileInventoryReference(inventory: InventoryReferenceData) {
  const owner = inventory.owner;
  const compiledOwner =
    owner.kind === 'project'
      ? { kind: 'project' as const }
      : owner.kind === 'character'
        ? {
            kind: 'character' as const,
            character: { kind: 'character' as const, id: owner.character.$ref.id },
          }
        : owner.kind === 'interactable'
          ? {
              kind: 'interactable' as const,
              interactable: { kind: 'interactable' as const, id: owner.interactable.$ref.id },
            }
          : owner.kind === 'room-feature'
            ? {
                kind: 'room-feature' as const,
                room: roomRef(owner.room.$ref.id),
                featureId: owner.featureId,
              }
            : {
                kind: 'interactable-feature' as const,
                interactable: {
                  kind: 'interactable' as const,
                  id: owner.interactable.$ref.id,
                },
                featureId: owner.featureId,
              };
  return {
    owner: compiledOwner,
    inventoryId: owner.kind === 'project' ? 'player' : inventory.inventoryId,
  };
}

function compileInteractableLocation(location: InteractableInstanceData['location']) {
  if (location.kind === 'unplaced') return { kind: 'unplaced' as const };
  if (location.kind === 'room')
    return { kind: 'room' as const, room: roomRef(location.room.$ref.id) };
  return {
    kind: 'inventory' as const,
    inventory: compileInventoryReference(location.inventory),
  };
}

function compileOwnerContract(
  project: AuthoringProject,
  property: {
    id: string;
    label?: string;
    description?: string;
    type: 'boolean' | 'integer' | 'number' | 'string' | 'enum' | 'message';
    nullable: boolean;
    enumValues?: string[];
    defaultValue?: AuthoredPropertyValue;
  },
  includeDefault: boolean,
) {
  return {
    id: property.id,
    label: property.label ?? property.id,
    description: property.description ?? '',
    type: property.type,
    nullable: property.nullable,
    enumValues: [...(property.enumValues ?? [])],
    ...(includeDefault && property.defaultValue !== undefined
      ? { defaultValue: compilePropertyValue(project, property.defaultValue) }
      : {}),
  };
}

function compileConcreteOwnerContracts(
  project: AuthoringProject,
  inherited: readonly import('./project-schema/authoring-properties').OwnerDefaultProperty[],
  local: readonly import('./project-schema/authoring-properties').OwnerLocalProperty[],
) {
  const inheritedById = new Map(inherited.map((property) => [property.id, property]));
  const localIds = new Set(local.map((property) => property.id));
  return [
    ...inherited
      .filter((property) => !localIds.has(property.id))
      .map((property) => compileOwnerContract(project, property, true)),
    ...local.map((property) => {
      const inheritedProperty = inheritedById.get(property.id);
      return compileOwnerContract(
        project,
        inheritedProperty ? { ...inheritedProperty, ...property } : property,
        inheritedProperty !== undefined,
      );
    }),
  ];
}

function compileFeature(
  project: AuthoringProject,
  feature: FeatureData,
  mode: 'value' | 'default',
) {
  return {
    ...propertyBase(project, feature.id, feature),
    properties:
      mode === 'value'
        ? feature.localProperties.map((property) => compileOwnerContract(project, property, false))
        : feature.defaultProperties.map((property) =>
            compileOwnerContract(project, property, true),
          ),
    label: feature.label,
    inventories: compileInventories(feature.inventories),
  };
}

function compileLayoutSource(source: LayoutSourceData) {
  if (source.sourceMode === 'asset' && source.sourceAsset) {
    return {
      kind: 'asset' as const,
      asset: { kind: 'asset' as const, id: source.sourceAsset.$ref.id },
    };
  }
  return { kind: 'inline' as const, text: source.sourceText };
}

function compileLayoutLuaSource(source: LayoutLuaSourceData) {
  return { kind: 'inline' as const, text: source.sourceText };
}

function compileRmlLayoutSource(
  project: AuthoringProject,
  layoutId: string,
  source: LayoutSourceData,
  diagnostics: SharedLoweringDiagnostic[],
) {
  const compiled = compileLayoutSource(source);
  if (compiled.kind !== 'inline') return compiled;
  const lowered = lowerRmlLocalization(
    project,
    layoutId,
    compiled.text,
    packageMessageIds(project),
  );
  diagnostics.push(...lowered.diagnostics);
  return { kind: 'inline' as const, text: lowered.text };
}

function compileEntrypoint(
  entrypoint: NonNullable<AuthoringProject['entrypoint']>,
): CompiledProjectWire['entrypoint'] {
  if (entrypoint.kind === 'room') return { kind: 'room', room: roomRef(entrypoint.id) };
  if (entrypoint.kind === 'scene')
    return { kind: 'scene', scene: { kind: 'scene', id: entrypoint.id } };
  return { kind: 'dialogue', dialogue: { kind: 'dialogue', id: entrypoint.id } };
}

export function lowerSharedAuthoringProject(project: AuthoringProject): SharedLoweringResult {
  const diagnostics: SharedLoweringDiagnostic[] = [];
  const compileText = (text: TextContent, semanticPath?: string): CompiledText =>
    compileMessageText(project, text, semanticPath);
  const compileStructuredString = (value: string, semanticPath: string): CompiledText =>
    compileText({ markup: 'plain', source: { kind: 'inline', text: value } }, semanticPath);
  if (!project.entrypoint) {
    diagnostics.push({
      code: 'COMPILER_ENTRYPOINT_REQUIRED',
      path: '/entrypoint',
      message: 'A Room, Scene, or Dialogue entrypoint is required for compiled gameplay.',
    });
    return { diagnostics };
  }

  const requireData = <T>(value: T | null, path: string): T | undefined => {
    if (value) return value;
    diagnostics.push({
      code: 'COMPILER_VALIDATED_DATA_MISSING',
      path,
      message: 'Validated project data could not be lowered.',
    });
    return undefined;
  };

  const assets: WireResources['assets'] = [];
  for (const [id, record] of sortedEntries(project.assets)) {
    const data = requireData(parseAssetData(record.data), `/assets/${id}/data`);
    if (data) {
      const localized = sortedEntries(project.localization.assets).flatMap(([locale, targets]) => {
        const target = targets[id];
        if (!target) return [];
        return [
          'useSource' in target
            ? { locale, state: 'source' as const }
            : { locale, state: 'variant' as const, asset: assetRef(target.asset)! },
        ];
      });
      const localizedFields = localized.length === 0 ? {} : { localized };
      if (data.kind === 'image') {
        if (!data.imageMetadata) {
          diagnostics.push({
            code: 'hotspot.compiled.image_metadata_missing',
            path: `/assets/${id}/data/imageMetadata`,
            message: `Image Asset '${id}' requires image metadata before compilation.`,
          });
          continue;
        }
        assets.push({
          id,
          kind: data.kind,
          path: data.source.path,
          aliases: [...data.aliases],
          sampling: data.sampling ?? 'linear',
          width: data.imageMetadata.width,
          height: data.imageMetadata.height,
          ...localizedFields,
        });
      } else if (data.kind === 'audio') {
        assets.push({
          id,
          kind: data.kind,
          path: data.source.path,
          aliases: [...data.aliases],
          ...(data.audioLoop ? { audioLoop: data.audioLoop } : {}),
          ...localizedFields,
        });
      } else {
        assets.push({
          id,
          kind: data.kind,
          path:
            data.kind === 'model' ? `assets/.prepared-models/${id}/model.ntpm` : data.source.path,
          aliases: [...data.aliases],
          ...localizedFields,
        });
      }
    }
  }

  const animations: WireResources['animations'] = sortedEntries(project.animations)
    .filter(([, record]) =>
      record.data.motions.every((motion) => motion.kind === 'video' || motion.frames.length > 0),
    )
    .map(([id, record]) => ({
      id,
      canvas: { ...record.data.canvas },
      defaultMotionId: record.data.defaultMotionId,
      motions: record.data.motions.map((motion) =>
        motion.kind === 'sprite-sequence'
          ? {
              id: motion.id,
              kind: motion.kind,
              markers: motion.markers.map((marker) => ({ ...marker })),
              frames: motion.frames.map((frame) => ({
                image: { kind: 'asset' as const, id: frame.image.$ref.id },
                durationMs: frame.durationMs,
              })),
            }
          : {
              id: motion.id,
              kind: motion.kind,
              markers: motion.markers.map((marker) => ({ ...marker })),
              video: { kind: 'asset' as const, id: motion.video.$ref.id },
              ...(motion.sourceRange ? { sourceRange: { ...motion.sourceRange } } : {}),
            },
      ),
    }));

  const layouts: WireResources['layouts'] = [];
  for (const [id, record] of sortedEntries(project.layouts)) {
    const data = requireData(parseLayoutData(record.data), `/layouts/${id}/data`);
    if (!data) continue;
    const contract = lowerLayoutContractForWire(data.contract);
    layouts.push({
      id,
      kind: data.layoutKind,
      target: data.target,
      scalePolicy: resolveLayoutScalePolicy(data.target, data.scalePolicy),
      ...(contract.inputs.length > 0 || contract.signals.length > 0 || contract.state !== null
        ? { contract }
        : {}),
      rml: compileRmlLayoutSource(project, id, data.rml, diagnostics),
      rcss: compileLayoutSource(data.rcss),
      lua: compileLayoutLuaSource(data.lua),
      script: { enabled: data.script.enabled, namespace: data.script.namespace ?? null },
      mount: {
        defaultParent: data.mount.defaultParent ?? null,
        scopedStyles: data.mount.scopedStyles,
      },
      dependencies: {
        images: data.dependencies.images.map((ref) => assetRef(ref)!),
        fonts: data.dependencies.fonts.map((ref) => assetRef(ref)!),
        stylesheets: data.dependencies.stylesheets.map((ref) => assetRef(ref)!),
        materials: data.dependencies.materials.map((application) =>
          compileMaterialApplicationFields(application),
        ),
        scripts: data.dependencies.scripts.map((path) => `project:/${path}`),
        data: (data.dependencies.data ?? []).map((ref) => assetRef(ref)!),
      },
    });
  }

  const scripts: WireResources['scripts'] = [];
  for (const [id, record] of sortedEntries(project.scripts)) {
    const data = requireData(parseScriptModuleData(record.data), `/scripts/${id}/data`);
    if (!data) continue;
    scripts.push({
      id,
      source:
        data.source.kind === 'inline-lua'
          ? { kind: 'inline-lua', source: data.source.source }
          : { kind: 'project-file', path: `project:/${data.source.path}` },
    });
  }

  const compileMaterialApplicationValue = (
    override: MaterialApplicationParameterOverride,
  ): Extract<CompiledMaterialApplicationParameter['source'], { kind: 'literal' }>['value'] => {
    if (override.source.kind !== 'literal' || override.source.value === null)
      throw new Error('Validated Material Application literal cannot lower a null value.');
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
        return { type: 'color', value: normalizedShaderColorValue(value) };
      case 'int':
        return { type: 'int', value: value as number };
      case 'bool':
        return { type: 'bool', value: value as boolean };
    }
  };
  const compileMaterialApplicationOverrides = (
    parametersByName: MaterialApplication['parameters'],
    texturesByName: MaterialApplication['textures'],
  ) => {
    const parameters: CompiledMaterialApplicationParameter[] = Object.entries(parametersByName)
      .sort(([left], [right]) => left.localeCompare(right))
      .map(([name, override]) => ({
        name,
        type: override.type,
        source:
          override.source.kind === 'literal'
            ? { kind: 'literal' as const, value: compileMaterialApplicationValue(override) }
            : override.source.kind === 'property'
              ? { kind: 'property' as const, property: override.source.property }
              : { kind: 'standard-facet' as const, facet: override.source.facet },
      }));
    const textures: CompiledMaterialApplicationTexture[] = Object.entries(texturesByName)
      .sort(([left], [right]) => left.localeCompare(right))
      .map(([name, override]) => ({ name, source: assetRef(override.source)! }));
    return {
      ...(parameters.length > 0 ? { materialParameters: parameters } : {}),
      ...(textures.length > 0 ? { materialTextures: textures } : {}),
    };
  };
  const compileMaterialApplication = (application: MaterialApplication | null) => ({
    material: application ? materialRef(application.material) : null,
    ...compileMaterialApplicationOverrides(
      application?.parameters ?? {},
      application?.textures ?? {},
    ),
  });

  const compileCharacterModelMaterials = (materials: Record<string, MaterialApplication>) =>
    Object.fromEntries(
      Object.entries(materials).map(([slot, application]) => {
        const overrides = compileMaterialApplicationOverrides(
          application.parameters,
          application.textures,
        );
        return [
          slot,
          {
            material: materialRef(application.material)!,
            parameters: overrides.materialParameters ?? [],
            textures: overrides.materialTextures ?? [],
          },
        ];
      }),
    );
  const compileCharacterModelProfile = (profile: Model3dProfileData) => {
    const {
      label: _label,
      asset,
      poses,
      materialOverrides,
      automaticAnimations,
      ...fields
    } = profile;
    return {
      ...fields,
      asset: assetRef(asset)!,
      poses: poses.map(({ label: _poseLabel, ...pose }) => pose),
      ...(materialOverrides
        ? { materialOverrides: compileCharacterModelMaterials(materialOverrides) }
        : {}),
      ...(automaticAnimations.blink || automaticAnimations.speaking ? { automaticAnimations } : {}),
    };
  };
  const compileCharacterModelOverride = <
    T extends { profileId: string; materialOverrides?: Record<string, MaterialApplication> },
  >(
    profile: T,
  ) => {
    const { materialOverrides, ...fields } = profile;
    return {
      ...fields,
      ...(materialOverrides
        ? { materialOverrides: compileCharacterModelMaterials(materialOverrides) }
        : {}),
    };
  };

  const characters: SharedCharacterDefinition[] = [];
  for (const [id, record] of sortedEntries(project.characters)) {
    const effectiveRecord = resolveGameplayInstanceRecord(project, 'character', record);
    const data = requireData(parseCharacterData(effectiveRecord?.data), `/characters/${id}/data`);
    if (!data || !effectiveRecord) continue;
    characters.push({
      ...propertyBase(project, id, effectiveRecord),
      properties: (() => {
        const inherited = record.archetype
          ? (resolveArchetypeConfiguration(project, record.archetype.$ref.id)?.defaultProperties ??
            [])
          : [];
        return compileConcreteOwnerContracts(project, inherited, record.localProperties ?? []);
      })(),
      displayName: compileStructuredString(data.displayName, `/characters/${id}/data/displayName`),
      dialogue: { ...data.dialogue },
      defaults: {
        profileId: data.defaults.profileId,
        expressionId: data.defaults.expressionId,
        appearanceId: data.defaults.appearanceId,
        ...(data.defaults.idleId ? { idleId: data.defaults.idleId } : {}),
      },
      profiles: data.profiles.map((profile) =>
        profile.kind === 'model-3d'
          ? compileCharacterModelProfile(profile)
          : {
              id: profile.id,
              layers: profile.layers.map((layer) => ({ id: layer.id, role: layer.role })),
              defaultPoseId: profile.defaultPoseId,
              poses: profile.poses.map((pose) => ({
                id: pose.id,
                layers: pose.layers.map((layer) => ({
                  layerId: layer.layerId,
                  visual: compileVisual(layer.visual),
                  ...compileMaterialApplication(layer.materialApplication),
                  offset: { ...layer.offset },
                  scale: layer.scale,
                  anchor: { ...layer.anchor },
                  visible: layer.visible,
                })),
              })),
              ...(profile.animationClips.length > 0
                ? {
                    animationClips: profile.animationClips.map((clip) => ({
                      id: clip.id,
                      clock: clip.clock,
                      frames: clip.frames.map((frame) => ({
                        durationMs: frame.durationMs,
                        layers: frame.layers.map((layer) => ({
                          layerId: layer.layerId,
                          ...(layer.visual !== undefined
                            ? { visual: compileVisual(layer.visual) }
                            : {}),
                          ...(layer.materialApplication !== undefined
                            ? compileMaterialApplication(layer.materialApplication)
                            : {}),
                          ...(layer.offset !== undefined ? { offset: { ...layer.offset } } : {}),
                          ...(layer.scale !== undefined ? { scale: layer.scale } : {}),
                          ...(layer.anchor !== undefined ? { anchor: { ...layer.anchor } } : {}),
                          ...(layer.visible !== undefined ? { visible: layer.visible } : {}),
                        })),
                      })),
                    })),
                  }
                : {}),
              ...(profile.automaticAnimations.blink || profile.automaticAnimations.speaking
                ? {
                    automaticAnimations: {
                      blink: profile.automaticAnimations.blink
                        ? { ...profile.automaticAnimations.blink }
                        : null,
                      speaking: profile.automaticAnimations.speaking
                        ? { ...profile.automaticAnimations.speaking }
                        : null,
                    },
                  }
                : {}),
            },
      ),
      expressions: data.expressions.map((expression) => ({
        id: expression.id,
        profiles: expression.profiles.map((profile) =>
          'layers' in profile
            ? {
                profileId: profile.profileId,
                layers: profile.layers.map((layer) => ({
                  layerId: layer.layerId,
                  ...(layer.visual !== undefined ? { visual: compileVisual(layer.visual) } : {}),
                  ...(layer.materialApplication !== undefined
                    ? compileMaterialApplication(layer.materialApplication)
                    : {}),
                  ...(layer.visible !== undefined ? { visible: layer.visible } : {}),
                })),
              }
            : compileCharacterModelOverride(profile),
        ),
      })),
      appearances: data.appearances.map((appearance) => ({
        id: appearance.id,
        profiles: appearance.profiles.map((profile) =>
          'layers' in profile
            ? {
                profileId: profile.profileId,
                layers: profile.layers.map((layer) => ({
                  layerId: layer.layerId,
                  ...(layer.visual !== undefined ? { visual: compileVisual(layer.visual) } : {}),
                  ...(layer.materialApplication !== undefined
                    ? compileMaterialApplication(layer.materialApplication)
                    : {}),
                  ...(layer.visible !== undefined ? { visible: layer.visible } : {}),
                })),
              }
            : compileCharacterModelOverride(profile),
        ),
      })),
      ...(data.gestures.length > 0
        ? {
            gestures: data.gestures.map((gesture) => ({
              id: gesture.id,
              profiles: gesture.profiles.map((profile) => ({
                profileId: profile.profileId,
                ...('clipId' in profile
                  ? { clipId: profile.clipId }
                  : {
                      clip: profile.clip,
                      ...(profile.layerMask !== undefined ? { layerMask: profile.layerMask } : {}),
                      ...(profile.fadeInMs !== undefined ? { fadeInMs: profile.fadeInMs } : {}),
                      ...(profile.fadeOutMs !== undefined ? { fadeOutMs: profile.fadeOutMs } : {}),
                    }),
                cues: profile.cues.map((cue) =>
                  cue.kind === 'presentation'
                    ? {
                        kind: 'presentation' as const,
                        id: cue.id,
                        atMs: cue.atMs,
                        event: cue.event,
                      }
                    : {
                        kind: 'audio' as const,
                        id: cue.id,
                        atMs: cue.atMs,
                        asset: assetRef(cue.asset)!,
                        gain: cue.gain,
                        pan: cue.pan,
                      },
                ),
              })),
            })),
          }
        : {}),
      ...(data.idles.length > 0
        ? {
            idles: data.idles.map((idle) => ({
              id: idle.id,
              kind: idle.kind,
              amplitude: idle.amplitude,
              periodMs: idle.periodMs,
              clock: idle.clock,
              ...(idle.profiles?.length ? { profiles: idle.profiles } : {}),
            })),
          }
        : {}),
      inventories: compileInventories(data.inventories),
      initialWorldState: {
        enabled: data.initialWorldState.enabled,
        visible: data.initialWorldState.visible,
        location:
          data.initialWorldState.location.kind === 'unplaced'
            ? { kind: 'unplaced' }
            : { kind: 'room', room: roomRef(data.initialWorldState.location.room.$ref.id) },
      },
    });
  }

  const rooms: SharedRoomDefinition[] = [];
  for (const [id, record] of sortedEntries(project.rooms)) {
    const effectiveRecord = resolveGameplayInstanceRecord(project, 'room', record);
    const data = requireData(parseRoomData(effectiveRecord?.data), `/rooms/${id}/data`);
    if (!data || !effectiveRecord) continue;
    rooms.push({
      ...propertyBase(project, id, effectiveRecord),
      properties: (() => {
        const inherited = record.archetype
          ? (resolveArchetypeConfiguration(project, record.archetype.$ref.id)?.defaultProperties ??
            [])
          : [];
        return compileConcreteOwnerContracts(project, inherited, record.localProperties ?? []);
      })(),
      displayName: compileStructuredString(data.displayName, `/rooms/${id}/data/displayName`),
      description: compileText(data.description, `/rooms/${id}/data/description`),
      features: data.features.map((feature) => compileFeature(project, feature, 'value')),
      ...(data.reachability !== undefined
        ? { reachability: compileReachability(data.reachability) }
        : {}),
      scriptHooks: data.scriptHooks.map((mapping) => ({
        hook: mapping.hook,
        handler: {
          module: { kind: 'script', id: mapping.handler.module.$ref.id },
          export: mapping.handler.export.trim(),
        },
      })),
      exits: data.exits.map((exit) => ({
        id: exit.id,
        label: compileText(
          { markup: 'plain', source: { kind: 'inline', text: exit.label } },
          `/rooms/${id}/data/exits/@${exit.id}/label`,
        ),
        direction: exit.direction,
        target: roomRef(exit.target.$ref.id),
        condition: compileCondition(exit.condition),
        transition: exit.transition ? compileRoomNavigationTransition(exit.transition) : null,
        onRejected: [],
      })),
      lifecycle: {
        canEnter: compileCondition(data.lifecycle.canEnter),
        canLeave: compileCondition(data.lifecycle.canLeave),
        beforeEnter: [],
        afterEnter: [],
        beforeLeave: [],
        afterLeave: [],
        onEnterRejected: [],
        onLeaveRejected: [],
      },
    });
  }

  const interactables: SharedInteractableDefinition[] = [];
  for (const [id, record] of sortedEntries(project.interactables)) {
    const effectiveRecord = resolveGameplayInstanceRecord(project, 'interactable', record);
    const data = requireData(
      parseInteractableData(effectiveRecord?.data),
      `/interactables/${id}/data`,
    );
    if (!data || !effectiveRecord) continue;
    const definitionProperties = effectiveInteractableDefinitionProperties(project, id);
    interactables.push({
      id,
      traits: [...(effectiveRecord.traits ?? [])].sort(),
      propertyAssignments: [],
      displayName: compileStructuredString(
        data.displayName,
        `/interactables/${id}/data/displayName`,
      ),
      stackable: data.stackable,
      stackLimit: data.stackLimit,
      properties: definitionProperties
        .filter((property) => property.source !== 'trait')
        .map((property) => ({
          id: property.id,
          label: property.contract.label ?? property.id,
          description: property.contract.description ?? '',
          type: property.contract.type,
          nullable: property.contract.nullable,
          enumValues: [...(property.contract.enumValues ?? [])],
          ...(property.defaultValue === undefined
            ? {}
            : { defaultValue: compilePropertyValue(project, property.defaultValue) }),
        })),
      features: data.features.map((feature) => compileFeature(project, feature, 'default')),
      inventories: compileInventories(data.inventories),
      presentation: {
        visual: compileVisual(data.presentation.visual),
        ...compileMaterialApplication(data.presentation.materialApplication),
        cursor: data.presentation.cursor ?? null,
        ...(data.presentation.mesh
          ? { mesh: compileInteractableMesh(data.presentation.mesh) }
          : {}),
        inputRegions: compileInteractableInputRegions(data.presentation.inputRegions ?? []),
      },
    });
  }

  const interactableInstances: CompiledProjectWire['interactableInstances'] = sortedEntries(
    project.interactableInstances,
  ).map(([id, instance]) => {
    const effectiveProperties = effectiveInteractableInstanceProperties(project, instance);
    const overrides = new Map<string, AuthoredPropertyValue>();
    for (const property of effectiveProperties) {
      if (!property.localOnly && property.localProperty)
        overrides.set(property.id, property.localProperty.value);
    }
    const localOnlyIds = new Set(
      effectiveProperties.filter((property) => property.localOnly).map((property) => property.id),
    );
    return {
      id,
      definition: { kind: 'interactable-definition', id: instance.definition.$ref.id },
      location: compileInteractableLocation(instance.location),
      enabled: instance.enabled,
      visible: instance.visible,
      quantity: instance.quantity,
      traitAdds: [...instance.traits.add].sort(),
      traitRemoves: [...instance.traits.remove].sort(),
      propertyOverrides: [...overrides.entries()]
        .sort(([left], [right]) => left.localeCompare(right))
        .map(([propertyId, value]) => ({
          propertyId,
          value: compilePropertyValue(project, value),
        })),
      localProperties: instance.localProperties
        .filter((property) => localOnlyIds.has(property.id))
        .map((property) => ({
          id: property.id,
          label: property.label ?? property.id,
          description: property.description ?? '',
          type: property.type,
          nullable: property.nullable,
          enumValues: [...(property.enumValues ?? [])],
          value: compilePropertyValue(project, property.value),
        })),
      ...(instance.materialApplication.material
        ? { materialOverride: materialRef(instance.materialApplication.material)! }
        : {}),
      ...compileMaterialApplicationOverrides(
        instance.materialApplication.parameters,
        instance.materialApplication.textures,
      ),
      featureOverrides: instance.featureOverrides.map((override) => ({
        featureId: override.featureId,
        traitAdds: [...override.traits.add].sort(),
        traitRemoves: [...override.traits.remove].sort(),
        propertyOverrides: override.properties
          .map((property) => ({
            propertyId: property.propertyId,
            value: compilePropertyValue(project, property.value),
          }))
          .sort((left, right) => left.propertyId.localeCompare(right.propertyId)),
      })),
    };
  });

  const verbs: SharedVerbDefinition[] = [];
  for (const [id, record] of sortedEntries(project.verbs)) {
    const data = requireData(parseVerbData(record.data), `/verbs/${id}/data`);
    if (data)
      verbs.push({
        ...definitionBase(id),
        slots: data.slots.map((slot) => ({
          id: slot.id,
          label: compileText(slot.label, `/verbs/${id}/data/slots/@${slot.id}/label`),
          prompt: compileText(slot.prompt, `/verbs/${id}/data/slots/@${slot.id}/prompt`),
          selectors: slot.selectors.map(compileSubjectSelector),
        })),
        bindingOrder: [...data.bindingOrder],
        actionText: compileText(data.actionText, `/verbs/${id}/data/actionText`),
        completedCommandText: compileText(
          data.completedCommandText,
          `/verbs/${id}/data/completedCommandText`,
        ),
        offers: data.offers.map((offer) => ({
          id: offer.id,
          slotId: offer.slotId,
          selectors: offer.selectors.map(compileSubjectSelector),
          rank: offer.rank,
          primary: offer.primary,
        })),
      });
  }

  const interactions: SharedInteractionDefinition[] = [];
  for (const [id, record] of sortedEntries(project.interactions)) {
    const data = requireData(parseInteractionData(record.data), `/interactions/${id}/data`);
    if (data) interactions.push({ ...definitionBase(id) });
  }

  const scenes: SharedSceneDefinition[] = [];
  for (const [id, record] of sortedEntries(project.scenes)) {
    const data = requireData(parseSceneData(record.data), `/scenes/${id}/data`);
    if (!data) continue;
    scenes.push({
      ...definitionBase(id),
      displayName: compileStructuredString(data.displayName, `/scenes/${id}/data/displayName`),
      inputs: data.inputs.map((input) => ({
        id: input.id,
        label: input.label,
        type: input.type,
        nullable: input.nullable,
        ...(input.defaultValue === undefined ? {} : { defaultValue: input.defaultValue }),
      })),
      outcomes: data.outcomes.map((outcome) => ({ ...outcome })),
      stage:
        data.stage.kind === 'inherited'
          ? { kind: 'inherited' as const }
          : data.stage.kind === 'staged-room'
            ? {
                kind: 'staged-room' as const,
                room: { kind: 'room' as const, id: data.stage.room.$ref.id },
              }
            : {
                kind: 'blank' as const,
                background: {
                  asset: assetRef(data.stage.background.asset),
                  ...compileMaterialApplication(data.stage.background.materialApplication),
                  color: data.stage.background.color,
                  fit: data.stage.background.fit,
                },
                layout: layoutRef(data.stage.layout),
              },
    });
  }

  const dialogues: SharedDialogueDefinition[] = [];
  for (const [id, record] of sortedEntries(project.dialogues)) {
    const data = requireData(parseDialogueData(record.data), `/dialogues/${id}/data`);
    if (data)
      dialogues.push({
        ...definitionBase(id),
        displayName: compileStructuredString(data.displayName, `/dialogues/${id}/data/displayName`),
        defaultSpeaker: characterRef(data.defaultSpeaker),
        stageSlots: [],
        mediaSlots: [],
        settings: { ...data.settings },
      });
  }

  const maps: SharedMapDefinition[] = [];
  for (const [id, record] of sortedEntries(project.maps)) {
    const data = requireData(parseMapData(record.data), `/maps/${id}/data`);
    if (!data) continue;
    const locationByRoom = new Map(
      data.locations.map((location) => [location.room.$ref.id, location.id] as const),
    );
    maps.push({
      ...definitionBase(id),
      presentation: {
        title: data.presentation.title
          ? compileText(data.presentation.title, `/maps/${id}/data/presentation/title`)
          : null,
        background: assetRef(data.presentation.background),
        layout: layoutRef(data.presentation.layout),
        initialMode: data.presentation.initialMode,
      },
      locations: data.locations.map((location) => ({
        id: location.id,
        room: roomRef(location.room.$ref.id),
        regions: location.regions.map((region) => ({
          points: region.points.map((point) => ({ ...point })),
        })),
        label: location.label
          ? compileText(location.label, `/maps/${id}/data/locations/@${location.id}/label`)
          : null,
        icon: assetRef(location.icon),
        style: location.style,
        labelAnchor: location.labelAnchor ? { ...location.labelAnchor } : null,
        connectionAnchor: location.connectionAnchor ? { ...location.connectionAnchor } : null,
        visibility: compileCondition(location.visibility),
        pickOrder: location.pickOrder,
        logicalOrder: location.logicalOrder,
      })),
      connections: data.connections.map((connection) => {
        const first = connection.exits[0];
        const sourceRoom = first.room;
        const sourceExit = parseRoomData(project.rooms[sourceRoom]?.data)?.exits.find(
          (exit) => exit.id === first.exit,
        );
        return {
          id: connection.id,
          exits: connection.exits.map((exit) => ({
            room: roomRef(exit.room),
            exitId: exit.exit,
          })),
          sourceLocationId: locationByRoom.get(sourceRoom) ?? '',
          targetLocationId: locationByRoom.get(sourceExit?.target.$ref.id ?? '') ?? '',
          label: connection.label
            ? compileText(connection.label, `/maps/${id}/data/connections/@${connection.id}/label`)
            : null,
          icon: assetRef(connection.icon),
          style: connection.style,
          visibility: compileCondition(connection.visibility),
          logicalOrder: connection.logicalOrder,
          path: connection.path.map((point) => ({ ...point })),
          hitRegions: connection.hitRegions.map((region) => ({
            points: region.points.map((point) => ({ ...point })),
          })),
        };
      }),
    });
  }

  const archetypes: CompiledProjectWire['archetypes'] = [];
  for (const [id, record] of sortedEntries(project.archetypes)) {
    const configuration = resolveArchetypeConfiguration(project, id);
    if (!configuration) {
      diagnostics.push({
        code: 'authoring.compile.invalid-archetype',
        path: `/archetypes/${id}`,
        message: `Archetype '${id}' does not resolve to a valid compiled configuration.`,
      });
      continue;
    }
    const kind = record.data.instanceKind;
    if (kind === 'room') {
      const data = requireData(parseRoomData(configuration.data), `/archetypes/${id}/data`);
      if (!data) continue;
      const identity = {
        traits: [...configuration.traits].sort(),
        propertyAssignments: defaultPropertyAssignments(project, configuration.defaultProperties),
        properties: configuration.defaultProperties.map((property) =>
          compileOwnerContract(project, property, true),
        ),
      };
      const declared = {
        ...identity,
        displayName: compileStructuredString(
          data.displayName,
          `/archetypes/${id}/configuration/displayName`,
        ),
        description: compileText(data.description, `/archetypes/${id}/configuration/description`),
        exits: data.exits.map((exit) => ({
          id: exit.id,
          label: compileText(
            { markup: 'plain', source: { kind: 'inline', text: exit.label } },
            `/archetypes/${id}/configuration/exits/@${exit.id}/label`,
          ),
          direction: exit.direction,
          target: roomRef(exit.target.$ref.id),
          condition: compileCondition(exit.condition),
          transition: exit.transition ? compileRoomNavigationTransition(exit.transition) : null,
          onRejected: [],
        })),
        lifecycle: {
          canEnter: compileCondition(data.lifecycle.canEnter),
          canLeave: compileCondition(data.lifecycle.canLeave),
          beforeEnter: [],
          afterEnter: [],
          beforeLeave: [],
          afterLeave: [],
          onEnterRejected: [],
          onLeaveRejected: [],
        },
        ...(data.reachability !== undefined
          ? { reachability: compileReachability(data.reachability) }
          : {}),
        scriptHooks: data.scriptHooks.map((mapping) => ({
          hook: mapping.hook,
          handler: {
            module: { kind: 'script' as const, id: mapping.handler.module.$ref.id },
            export: mapping.handler.export.trim(),
          },
        })),
        features: data.features.map((feature) => compileFeature(project, feature, 'value')),
      };
      archetypes.push({ id, instanceKind: 'room', configuration: declared });
    } else if (kind === 'character') {
      const raw = {
        ...(configuration.data as object),
        initialWorldState: { location: { kind: 'unplaced' }, enabled: true, visible: true },
      };
      const data = requireData(parseCharacterData(raw), `/archetypes/${id}/data`);
      if (!data) continue;
      archetypes.push({
        id,
        instanceKind: 'character',
        configuration: {
          traits: [...configuration.traits].sort(),
          propertyAssignments: defaultPropertyAssignments(project, configuration.defaultProperties),
          properties: configuration.defaultProperties.map((property) =>
            compileOwnerContract(project, property, true),
          ),
          displayName: compileStructuredString(
            data.displayName,
            `/archetypes/${id}/configuration/displayName`,
          ),
          dialogue: { ...data.dialogue },
          defaults: {
            profileId: data.defaults.profileId,
            expressionId: data.defaults.expressionId,
            appearanceId: data.defaults.appearanceId,
            ...(data.defaults.idleId ? { idleId: data.defaults.idleId } : {}),
          },
          profiles: data.profiles.map((profile) =>
            profile.kind === 'model-3d'
              ? compileCharacterModelProfile(profile)
              : {
                  id: profile.id,
                  layers: profile.layers.map((layer) => ({ id: layer.id, role: layer.role })),
                  defaultPoseId: profile.defaultPoseId,
                  poses: profile.poses.map((pose) => ({
                    id: pose.id,
                    layers: pose.layers.map((layer) => ({
                      layerId: layer.layerId,
                      visual: compileVisual(layer.visual),
                      ...compileMaterialApplication(layer.materialApplication),
                      offset: { ...layer.offset },
                      scale: layer.scale,
                      anchor: { ...layer.anchor },
                      visible: layer.visible,
                    })),
                  })),
                  ...(profile.animationClips.length > 0
                    ? {
                        animationClips: profile.animationClips.map((clip) => ({
                          id: clip.id,
                          clock: clip.clock,
                          frames: clip.frames.map((frame) => ({
                            durationMs: frame.durationMs,
                            layers: frame.layers.map((layer) => ({
                              layerId: layer.layerId,
                              ...(layer.visual !== undefined
                                ? { visual: compileVisual(layer.visual) }
                                : {}),
                              ...(layer.materialApplication !== undefined
                                ? compileMaterialApplication(layer.materialApplication)
                                : {}),
                              ...(layer.offset !== undefined
                                ? { offset: { ...layer.offset } }
                                : {}),
                              ...(layer.scale !== undefined ? { scale: layer.scale } : {}),
                              ...(layer.anchor !== undefined
                                ? { anchor: { ...layer.anchor } }
                                : {}),
                              ...(layer.visible !== undefined ? { visible: layer.visible } : {}),
                            })),
                          })),
                        })),
                      }
                    : {}),
                  ...(profile.automaticAnimations.blink || profile.automaticAnimations.speaking
                    ? {
                        automaticAnimations: {
                          blink: profile.automaticAnimations.blink
                            ? { ...profile.automaticAnimations.blink }
                            : null,
                          speaking: profile.automaticAnimations.speaking
                            ? { ...profile.automaticAnimations.speaking }
                            : null,
                        },
                      }
                    : {}),
                },
          ),
          expressions: data.expressions.map((expression) => ({
            id: expression.id,
            profiles: expression.profiles.map((profile) =>
              'layers' in profile
                ? {
                    profileId: profile.profileId,
                    layers: profile.layers.map((layer) => ({
                      layerId: layer.layerId,
                      ...(layer.visual !== undefined
                        ? { visual: compileVisual(layer.visual) }
                        : {}),
                      ...(layer.materialApplication !== undefined
                        ? compileMaterialApplication(layer.materialApplication)
                        : {}),
                      ...(layer.visible !== undefined ? { visible: layer.visible } : {}),
                    })),
                  }
                : compileCharacterModelOverride(profile),
            ),
          })),
          appearances: data.appearances.map((appearance) => ({
            id: appearance.id,
            profiles: appearance.profiles.map((profile) =>
              'layers' in profile
                ? {
                    profileId: profile.profileId,
                    layers: profile.layers.map((layer) => ({
                      layerId: layer.layerId,
                      ...(layer.visual !== undefined
                        ? { visual: compileVisual(layer.visual) }
                        : {}),
                      ...(layer.materialApplication !== undefined
                        ? compileMaterialApplication(layer.materialApplication)
                        : {}),
                      ...(layer.visible !== undefined ? { visible: layer.visible } : {}),
                    })),
                  }
                : compileCharacterModelOverride(profile),
            ),
          })),
          ...(data.gestures.length > 0
            ? {
                gestures: data.gestures.map((gesture) => ({
                  id: gesture.id,
                  profiles: gesture.profiles.map((profile) => ({
                    profileId: profile.profileId,
                    ...('clipId' in profile
                      ? { clipId: profile.clipId }
                      : {
                          clip: profile.clip,
                          ...(profile.layerMask !== undefined
                            ? { layerMask: profile.layerMask }
                            : {}),
                          ...(profile.fadeInMs !== undefined ? { fadeInMs: profile.fadeInMs } : {}),
                          ...(profile.fadeOutMs !== undefined
                            ? { fadeOutMs: profile.fadeOutMs }
                            : {}),
                        }),
                    cues: profile.cues.map((cue) =>
                      cue.kind === 'presentation'
                        ? {
                            kind: 'presentation' as const,
                            id: cue.id,
                            atMs: cue.atMs,
                            event: cue.event,
                          }
                        : {
                            kind: 'audio' as const,
                            id: cue.id,
                            atMs: cue.atMs,
                            asset: assetRef(cue.asset)!,
                            gain: cue.gain,
                            pan: cue.pan,
                          },
                    ),
                  })),
                })),
              }
            : {}),
          ...(data.idles.length > 0
            ? {
                idles: data.idles.map((idle) => ({
                  id: idle.id,
                  kind: idle.kind,
                  amplitude: idle.amplitude,
                  periodMs: idle.periodMs,
                  clock: idle.clock,
                  ...(idle.profiles?.length ? { profiles: idle.profiles } : {}),
                })),
              }
            : {}),
          inventories: compileInventories(data.inventories),
        },
      });
    } else {
      const data = requireData(parseInteractableData(configuration.data), `/archetypes/${id}/data`);
      if (!data) continue;
      archetypes.push({
        id,
        instanceKind: 'interactable',
        configuration: {
          traits: [...configuration.traits].sort(),
          propertyAssignments: defaultPropertyAssignments(project, configuration.defaultProperties),
          properties: configuration.defaultProperties.map((property) =>
            compileOwnerContract(project, property, true),
          ),
          displayName: compileStructuredString(
            data.displayName,
            `/archetypes/${id}/configuration/displayName`,
          ),
          stackable: data.stackable,
          stackLimit: data.stackLimit,
          features: data.features.map((feature) => compileFeature(project, feature, 'default')),
          inventories: compileInventories(data.inventories),
          presentation: {
            visual: compileVisual(data.presentation.visual),
            ...compileMaterialApplication(data.presentation.materialApplication),
            cursor: data.presentation.cursor ?? null,
            ...(data.presentation.mesh
              ? { mesh: compileInteractableMesh(data.presentation.mesh) }
              : {}),
            inputRegions: compileInteractableInputRegions(data.presentation.inputRegions ?? []),
          },
        },
      });
    }
  }

  const properties: CompiledProjectWire['properties'] = [];

  for (const [roomId, record] of sortedEntries(project.rooms)) {
    const exactPropertyIds = new Set<string>();
    for (const property of record.localProperties ?? []) {
      exactPropertyIds.add(property.id);
      properties.push({
        id: property.id,
        label: property.label ?? property.id,
        description: property.description ?? '',
        type: property.type,
        nullable: property.nullable,
        enumValues: [...(property.enumValues ?? [])],
        owner: { kind: 'room', room: roomRef(roomId) },
        scope: 'identity',
      });
    }
    for (const traitId of record.traits ?? []) {
      const trait = project.traits[traitId];
      if (!trait || !trait.ownerKinds.includes('room')) continue;
      for (const property of trait.properties) {
        if (exactPropertyIds.has(property.id)) continue;
        exactPropertyIds.add(property.id);
        properties.push({
          id: property.id,
          label: property.label ?? property.id,
          description: property.description ?? '',
          type: property.type,
          nullable: property.nullable,
          enumValues: [...(property.enumValues ?? [])],
          owner: { kind: 'room', room: roomRef(roomId) },
          scope: 'identity',
        });
      }
    }
  }
  for (const [characterId, record] of sortedEntries(project.characters)) {
    const exactPropertyIds = new Set<string>();
    for (const property of record.localProperties ?? []) {
      exactPropertyIds.add(property.id);
      properties.push({
        id: property.id,
        label: property.label ?? property.id,
        description: property.description ?? '',
        type: property.type,
        nullable: property.nullable,
        enumValues: [...(property.enumValues ?? [])],
        owner: { kind: 'character', character: characterRef({ $ref: { id: characterId } })! },
        scope: 'identity',
      });
    }
    for (const traitId of record.traits ?? []) {
      const trait = project.traits[traitId];
      if (!trait || !trait.ownerKinds.includes('character')) continue;
      for (const property of trait.properties) {
        if (exactPropertyIds.has(property.id)) continue;
        exactPropertyIds.add(property.id);
        properties.push({
          id: property.id,
          label: property.label ?? property.id,
          description: property.description ?? '',
          type: property.type,
          nullable: property.nullable,
          enumValues: [...(property.enumValues ?? [])],
          owner: {
            kind: 'character',
            character: characterRef({ $ref: { id: characterId } })!,
          },
          scope: 'identity',
        });
      }
    }
  }
  for (const [instanceId, instance] of sortedEntries(project.interactableInstances)) {
    for (const property of effectiveInteractableInstanceProperties(project, instance)) {
      properties.push({
        id: property.id,
        label: property.contract.label ?? property.id,
        description: property.contract.description ?? '',
        type: property.contract.type,
        nullable: property.contract.nullable,
        enumValues: [...(property.contract.enumValues ?? [])],
        owner: {
          kind: 'interactable',
          interactable: { kind: 'interactable', id: instanceId },
        },
        scope: 'identity',
      });
    }
  }

  const materialInterfaces: WireResources['materialInterfaces'] = [];
  // A custom uniform driven by a spatial node must have a compiled interface
  // declaration, even though it is not part of the preset's fixed interface.
  const driven = new Map<string, Set<string>>();
  const collectDriven = (node: StageNodeData) => {
    for (const driver of node.reactiveDrivers ?? []) {
      if (driver.property !== 'materialParameter') continue;
      for (const application of [
        node.materialApplication,
        node.flattenMaterialApplication,
        node.mesh?.materialApplication,
        node.layoutSurface?.materialApplication,
      ]) {
        if (!application) continue;
        const id = application.material.$ref.id;
        const names = driven.get(id) ?? new Set<string>();
        names.add(driver.parameter);
        driven.set(id, names);
      }
    }
    for (const child of node.children ?? []) collectDriven(child);
  };
  for (const family of [project.stages ?? {}, project.compositions ?? {}])
    for (const record of Object.values(family))
      for (const node of record.data.nodes) collectDriven(node);
  for (const [id] of sortedEntries(project.materials)) {
    const resolved = resolveMaterialData(project, id);
    if (!resolved.data) {
      diagnostics.push({
        code: 'authoring.compile.material-interface-unresolved',
        path: `/materials/${id}/data/base`,
        message: `Material '${id}' cannot publish a runtime interface because its preset chain is invalid.`,
      });
      continue;
    }
    const textureAssets = new Set<string>();
    if (resolved.data.role === 'transition') {
      for (const texture of Object.values(resolved.data.textures)) {
        const source = texture.source;
        if (!source) continue;
        if ('$ref' in source) textureAssets.add(source.$ref.id);
        else
          for (const asset of assets) {
            if (
              ('uri' in source && source.uri === `project:/${asset.path}`) ||
              ('alias' in source && asset.aliases.includes(source.alias))
            )
              textureAssets.add(asset.id);
          }
      }
    }
    materialInterfaces.push({
      id,
      role: resolved.data.role,
      ...(resolved.data.role === 'transition'
        ? {
            textureAssets: [...textureAssets].sort().map((id) => ({ kind: 'asset' as const, id })),
          }
        : {}),
      parameters: [
        ...new Set([
          ...Object.keys(resolved.data.preset.uniforms),
          ...Object.keys(resolved.data.preset.standardUniforms),
          ...(resolved.data.role === 'active-text' ? Object.keys(resolved.data.parameters) : []),
          ...(driven.get(id) ?? []),
        ]),
      ]
        .sort((left, right) => left.localeCompare(right))
        .flatMap((name) => {
          const parameter = resolved.data?.parameters[name];
          return parameter?.type
            ? [{ name, type: parameter.type, rendererBinding: parameter.binding ?? null }]
            : [];
        }),
    });
  }

  const traits: CompiledProjectWire['traits'] = sortedEntries(project.traits).map(
    ([id, trait]) => ({
      id,
      label: trait.label,
      description: trait.description ?? '',
      ownerKinds: [...trait.ownerKinds].sort(),
      properties: trait.properties.map((property) => ({
        id: property.id,
        label: property.label ?? property.id,
        description: property.description ?? '',
        type: property.type,
        nullable: property.nullable,
        enumValues: [...(property.enumValues ?? [])],
        ...(property.defaultValue === undefined
          ? {}
          : { defaultValue: compilePropertyValue(project, property.defaultValue) }),
      })),
    }),
  );

  const propertyIds = new Set<string>();
  for (const [id, record] of sortedEntries(project.variables)) {
    const data = requireData(parseVariableData(record.data), `/variables/${id}/data`);
    if (!data) continue;
    if (propertyIds.has(id)) {
      diagnostics.push({
        code: 'authoring.compile.global-property-id-collision',
        path: `/variables/${id}/id`,
        message: `Variable '${id}' conflicts with another global Property using the same ID.`,
      });
      continue;
    }
    propertyIds.add(id);
    properties.push({
      id,
      label: record.label,
      description: record.description ?? '',
      type: data.type,
      nullable: data.nullable,
      defaultValue: compilePropertyValue(project, data.value),
      enumValues: [...(data.enumValues ?? [])],
      scope: 'global',
    });
  }

  if (diagnostics.length > 0) return { diagnostics };
  const settings = project.settings;
  const projectInventoryUsed = usesProjectInventory(project);
  const playerInventoryOperandUsed = usesPlayerInventoryOperand(project);
  const draft: CompiledProjectSharedDraft = {
    schema: COMPILED_PROJECT_SCHEMA,
    schemaVersion: COMPILED_PROJECT_FORMAT_VERSION,
    saveContract: 'sc2:00000000000000000000000000000000',
    project: { ...project.project },
    ...(project.typography ? { typography: compileTypography(project) } : {}),
    ...(project.profiles ? { profiles: { ...project.profiles } } : {}),
    ...(project.unlocks
      ? {
          unlocks: Object.fromEntries(
            sortedEntries(project.unlocks).map(([id, unlock]) => [
              id,
              {
                kind: unlock.kind,
                ...(unlock.title
                  ? {
                      title: compilePropertyValue(project, unlock.title) as {
                        kind: 'message';
                        id: number;
                      },
                    }
                  : {}),
                ...(unlock.description
                  ? {
                      description: compilePropertyValue(project, unlock.description) as {
                        kind: 'message';
                        id: number;
                      },
                    }
                  : {}),
                ...(unlock.asset ? { asset: assetRef(unlock.asset)! } : {}),
              },
            ]),
          ),
        }
      : {}),
    ...(project.profileProperties
      ? {
          profileProperties: Object.fromEntries(
            sortedEntries(project.profileProperties).map(([id, shape]) => [
              id,
              lowerLayoutStateShapeForWire(shape),
            ]),
          ) as CompiledProjectWire['profileProperties'],
        }
      : {}),
    ...(project.inputActions ? { inputActions: project.inputActions } : {}),
    settings: {
      ...(settings.rollback ? { rollback: { ...settings.rollback } } : {}),
      ...(settings.dialogueLineMetaShape
        ? { dialogueLineMetaShape: lowerLayoutStateShapeForWire(settings.dialogueLineMetaShape) }
        : {}),
      display: {
        referenceResolution: { ...settings.display.referenceResolution },
        worldRasterPolicy: settings.display.worldRasterPolicy,
        barColor: settings.display.barColor,
      },
      accessibility: {
        uiScale: { ...settings.accessibility.uiScale },
        textScale: { ...settings.accessibility.textScale },
      },
      cursors: {
        defaults: {
          default: { ...settings.cursors.defaults.default },
          pointer: { ...settings.cursors.defaults.pointer },
          hotspot: { ...settings.cursors.defaults.hotspot },
        },
        named: settings.cursors.named.map((cursor) => ({
          id: cursor.id,
          image: assetRef(cursor.image)!,
          hotspotX: cursor.hotspotX,
          hotspotY: cursor.hotspotY,
        })),
      },
      audio: {
        purposes: {
          music: { ...settings.audio.purposes.music },
          ambience: { ...settings.audio.purposes.ambience },
          voice: { ...settings.audio.purposes.voice },
          'sound-effect': { ...settings.audio.purposes['sound-effect'] },
          'ui-sound': { ...settings.audio.purposes['ui-sound'] },
        },
        voiceDucking: { ...settings.audio.voiceDucking },
      },
      inventory: {
        playerInventory: playerInventoryOperandUsed ? 'player' : null,
        defaultLayout: layoutRef(settings.inventory.defaultLayout),
      },
      interaction: {
        defaultVerbMenuLayout: layoutRef(settings.interaction.defaultVerbMenuLayout),
      },
      titleScreen: {
        titleImage: assetRef(settings.titleScreen.titleImage),
        showProjectTitle: settings.titleScreen.showProjectTitle,
        showAuthor: settings.titleScreen.showAuthor,
        subtitle: compileStructuredString(
          settings.titleScreen.subtitle,
          '/settings/titleScreen/subtitle',
        ),
        startLabel: compileStructuredString(
          settings.titleScreen.startLabel,
          '/settings/titleScreen/startLabel',
        ),
      },
      roomNavigationTransition: compileRoomNavigationTransition(
        settings.presentation.roomNavigationTransition,
      ),
      systemLayouts: systemLayoutRoleValues.map((role) => ({
        role,
        layout: layoutRef(settings.ui.systemLayouts[role]),
      })),
    },
    bootstrapModule: { kind: 'script', id: project.bootstrapModule.$ref.id },
    entrypoint: compileEntrypoint(project.entrypoint),
    properties,
    traits,
    archetypes,
    inventories: projectInventoryUsed ? [{ id: 'player', label: 'Player Inventory' }] : [],
    interactableInstances,
    localization: compileLocalization(project),
    resources: { assets, animations, layouts, materialInterfaces, scripts },
    definitions: {
      characters,
      rooms,
      interactables,
      verbs,
      interactions,
      scenes,
      dialogues,
      maps,
    },
  };
  return { diagnostics, draft };
}
