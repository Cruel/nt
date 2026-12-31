import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';

/**
 * Edits an optional Character Expression intensity. Clearing the field removes the weight, which
 * means full intensity for a selected Expression and "preserve" for a sparse update.
 */
export function ExpressionWeightField({
  value,
  placeholder = '1',
  onChange,
}: {
  value: number | undefined;
  placeholder?: string;
  onChange: (weight: number | undefined) => void;
}) {
  return (
    <Label>
      Expression weight
      <Input
        type="number"
        min={0}
        max={1}
        step={0.05}
        value={value ?? ''}
        placeholder={placeholder}
        onChange={(event) => {
          const next =
            event.currentTarget.value === '' ? undefined : Number(event.currentTarget.value);
          if (next === undefined || (next >= 0 && next <= 1)) onChange(next);
        }}
      />
    </Label>
  );
}

/** Replaces the sparse `weight` of a value, dropping the key when the weight is absent. */
export function withExpressionWeight<T extends { weight?: number | undefined }>(
  value: T,
  weight: number | undefined,
): T {
  const next = { ...value };
  delete next.weight;
  return weight === undefined ? next : { ...next, weight };
}
