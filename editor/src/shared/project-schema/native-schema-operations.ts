import { z } from 'zod';

export type NativeOperationKind = 'refinement' | 'overwrite' | 'transform';
export interface NativeOperationRegistration {
  readonly id: string;
  readonly kind: NativeOperationKind;
}

export const nativeOperationCatalog = {
  'animation.loop-range': 'refinement',
  'animation.source-range': 'refinement',
  'audio.loop-range': 'refinement',
  'audio.cue-timing': 'refinement',
  'audio.dialogue-binding': 'refinement',
  'audio.spatial-binding': 'refinement',
  'audio.stage-source': 'refinement',
  'audio.stage-video': 'refinement',
  'asset.attachment-path': 'refinement',
  'asset.validate': 'refinement',
  'character.blink-range': 'refinement',
  'character.blink-target': 'refinement',
  'character.viseme-binding': 'refinement',
  'character.viseme-bindings-nonempty': 'refinement',
  'editor.recovery-pointer': 'refinement',
  'export.android-profile': 'refinement',
  'export.localization-policy': 'refinement',
  'hotspot.bounds': 'refinement',
  'hotspot.motion-track': 'refinement',
  'layout.contract-input': 'refinement',
  'layout.feed-contract': 'refinement',
  'layout.hud-contract': 'refinement',
  'layout.state-shape': 'refinement',
  'localization.locale-id': 'refinement',
  'localization.lock-source': 'transform',
  'localization.pattern.plural': 'refinement',
  'localization.pattern.select': 'refinement',
  'localization.validate': 'refinement',
  'lua.dependencies.empty': 'overwrite',
  'lua.dependencies.unique': 'refinement',
  'material.application-parameter': 'refinement',
  'material.parameter-override': 'refinement',
  'material.shader-override': 'refinement',
  'material.texture-override': 'refinement',
  'project.canonical-inventory': 'refinement',
  'project.notice-extension': 'refinement',
  'project.notice-path': 'refinement',
  'property.default-unique': 'refinement',
  'profile.property-default': 'refinement',
  'property.default-value': 'refinement',
  'property.local-unique': 'refinement',
  'property.local-value': 'refinement',
  'scene.material-value': 'refinement',
  'scene.camera-lens-change': 'refinement',
  'scene.stage-camera-selection': 'refinement',
  'scene.stage-transform-change': 'refinement',
  'spatial.camera-id': 'refinement',
  'spatial.layout-surface-size': 'refinement',
  'spatial.model-node-visibility-count': 'refinement',
  'spatial.model-playback-command': 'refinement',
  'spatial.controller': 'refinement',
  'speech.sidecar': 'refinement',
  // World3D Light and Stage tone-mapping scope share the existing activity-scope
  // check; Light bounds and runtime patches have separate native refinements.
  'spatial.activity-scope': 'refinement',
  'spatial.light-bounds': 'refinement',
  'spatial.light-patch': 'refinement',
  'spatial.parameter-patch': 'refinement',
  'spatial.surface-output': 'refinement',
  // Engine3D pipeline and Model material-override fields use structural schemas.
  // Their cross-record compatibility is checked by native material/Model semantics,
  // rather than registering operations with no corresponding Zod checks.
  'string.trim': 'overwrite',
  'string.utf16-length': 'refinement',
  'trait.definition': 'refinement',
  'trait.property': 'refinement',
  'value.default': 'overwrite',
  'verb.qualified-pattern': 'refinement',
  'verb.validate': 'refinement',
  'workspace.trait-key': 'refinement',
} as const satisfies Readonly<Record<string, NativeOperationKind>>;
export type NativeOperationId = keyof typeof nativeOperationCatalog;

const registrations = new WeakMap<object, NativeOperationRegistration>();

function register(operation: object, id: NativeOperationId, kind: NativeOperationKind): void {
  if (nativeOperationCatalog[id] !== kind) throw new Error(`Unregistered native ${kind}: ${id}`);
  const prior = registrations.get(operation);
  if (prior && prior.id !== id)
    throw new Error(`Conflicting native operation: ${prior.id} / ${id}`);
  registrations.set(operation, { id, kind });
}

export function readNativeOperation(operation: object): NativeOperationRegistration | undefined {
  return registrations.get(operation);
}

export function nativeCheck<T extends z.core.$ZodCheck>(id: NativeOperationId, check: T): T {
  const kind = check._zod.def.check === 'overwrite' ? 'overwrite' : 'refinement';
  register(check, id, kind);
  return check;
}

// Preserve the exact Zod instance and its inference; only the final operation is registered.
export function nativeOperation<T extends z.ZodType>(id: NativeOperationId, schema: T): T {
  const definition = schema._zod.def;
  if (definition.type === 'pipe') {
    const output = (schema as unknown as z.ZodPipe)._zod.def.out;
    if (output._zod.def.type !== 'transform') throw new Error(`Not a transform: ${id}`);
    register(output, id, 'transform');
  } else {
    const check = definition.checks?.at(-1);
    if (!check) throw new Error(`Missing native operation: ${id}`);
    nativeCheck(id, check);
  }
  return schema;
}
