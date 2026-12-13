import type {
  CompiledProjectWire,
  CompiledText,
  SceneProgram,
} from './project-schema/compiled-project';
import type { TextContent } from './project-schema/authoring-flow';
import { compileMessageText } from './authoring-message-lowering';
import { compileCondition } from './authoring-condition-lowering';
import { compileGameplayCommand } from './authoring-compiler-dialogue-interaction-lowering';
import type { AuthoringProject } from './project-schema/authoring-project';
import { parseCharacterData } from './project-schema/authoring-characters';
import { parseRoomData } from './project-schema/authoring-rooms';
import { compileAudioFilterMutation } from './project-schema/authoring-audio';
import { resolveArchetypeConfiguration } from './project-schema/authoring-archetypes';
import {
  resolvedMaterialUsesCustomShader,
  resolveMaterialData,
} from './project-schema/authoring-materials';
import type {
  MaterialApplication,
  MaterialApplicationParameterOverride,
} from './project-schema/authoring-material-applications';
import {
  normalizedShaderColorValue,
  type ShaderUniformValue,
} from './project-schema/authoring-shaders';
import {
  parseSceneData,
  type SceneStepData,
  type SceneTerminal,
  type SceneTransitionGroupChildData,
} from './project-schema/authoring-scenes';
import type {
  CompiledProjectSharedDraft,
  SharedDialogueDefinition,
  SharedInteractionDefinition,
  SharedVerbDefinition,
} from './authoring-compiler-shared-lowering';
import { lowerCompositionValue } from './authoring-compiler-shared-lowering';

export interface ProgramLoweringDiagnostic {
  code: string;
  path: string;
  message: string;
}

type WireDefinitions = CompiledProjectWire['definitions'];

/** Non-publishable Scene/Room draft. Dialogue and Interaction programs are lowered separately. */
export interface CompiledProjectSceneRoomDraft extends Omit<
  CompiledProjectSharedDraft,
  'definitions'
> {
  definitions: {
    characters: WireDefinitions['characters'];
    rooms: WireDefinitions['rooms'];
    interactables: WireDefinitions['interactables'];
    verbs: SharedVerbDefinition[];
    interactions: SharedInteractionDefinition[];
    scenes: WireDefinitions['scenes'];
    dialogues: SharedDialogueDefinition[];
    maps: WireDefinitions['maps'];
  };
}

export interface SceneRoomLoweringResult {
  diagnostics: ProgramLoweringDiagnostic[];
  draft?: CompiledProjectSceneRoomDraft;
}

const assetRef = (ref: { $ref: { id: string } } | null) =>
  ref ? { kind: 'asset' as const, id: ref.$ref.id } : null;
const materialRef = (ref: { $ref: { id: string } } | null) =>
  ref ? { kind: 'material' as const, id: ref.$ref.id } : null;
const layoutRef = (ref: { $ref: { id: string } } | null) =>
  ref ? { kind: 'layout' as const, id: ref.$ref.id } : null;
const characterRef = (ref: { $ref: { id: string } } | null) =>
  ref ? { kind: 'character' as const, id: ref.$ref.id } : null;

function compileText(
  project: AuthoringProject,
  text: TextContent,
  semanticPath?: string,
): CompiledText {
  return compileMessageText(project, text, semanticPath);
}

function compileSceneTerminal(
  terminal: SceneTerminal,
): WireDefinitions['scenes'][number]['terminal'] {
  switch (terminal.kind) {
    case 'return':
      return { kind: 'return', outcome: terminal.outcome };
    case 'continue-scene':
      return {
        kind: 'continue-scene',
        scene: { kind: 'scene', id: terminal.scene.$ref.id },
        inputs: terminal.inputs.map((binding) => ({ ...binding })),
      };
    case 'continue-dialogue':
      return {
        kind: 'continue-dialogue',
        dialogue: { kind: 'dialogue', id: terminal.dialogue.$ref.id },
      };
    case 'release-to-exploration':
      return { kind: 'release-to-exploration' };
    case 'complete-game':
      return { kind: 'complete-game' };
  }
}

function common(step: Exclude<SceneStepData, { type: 'comment' }>) {
  return {
    id: step.id,
    ...(step.condition === undefined ? {} : { condition: compileCondition(step.condition) }),
  };
}

type CompiledSceneBackgroundInstruction = Extract<
  SceneProgram['events'][number]['instruction'],
  { kind: 'set-background' }
>;
type CompiledMaterialApplicationParameter = NonNullable<
  CompiledSceneBackgroundInstruction['materialParameters']
>[number];

function compileMaterialApplicationLiteral(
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

function compileMaterialApplication(application: MaterialApplication | null) {
  const parameters = Object.entries(application?.parameters ?? {})
    .sort(([left], [right]) => left.localeCompare(right))
    .map(([name, override]) => ({
      name,
      type: override.type,
      source:
        override.source.kind === 'literal'
          ? { kind: 'literal' as const, value: compileMaterialApplicationLiteral(override) }
          : override.source.kind === 'property'
            ? { kind: 'property' as const, property: override.source.property }
            : { kind: 'standard-facet' as const, facet: override.source.facet },
    }));
  const textures = Object.entries(application?.textures ?? {})
    .sort(([left], [right]) => left.localeCompare(right))
    .map(([name, override]) => ({
      name,
      source: { kind: 'asset' as const, id: override.source.$ref.id },
    }));
  return {
    material: application ? materialRef(application.material) : null,
    ...(parameters.length > 0 ? { materialParameters: parameters } : {}),
    ...(textures.length > 0 ? { materialTextures: textures } : {}),
  };
}

type CompiledMaterialParameterValue = Extract<
  SceneProgram['events'][number]['instruction'],
  { kind: 'material-parameter' }
>['value'];

function compileUnresolvedMaterialParameterValue(
  value: ShaderUniformValue,
): CompiledMaterialParameterValue {
  if (value === null) throw new Error('Validated Material Parameter cannot lower a null value.');
  if (typeof value === 'boolean') return { type: 'bool', value };
  if (typeof value === 'number') return { type: 'float', value };
  if (Array.isArray(value)) {
    if (value.length === 2) return { type: 'vec2', value: value as [number, number] };
    if (value.length === 3) return { type: 'vec3', value: value as [number, number, number] };
    return { type: 'vec4', value: value as [number, number, number, number] };
  }
  return { type: 'color', value };
}

function compileMaterialParameterValue(
  project: AuthoringProject,
  materialId: string,
  parameter: string,
  value: ShaderUniformValue,
): CompiledMaterialParameterValue {
  const material = resolveMaterialData(project, materialId).data;
  if (material && resolvedMaterialUsesCustomShader(material))
    return compileUnresolvedMaterialParameterValue(value);
  const uniform = material?.preset.uniforms[parameter];
  if (!uniform || value === null)
    throw new Error(`Validated Material Parameter '${materialId}.${parameter}' cannot be lowered.`);
  switch (uniform.type) {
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

function compileTransitionGroupChild(
  child: SceneTransitionGroupChildData,
): Extract<
  SceneProgram['events'][number]['instruction'],
  { kind: 'transition-group' }
>['children'][number] {
  switch (child.type) {
    case 'set-background':
      return {
        id: child.id,
        kind: 'set-background',
        asset: assetRef(child.asset),
        ...compileMaterialApplication(child.materialApplication),
        color: child.color,
        fit: child.fit,
      };
    case 'clear-background':
      return { id: child.id, kind: 'clear-background' };
    case 'actor-cue':
      return {
        id: child.id,
        kind: 'actor-cue',
        slotId: child.slotId,
        character: characterRef(child.character)!,
        action: child.action,
        profileId: child.profileId ?? null,
        poseId: child.poseId,
        expressionId: child.expressionId,
        appearanceId: child.appearanceId ?? null,
        position: child.position,
        offset: { ...child.offset },
        scale: child.scale,
      };
    case 'set-layout':
      return {
        id: child.id,
        kind: 'set-layout',
        layout: layoutRef(child.layout),
        action: child.action,
        ...(child.scaleOverrides ? { scaleOverrides: { ...child.scaleOverrides } } : {}),
        slot: child.slot as 'overlay' | 'custom',
        plane: 'world-overlay',
      };
  }
}

function compileInventoryReference(inventory: {
  owner:
    | { kind: 'project' }
    | { kind: 'character'; character: { $ref: { id: string } } }
    | { kind: 'interactable'; interactable: { $ref: { id: string } } }
    | { kind: 'room-feature'; room: { $ref: { id: string } }; featureId: string }
    | { kind: 'interactable-feature'; interactable: { $ref: { id: string } }; featureId: string };
  inventoryId: string;
}) {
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
                room: { kind: 'room' as const, id: owner.room.$ref.id },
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

function compileInteractableLocation(
  location: Extract<
    SceneStepData,
    { type: 'gameplay-effect-batch' }
  >['operations'][number] extends infer _
    ?
        | { kind: 'unplaced' }
        | { kind: 'room'; room: { $ref: { id: string } } }
        | { kind: 'inventory'; inventory: Parameters<typeof compileInventoryReference>[0] }
    : never,
) {
  if (location.kind === 'unplaced') return { kind: 'unplaced' as const };
  if (location.kind === 'room')
    return { kind: 'room' as const, room: { kind: 'room' as const, id: location.room.$ref.id } };
  return { kind: 'inventory' as const, inventory: compileInventoryReference(location.inventory) };
}

function compileCharacterLocation(
  location: { kind: 'unplaced' } | { kind: 'room'; room: { $ref: { id: string } } },
) {
  return location.kind === 'unplaced'
    ? { kind: 'unplaced' as const }
    : { kind: 'room' as const, room: { kind: 'room' as const, id: location.room.$ref.id } };
}

function compileGameplayInstanceRef(
  instance:
    | { kind: 'room'; room: { $ref: { id: string } } }
    | { kind: 'character'; character: { $ref: { id: string } } }
    | { kind: 'interactable'; interactable: { $ref: { id: string } } },
) {
  if (instance.kind === 'room')
    return { kind: 'room' as const, room: { kind: 'room' as const, id: instance.room.$ref.id } };
  if (instance.kind === 'character')
    return {
      kind: 'character' as const,
      character: { kind: 'character' as const, id: instance.character.$ref.id },
    };
  return {
    kind: 'interactable' as const,
    interactable: { kind: 'interactable' as const, id: instance.interactable.$ref.id },
  };
}

function compileConfigurationSource(
  source:
    | { kind: 'archetype'; archetype: { $ref: { id: string } } }
    | {
        kind: 'compiled-instance' | 'effective-instance';
        instance:
          | { kind: 'room'; room: { $ref: { id: string } } }
          | { kind: 'character'; character: { $ref: { id: string } } }
          | { kind: 'interactable'; interactable: { $ref: { id: string } } };
      },
) {
  return source.kind === 'archetype'
    ? {
        kind: 'archetype' as const,
        archetype: { kind: 'archetype' as const, id: source.archetype.$ref.id },
      }
    : { kind: source.kind, instance: compileGameplayInstanceRef(source.instance) };
}

function compileInteractionSubject(
  subject: Extract<SceneStepData, { type: 'call-interaction' }>['bindings'][number]['subject'],
) {
  if (subject.kind === 'character')
    return {
      kind: 'character' as const,
      character: { kind: 'character' as const, id: subject.character.$ref.id },
    };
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
            room: { kind: 'room' as const, id: subject.feature.room.$ref.id },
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

function compileSceneStep(
  project: AuthoringProject,
  sceneId: string,
  step: Exclude<SceneStepData, { type: 'comment' }>,
): SceneProgram['events'][number]['instruction'] {
  const base = common(step);
  switch (step.type) {
    case 'set-background':
      return {
        ...base,
        kind: 'set-background',
        owner: step.owner,
        asset: assetRef(step.asset),
        ...compileMaterialApplication(step.materialApplication),
        color: step.color,
        fit: step.fit,
        transition: step.transition,
        durationMs: step.durationMs,
        waitForCompletion: step.waitForCompletion,
        skippable: step.skippable,
      };
    case 'actor-cue':
      return {
        ...base,
        kind: 'actor-cue',
        owner: step.owner,
        slotId: step.slotId,
        character: characterRef(step.character)!,
        action: step.action,
        profileId: step.profileId ?? null,
        poseId: step.poseId,
        expressionId: step.expressionId,
        appearanceId: step.appearanceId ?? null,
        position: step.position,
        offset: { ...step.offset },
        scale: step.scale,
        transition: step.transition,
        durationMs: step.durationMs,
        waitForCompletion: step.waitForCompletion,
        skippable: step.skippable,
      };
    case 'call-scene':
      return {
        ...base,
        kind: 'call-scene',
        scene: { kind: 'scene', id: step.scene.$ref.id },
        inputs: step.inputs.map((binding) => ({ ...binding })),
        autosaveSafePoint: step.autosaveSafePoint,
      };
    case 'start-detached-scene':
      return {
        ...base,
        kind: 'start-detached-scene',
        scene: { kind: 'scene', id: step.scene.$ref.id },
        inputs: step.inputs.map((binding) => ({ ...binding })),
        owner: step.owner,
        autosaveSafePoint: step.autosaveSafePoint,
      };
    case 'call-dialogue':
      return {
        ...base,
        kind: 'call-dialogue',
        dialogue: { kind: 'dialogue', id: step.dialogue.$ref.id },
        startBlockId: step.startBlockId,
        autosaveSafePoint: step.autosaveSafePoint,
      };
    case 'resume-dialogue':
      return {
        ...base,
        kind: 'resume-dialogue',
        autosaveSafePoint: step.autosaveSafePoint,
      };
    case 'show-text':
      return {
        ...base,
        kind: 'show-text',
        ...(step.seenTracking === undefined ? {} : { seenTracking: step.seenTracking }),
        ...(step.seenKey === undefined ? {} : { seenKey: step.seenKey }),
        text: compileText(project, step.text, `/scenes/${sceneId}/data/events/@${step.id}/text`),
        speaker: characterRef(step.speaker),
        wait: step.wait,
        autosaveSafePoint: step.autosaveSafePoint,
      };
    case 'audio-cue':
      return {
        ...base,
        kind: 'audio-cue',
        owner: step.owner,
        asset: assetRef(step.asset),
        purpose: step.purpose,
        action: step.action,
        lifetime: step.lifetime,
        pausePolicy: step.pausePolicy,
        gain: step.gain,
        pan: step.pan,
        panSource:
          step.panSource?.kind === 'room-anchor'
            ? {
                kind: 'room-anchor' as const,
                room: { kind: 'room' as const, id: step.panSource.room.$ref.id },
                anchorId: step.panSource.anchorId,
              }
            : step.panSource
              ? { kind: 'scene-actor' as const, slotId: step.panSource.slotId }
              : null,
        fadeMs: step.fadeMs,
        waitForCompletion: step.waitForCompletion,
        causality: step.causality,
        synchronized: step.synchronized,
        skipBehavior: step.skipBehavior,
        instanceId: step.instanceId,
        replacementGroup: step.replacementGroup,
        ...(step.loopRange !== undefined ? { loopRange: step.loopRange } : {}),
        ...(step.startMs !== undefined ? { startMs: step.startMs } : {}),
        ...(step.speaker
          ? { speaker: { kind: 'character' as const, id: step.speaker.$ref.id } }
          : {}),
        ...(step.speechSync === false ? { speechSync: false } : {}),
        ...(step.purpose === 'voice' && step.duck === false ? { duck: false } : {}),
      };
    case 'audio-filter': {
      return {
        ...base,
        kind: 'audio-filter' as const,
        owner: step.owner,
        ...compileAudioFilterMutation(step),
      };
    }
    case 'set-variable':
      return {
        ...base,
        kind: 'gameplay-effect-batch',
        operations: [
          {
            id: step.id,
            kind: 'set-global-property',
            property: { kind: 'property', id: step.variable.$ref.id },
            value: step.value,
          },
        ],
      };
    case 'gameplay-effect-batch':
      return {
        ...base,
        kind: 'gameplay-effect-batch',
        operations: step.operations.map((command) =>
          compileGameplayCommand(
            project,
            command,
            `/scenes/${sceneId}/data/events/@${step.id}/operations/@${command.id}`,
          ),
        ),
      };
    case 'runtime-world-transaction':
      return {
        ...base,
        kind: 'runtime-world-transaction',
        operations: step.operations.map((operation) => {
          switch (operation.kind) {
            case 'create-room':
              return {
                kind: 'create-room' as const,
                source: compileConfigurationSource(operation.source),
              };
            case 'create-character':
              return {
                kind: 'create-character' as const,
                source: compileConfigurationSource(operation.source),
                location: compileCharacterLocation(operation.location),
                enabled: operation.enabled,
                visible: operation.visible,
              };
            case 'create-interactable':
              return {
                kind: 'create-interactable' as const,
                definition: {
                  kind: 'interactable-definition' as const,
                  id: operation.definition.$ref.id,
                },
                quantity: operation.quantity,
                location: compileInteractableLocation(operation.location),
                enabled: operation.enabled,
                visible: operation.visible,
                roomPresentation: operation.roomPresentation,
              };
            case 'replace-configuration':
              return {
                kind: 'replace-configuration' as const,
                instance: compileGameplayInstanceRef(operation.instance),
                source: compileConfigurationSource(operation.source),
              };
            case 'clear-configuration':
              return {
                kind: 'clear-configuration' as const,
                instance: compileGameplayInstanceRef(operation.instance),
              };
            case 'retarget-room-exit':
              return {
                kind: 'retarget-room-exit' as const,
                room: { kind: 'room' as const, id: operation.room.$ref.id },
                exitId: operation.exitId,
                target: { kind: 'room' as const, id: operation.target.$ref.id },
              };
            case 'destroy-instance':
              return {
                kind: 'destroy-instance' as const,
                instance: compileGameplayInstanceRef(operation.instance),
              };
          }
        }),
      };
    case 'directed-room-change':
      return {
        ...base,
        kind: 'directed-room-change',
        room: { kind: 'room', id: step.room.$ref.id },
      };
    case 'navigation-attempt':
      return {
        ...base,
        kind: 'navigation-attempt',
        room: { kind: 'room', id: step.room.$ref.id },
        exitId: step.exitId,
      };
    case 'call-interaction':
      return {
        ...base,
        kind: 'call-interaction',
        verb: { kind: 'verb', id: step.verb.$ref.id },
        bindings: step.bindings.map((binding) => ({
          slotId: binding.slotId,
          subject: compileInteractionSubject(binding.subject),
        })),
      };
    case 'run-lua':
      return {
        ...base,
        kind: 'run-lua',
        source: step.source,
        mayYield: step.mayYield,
        autosaveSafePoint: step.autosaveSafePoint,
      };
    case 'wait':
      switch (step.waitKind) {
        case 'duration':
          return {
            ...base,
            kind: 'wait-duration',
            durationMs: step.durationMs,
            skippable: step.skippable,
          };
        case 'input':
          return { ...base, kind: 'wait-input', skippable: step.skippable };
        case 'condition':
          return {
            ...base,
            kind: 'wait-condition',
            waitCondition: compileCondition(step.waitCondition),
            skippable: step.skippable,
          };
        case 'operation':
          return {
            ...base,
            kind: 'wait-operation',
            eventId: step.eventId,
            skippable: step.skippable,
          };
        case 'audio':
          return { ...base, kind: 'wait-audio', eventId: step.eventId, skippable: step.skippable };
        case 'layout-signal':
          return {
            ...base,
            kind: 'wait-layout-signal',
            owner: step.owner,
            slot: step.slot,
            signalId: step.signalId,
            skippable: step.skippable,
          };
        case 'composition-signal':
          return {
            ...base,
            kind: 'wait-composition-signal',
            owner: step.owner,
            signalId: step.signalId,
            skippable: step.skippable,
            target:
              step.target.kind === 'instance'
                ? step.target
                : {
                    kind: 'composition',
                    composition: { kind: 'composition', id: step.target.composition.$ref.id },
                  },
          };
      }
    case 'conditional-branch':
      return {
        ...base,
        kind: 'conditional-branch',
        branches: step.branches.map((branch) => ({
          id: branch.id,
          condition: compileCondition(branch.condition),
          targetInstructionId: branch.targetStepId,
        })),
        fallbackInstructionId: step.fallbackStepId,
      };
    case 'choice':
      return {
        ...base,
        kind: 'choice',
        prompt: step.prompt
          ? compileText(project, step.prompt, `/scenes/${sceneId}/data/events/@${step.id}/prompt`)
          : null,
        options: step.options.map((option) => ({
          id: option.id,
          ...(option.seenTracking === undefined ? {} : { seenTracking: option.seenTracking }),
          ...(option.seenKey === undefined ? {} : { seenKey: option.seenKey }),
          label: compileText(
            project,
            option.label,
            `/scenes/${sceneId}/data/events/@${step.id}/options/@${option.id}/label`,
          ),
          ...(option.condition === undefined
            ? {}
            : { condition: compileCondition(option.condition) }),
          effects: option.effects.map((command) =>
            compileGameplayCommand(
              project,
              command,
              `/scenes/${sceneId}/data/events/@${step.id}/options/@${option.id}/effects/@${command.id}`,
            ),
          ),
          targetInstructionId: option.targetStepId,
        })),
        autosaveSafePoint: step.autosaveSafePoint,
      };
    case 'set-layout':
      return {
        ...base,
        kind: 'set-layout',
        owner: step.owner,
        layout: layoutRef(step.layout),
        action: step.action,
        ...(step.scaleOverrides ? { scaleOverrides: { ...step.scaleOverrides } } : {}),
        slot: step.slot,
        transition: step.transition,
        durationMs: step.durationMs,
        waitForCompletion: step.waitForCompletion,
        skippable: step.skippable,
      };
    case 'mount-stage': {
      return {
        ...base,
        kind: 'mount-stage',
        owner: step.owner,
        slotId: step.slotId,
        stage: { kind: 'stage', id: step.stage.$ref.id },
        ...(step.order === undefined ? {} : { order: step.order }),
        ...(step.bounds === undefined ? {} : { bounds: step.bounds }),
        ...(step.visible === undefined ? {} : { visible: step.visible }),
        ...(step.admitsInput === undefined ? {} : { admitsInput: step.admitsInput }),
        ...(step.duringModalActivity === undefined
          ? {}
          : {
              duringModalActivity: step.duringModalActivity,
            }),
      };
    }
    case 'unmount-stage':
      return { ...base, kind: 'unmount-stage', owner: step.owner, slotId: step.slotId };
    case 'run-stage-activity':
      return {
        ...base,
        kind: 'run-stage-activity',
        stage: { kind: 'stage', id: step.stage.$ref.id },
        ...(step.bounds === undefined ? {} : { bounds: step.bounds }),
        inputs: Object.fromEntries(
          Object.entries(step.inputs).map(([name, source]) => [
            name,
            'literal' in source
              ? { literal: lowerCompositionValue(source.literal) }
              : 'globalProperty' in source
                ? {
                    globalProperty: {
                      kind: 'property' as const,
                      id: source.globalProperty.$ref.id,
                    },
                  }
                : source,
          ]),
        ),
        outcomes: Object.fromEntries(
          Object.entries(step.outcomes).map(([name, branch]) => [
            name,
            {
              targetInstructionId: branch.targetStepId,
              ...(branch.payloadProperty
                ? {
                    payloadProperty: {
                      kind: 'property' as const,
                      id: branch.payloadProperty.$ref.id,
                    },
                  }
                : {}),
            },
          ]),
        ),
        ...(step.onCancel === undefined ? {} : { onCancel: step.onCancel }),
        ...(step.onFault === undefined ? {} : { onFault: step.onFault }),
      };
    case 'material-parameter':
      return {
        ...base,
        kind: 'material-parameter',
        owner: step.owner,
        target: { ...step.target },
        material: materialRef(step.material)!,
        parameter: step.parameter,
        value: compileMaterialParameterValue(
          project,
          step.material.$ref.id,
          step.parameter,
          step.value,
        ),
        transition: step.transition,
        durationMs: step.durationMs,
        easing: step.easing,
        clock: step.clock,
        waitForCompletion: step.waitForCompletion,
        skippable: step.skippable,
      };
    case 'postprocess-effect':
      return {
        ...base,
        kind: 'postprocess-effect',
        owner: step.owner,
        action: step.action,
        instanceId: step.instanceId,
        ...compileMaterialApplication(step.materialApplication),
        scope: step.scope,
        order: step.order,
        clock: step.clock,
      };
    case 'model-playback': {
      return {
        ...base,
        kind: 'model-playback',
        owner: step.owner,
        target: {
          slotId: step.target.slotId,
          address: {
            compositionInstances: step.target.address.compositionInstances.map((segment) => [
              ...segment,
            ]),
            terminal: [...step.target.address.terminal],
          },
        },
        action: step.action,
        ...(step.clip !== undefined ? { clip: step.clip } : {}),
        ...(step.loopMode !== undefined ? { loopMode: step.loopMode } : {}),
        ...(step.clock !== undefined ? { clock: step.clock } : {}),
        ...(step.rate !== undefined ? { rate: step.rate } : {}),
        ...(step.paused !== undefined ? { paused: step.paused } : {}),
        ...(step.replace !== undefined ? { replace: step.replace } : {}),
        ...(step.seconds !== undefined ? { seconds: step.seconds } : {}),
        ...(step.node !== undefined ? { node: step.node } : {}),
        ...(step.transform !== undefined ? { transform: step.transform } : {}),
        ...(step.additive !== undefined ? { additive: step.additive } : {}),
        ...(step.layer !== undefined ? { layer: step.layer } : {}),
        ...(step.mode !== undefined ? { mode: step.mode } : {}),
        ...(step.weight !== undefined ? { weight: step.weight } : {}),
        ...(step.mask !== undefined ? { mask: step.mask } : {}),
        ...(step.morphTarget !== undefined ? { morphTarget: step.morphTarget } : {}),
        ...(step.morphWeight !== undefined ? { morphWeight: step.morphWeight } : {}),
        ...(step.fadeMs !== undefined && step.fadeMs !== 0 ? { fadeMs: step.fadeMs } : {}),
        ...(step.visible !== undefined ? { visible: step.visible } : {}),
      };
    }
    case 'set-stage-light':
      return {
        ...base,
        kind: 'set-stage-light',
        owner: step.owner,
        target: step.target,
        patch: step.patch,
      };
    case 'set-composition-inputs': {
      const kinds = {
        assets: 'asset',
        animations: 'animation',
        materials: 'material',
        'motion-tracks': 'motion-track',
      } as const;
      return {
        ...base,
        kind: 'set-composition-inputs',
        owner: step.owner,
        target: step.target,
        set: Object.fromEntries(
          Object.entries(step.set).map(([name, value]) => [
            name,
            typeof value === 'object' && !Array.isArray(value) && '$ref' in value
              ? { kind: kinds[value.$ref.collection], id: value.$ref.id }
              : value,
          ]),
        ),
        clear: step.clear,
        resetAll: step.resetAll,
      };
    }
    case 'stage-motion': {
      const target = {
        slotId: step.target.slotId,
        address: {
          compositionInstances: step.target.address.compositionInstances.map((segment) => [
            ...segment,
          ]),
          terminal: [...step.target.address.terminal],
        },
      };
      const lowerTrack = (
        track: { kind: 'record'; track: { $ref: { id: string } } } | { kind: 'inline'; id: string },
      ) =>
        track.kind === 'record'
          ? { kind: 'record' as const, id: track.track.$ref.id }
          : { kind: 'inline' as const, id: track.id };
      if (step.mode === 'ambient') {
        return {
          ...base,
          kind: 'stage-motion',
          owner: step.owner,
          target,
          mode: 'ambient',
          action: step.action,
          track: step.track ? lowerTrack(step.track) : null,
          enabled: step.enabled,
          playbackRate: step.playbackRate,
        };
      }
      return {
        ...base,
        kind: 'stage-motion',
        owner: step.owner,
        target,
        mode: 'once',
        track: lowerTrack(step.track),
        persistence: step.persistence,
        await: step.await,
        skippable: step.skippable,
        clock: step.clock,
        playbackRate: step.playbackRate,
      };
    }
    case 'transition-group':
      return {
        ...base,
        kind: 'transition-group',
        owner: step.owner,
        transitionKind: step.transitionKind,
        durationMs: step.durationMs,
        color: step.color,
        waitForCompletion: step.waitForCompletion,
        skippable: step.skippable,
        children: step.children.map(compileTransitionGroupChild),
      };
  }
}

export function lowerSceneAndRoomPrograms(
  project: AuthoringProject,
  shared: CompiledProjectSharedDraft,
): SceneRoomLoweringResult {
  const diagnostics: ProgramLoweringDiagnostic[] = [];
  const scenes: WireDefinitions['scenes'] = [];
  for (const scene of shared.definitions.scenes) {
    const data = parseSceneData(project.scenes[scene.id]?.data);
    if (!data) {
      diagnostics.push({
        code: 'COMPILER_SCENE_DATA_MISSING',
        path: `/scenes/${scene.id}/data`,
        message: 'Validated Scene data could not be lowered.',
      });
      continue;
    }
    const executableIds = new Set(
      data.events.filter((step) => step.type !== 'comment' && step.enabled).map((step) => step.id),
    );
    data.events.forEach((step, index) => {
      if (step.type === 'comment' || !step.enabled) return;
      const targets =
        step.type === 'conditional-branch'
          ? [...step.branches.map((branch) => branch.targetStepId), step.fallbackStepId]
          : step.type === 'choice'
            ? step.options.map((option) => option.targetStepId)
            : [];
      targets.forEach((target) => {
        if (!executableIds.has(target))
          diagnostics.push({
            code: 'COMPILER_SCENE_TARGET_NOT_EXECUTABLE',
            path: `/scenes/${scene.id}/data/events/${index}`,
            message: `Scene target '${target}' does not name an enabled runtime instruction.`,
          });
      });
      if (step.type === 'actor-cue') {
        const character = project.characters[step.character.$ref.id];
        const characterData = parseCharacterData(character?.data);
        const profileId = step.profileId ?? characterData?.defaults.profileId;
        const profile = characterData?.profiles.find((candidate) => candidate.id === profileId);
        const poses = profile?.poses ?? [];
        const expressions = characterData?.expressions ?? [];
        if (
          step.poseId &&
          !poses.some(
            (pose) =>
              typeof pose === 'object' && pose !== null && 'id' in pose && pose.id === step.poseId,
          )
        )
          diagnostics.push({
            code: 'COMPILER_SCENE_POSE_MISSING',
            path: `/scenes/${scene.id}/data/events/${index}/poseId`,
            message: `Pose '${step.poseId}' does not exist on Character '${step.character.$ref.id}'.`,
          });
        if (
          step.expressionId &&
          !expressions.some(
            (expression) =>
              typeof expression === 'object' &&
              expression !== null &&
              'id' in expression &&
              expression.id === step.expressionId,
          )
        )
          diagnostics.push({
            code: 'COMPILER_SCENE_EXPRESSION_MISSING',
            path: `/scenes/${scene.id}/data/events/${index}/expressionId`,
            message: `Expression '${step.expressionId}' does not exist on Character '${step.character.$ref.id}'.`,
          });
      }
      if (step.type === 'transition-group') {
        step.children.forEach((child, childIndex) => {
          if (child.type !== 'actor-cue') return;
          const character = project.characters[child.character.$ref.id];
          const characterData = parseCharacterData(character?.data);
          const profileId = child.profileId ?? characterData?.defaults.profileId;
          const profile = characterData?.profiles.find((candidate) => candidate.id === profileId);
          const poses = profile?.poses ?? [];
          const expressions = characterData?.expressions ?? [];
          if (
            child.poseId &&
            !poses.some(
              (pose) =>
                typeof pose === 'object' &&
                pose !== null &&
                'id' in pose &&
                pose.id === child.poseId,
            )
          )
            diagnostics.push({
              code: 'COMPILER_SCENE_TRANSITION_GROUP_POSE_MISSING',
              path: `/scenes/${scene.id}/data/events/${index}/children/${childIndex}/poseId`,
              message: `Pose '${child.poseId}' does not exist on Character '${child.character.$ref.id}'.`,
            });
          if (
            child.expressionId &&
            !expressions.some(
              (expression) =>
                typeof expression === 'object' &&
                expression !== null &&
                'id' in expression &&
                expression.id === child.expressionId,
            )
          )
            diagnostics.push({
              code: 'COMPILER_SCENE_TRANSITION_GROUP_EXPRESSION_MISSING',
              path: `/scenes/${scene.id}/data/events/${index}/children/${childIndex}/expressionId`,
              message: `Expression '${child.expressionId}' does not exist on Character '${child.character.$ref.id}'.`,
            });
        });
      }
      if (step.type === 'call-dialogue' && step.startBlockId) {
        const dialogue = project.dialogues[step.dialogue.$ref.id];
        const dialogueData = dialogue?.data;
        const blocks =
          dialogueData &&
          typeof dialogueData === 'object' &&
          'blocks' in dialogueData &&
          Array.isArray(dialogueData.blocks)
            ? dialogueData.blocks
            : [];
        if (
          !blocks.some(
            (block) =>
              typeof block === 'object' &&
              block !== null &&
              'id' in block &&
              block.id === step.startBlockId,
          )
        )
          diagnostics.push({
            code: 'COMPILER_SCENE_DIALOGUE_BLOCK_MISSING',
            path: `/scenes/${scene.id}/data/events/${index}/startBlockId`,
            message: `Dialogue block '${step.startBlockId}' does not exist in Dialogue '${step.dialogue.$ref.id}'.`,
          });
      }
    });
    scenes.push({
      ...scene,
      program: {
        events: data.events
          .filter(
            (step): step is Exclude<SceneStepData, { type: 'comment' }> =>
              step.type !== 'comment' && step.enabled,
          )
          .map((step) => ({
            id: step.id,
            timeline: { ...step.timeline },
            completionDependencies: [...step.completionDependencies],
            ...(step.blockRollback === undefined ? {} : { blockRollback: step.blockRollback }),
            instruction: compileSceneStep(project, scene.id, step),
          })),
      },
      terminal: compileSceneTerminal(data.terminal),
    });
  }

  const rooms: WireDefinitions['rooms'] = shared.definitions.rooms.map((room) => {
    const data = parseRoomData(project.rooms[room.id]?.data);
    if (!data) return room;
    return {
      ...room,
      exits: room.exits.map((exit) => ({
        ...exit,
        onRejected:
          data.exits
            .find((candidate) => candidate.id === exit.id)
            ?.onRejected.map((command) =>
              compileGameplayCommand(
                project,
                command,
                `/rooms/${room.id}/data/exits/@${exit.id}/onRejected/@${command.id}`,
              ),
            ) ?? [],
      })),
      lifecycle: {
        ...room.lifecycle,
        beforeEnter: data.lifecycle.beforeEnter.map((command) =>
          compileGameplayCommand(
            project,
            command,
            `/rooms/${room.id}/data/lifecycle/beforeEnter/@${command.id}`,
          ),
        ),
        afterEnter: data.lifecycle.afterEnter.map((command) =>
          compileGameplayCommand(
            project,
            command,
            `/rooms/${room.id}/data/lifecycle/afterEnter/@${command.id}`,
          ),
        ),
        beforeLeave: data.lifecycle.beforeLeave.map((command) =>
          compileGameplayCommand(
            project,
            command,
            `/rooms/${room.id}/data/lifecycle/beforeLeave/@${command.id}`,
          ),
        ),
        afterLeave: data.lifecycle.afterLeave.map((command) =>
          compileGameplayCommand(
            project,
            command,
            `/rooms/${room.id}/data/lifecycle/afterLeave/@${command.id}`,
          ),
        ),
        onEnterRejected: data.lifecycle.onEnterRejected.map((command) =>
          compileGameplayCommand(
            project,
            command,
            `/rooms/${room.id}/data/lifecycle/onEnterRejected/@${command.id}`,
          ),
        ),
        onLeaveRejected: data.lifecycle.onLeaveRejected.map((command) =>
          compileGameplayCommand(
            project,
            command,
            `/rooms/${room.id}/data/lifecycle/onLeaveRejected/@${command.id}`,
          ),
        ),
      },
    };
  });

  const archetypes = shared.archetypes.map((archetype) => {
    if (archetype.instanceKind !== 'room') return archetype;
    const data = parseRoomData(resolveArchetypeConfiguration(project, archetype.id)?.data);
    if (!data) return archetype;
    return {
      ...archetype,
      configuration: {
        ...archetype.configuration,
        exits: archetype.configuration.exits.map((exit) => ({
          ...exit,
          onRejected:
            data.exits
              .find((candidate) => candidate.id === exit.id)
              ?.onRejected.map((command) =>
                compileGameplayCommand(
                  project,
                  command,
                  `/archetypes/${archetype.id}/configuration/exits/@${exit.id}/onRejected/@${command.id}`,
                ),
              ) ?? [],
        })),
        lifecycle: {
          ...archetype.configuration.lifecycle,
          beforeEnter: data.lifecycle.beforeEnter.map((command) =>
            compileGameplayCommand(
              project,
              command,
              `/archetypes/${archetype.id}/configuration/lifecycle/beforeEnter/@${command.id}`,
            ),
          ),
          afterEnter: data.lifecycle.afterEnter.map((command) =>
            compileGameplayCommand(
              project,
              command,
              `/archetypes/${archetype.id}/configuration/lifecycle/afterEnter/@${command.id}`,
            ),
          ),
          beforeLeave: data.lifecycle.beforeLeave.map((command) =>
            compileGameplayCommand(
              project,
              command,
              `/archetypes/${archetype.id}/configuration/lifecycle/beforeLeave/@${command.id}`,
            ),
          ),
          afterLeave: data.lifecycle.afterLeave.map((command) =>
            compileGameplayCommand(
              project,
              command,
              `/archetypes/${archetype.id}/configuration/lifecycle/afterLeave/@${command.id}`,
            ),
          ),
          onEnterRejected: data.lifecycle.onEnterRejected.map((command) =>
            compileGameplayCommand(
              project,
              command,
              `/archetypes/${archetype.id}/configuration/lifecycle/onEnterRejected/@${command.id}`,
            ),
          ),
          onLeaveRejected: data.lifecycle.onLeaveRejected.map((command) =>
            compileGameplayCommand(
              project,
              command,
              `/archetypes/${archetype.id}/configuration/lifecycle/onLeaveRejected/@${command.id}`,
            ),
          ),
        },
      },
    };
  });

  if (diagnostics.length > 0) return { diagnostics };
  return {
    diagnostics,
    draft: { ...shared, archetypes, definitions: { ...shared.definitions, rooms, scenes } },
  };
}
