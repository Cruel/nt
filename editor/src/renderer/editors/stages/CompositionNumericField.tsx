import type { CompositionInput, CompositionValue } from './CompositionInputControl';
import { ScrubNumberField } from './inspector/ScrubNumberField';
import { VecField, type Vec3Tuple } from './inspector/VecField';
import type { ParameterValue } from './parameter-control';

export function isNumericInput(declaration: CompositionInput): boolean {
  return ['number', 'integer', 'vec2', 'vec3'].includes(declaration.type);
}

/** Scrubs one number, integer or vector input within its declared range. */
export function CompositionNumericField({
  declaration,
  label,
  value,
  disabled = false,
  readOnly = false,
  onScrub,
  onScrubCancel,
  onCommit,
}: {
  declaration: CompositionInput;
  label: string;
  value: ParameterValue;
  disabled?: boolean;
  readOnly?: boolean;
  onScrub?: (value: CompositionValue) => void;
  onScrubCancel?: () => void;
  onCommit: (value: CompositionValue) => void | Promise<unknown>;
}) {
  const integer = declaration.type === 'integer';
  const common = {
    label,
    min: declaration.min,
    max: declaration.max,
    step: declaration.step ?? (integer ? 1 : 0.1),
    precision: integer ? 0 : 6,
    disabled,
    readOnly,
    onScrubCancel,
  };
  if (typeof value === 'number')
    return <ScrubNumberField {...common} value={value} onScrub={onScrub} onCommit={onCommit} />;
  const dimensions = declaration.type === 'vec2' ? 2 : 3;
  const stored = ([x, y, z]: Vec3Tuple): CompositionValue =>
    dimensions === 2 ? [x, y] : [x, y, z];
  return (
    <VecField
      {...common}
      value={[value[0] ?? 0, value[1] ?? 0, value[2] ?? 0]}
      dimensions={dimensions}
      onScrub={onScrub && ((next) => onScrub(stored(next)))}
      onCommit={(next) => onCommit(stored(next))}
    />
  );
}
