import type { StageNodeData } from './project-schema/authoring-spatial';
import type { StageNodeWire } from './project-schema/compiled-project';

type AuthoredCompositionValue = NonNullable<StageNodeData['inputs']>[string];
type CompiledCompositionValue = NonNullable<StageNodeWire['inputs']>[string];

// Focused preview commands need only the individual input's wire representation.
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
