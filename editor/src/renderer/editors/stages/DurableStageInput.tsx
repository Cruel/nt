import { useRef, useState, type ComponentProps } from 'react';
import { Input } from '@/components/ui/input';
import { buildJsonPointer } from '@/project/json-pointer';
import type { SaveUnitId } from '@/project/save-unit-types';
import {
  selectPendingInput,
  usePendingInputStore,
  withPendingInputCommit,
} from '@/workbench/pending-input-store';

export interface StageFieldScope {
  saveUnitId: SaveUnitId;
  pathParts: readonly string[];
}

/** Raw text is recovery state until the exact semantic field command is
 * acknowledged. Blur never replaces an incomplete edit with its old value. */
export function DurableStageInput({
  scope,
  field,
  value,
  code,
  validate,
  onCommit,
  disabled,
  ...props
}: Omit<ComponentProps<typeof Input>, 'type' | 'value' | 'onChange' | 'onBlur' | 'onKeyDown'> & {
  scope: StageFieldScope;
  field: readonly string[];
  value: string;
  code: string;
  validate: (raw: string) => boolean;
  onCommit: (raw: string) => Promise<boolean>;
}) {
  const owner = scope.saveUnitId;
  const path = buildJsonPointer([...scope.pathParts, ...field]);
  const pending = usePendingInputStore((state) => selectPendingInput(state, owner, path));
  const raw = pending?.value ?? value;
  const [busy, setBusy] = useState(false);
  const skipBlur = useRef(false);
  const composing = useRef(false);
  const clear = () => usePendingInputStore.getState().clearPendingInput(owner, path);
  const commit = async () => {
    if (busy || composing.current || !pending) return;
    if (raw === value) {
      clear();
      return;
    }
    if (!validate(raw)) return;
    setBusy(true);
    try {
      const accepted = await withPendingInputCommit(owner, path, raw, () => onCommit(raw));
      if (
        accepted &&
        selectPendingInput(usePendingInputStore.getState(), owner, path)?.value === raw
      )
        clear();
    } catch {
      // Preserve the exact draft for correction or explicit discard.
    } finally {
      setBusy(false);
    }
  };
  return (
    <Input
      {...props}
      type="text"
      value={raw}
      aria-invalid={!!pending && !validate(raw)}
      disabled={disabled || busy}
      onChange={(event) =>
        usePendingInputStore.getState().setPendingInput(owner, path, {
          value: event.currentTarget.value,
          diagnosticCode: code,
        })
      }
      onCompositionStart={() => {
        composing.current = true;
      }}
      onCompositionEnd={() => {
        composing.current = false;
      }}
      onBlur={() => {
        if (skipBlur.current) skipBlur.current = false;
        else void commit();
      }}
      onKeyDown={(event) => {
        if (event.key === 'Enter' && !composing.current) event.currentTarget.blur();
        if (event.key === 'Escape' && !busy) {
          skipBlur.current = true;
          clear();
          event.currentTarget.blur();
        }
      }}
    />
  );
}
