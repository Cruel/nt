import type { StageTransientScrubController } from '@/preview/use-stage-transient-scrub';

type KeyOfUnion<T> = T extends unknown ? keyof T & string : never;
type FieldOfUnion<T, K extends string> = T extends unknown
  ? K extends keyof T
    ? NonNullable<T[K]>
    : never
  : never;

/** What a control needs to edit one value live. It says nothing about the kind of control. */
export interface LiveField<V> {
  value: V;
  disabled: boolean;
  onScrub?: (next: V) => void;
  onScrubCancel?: () => void;
  /** Resolves to `false` if the edit was rejected. */
  onCommit: (next: V) => Promise<boolean>;
}

/**
 * Edits the fields of one attachment, such as `/light`. A drag only previews its value, and the
 * release saves it as one undo step. The preview patch uses the compiled field, so an attachment
 * whose compiled form differs from its authored form must convert it first.
 */
export function liveFields<T extends object>({
  path,
  data,
  disabled,
  transientScrub,
  onCommit,
}: {
  /** Empty for fields of the node itself. */
  path: '' | `/${string}`;
  data: T;
  disabled: boolean;
  transientScrub: StageTransientScrubController | undefined;
  onCommit: (next: T | undefined, patch: Partial<T>) => Promise<boolean>;
}) {
  const commit = async (next: T | undefined, change: Partial<T> = next ?? {}): Promise<boolean> => {
    if (disabled) return false;
    transientScrub?.markCommitted(true);
    const ok = await onCommit(next, change);
    if (!ok) transientScrub?.cancel();
    return ok;
  };
  const patch = (next: Partial<T>) => commit({ ...data, ...next }, next);

  const field = <K extends KeyOfUnion<T>>(
    key: K,
    fallback: FieldOfUnion<T, K>,
  ): LiveField<FieldOfUnion<T, K>> => {
    const current = (data as Record<string, unknown>)[key] as FieldOfUnion<T, K> | undefined;
    return {
      value: current ?? fallback,
      disabled,
      onScrub: transientScrub
        ? (value) => {
            if (disabled) return;
            const op = current === undefined ? 'add' : 'replace';
            transientScrub.previewOps([{ op, path: `${path}/${key}`, value }]);
          }
        : undefined,
      onScrubCancel: transientScrub ? () => transientScrub.cancel() : undefined,
      onCommit: (value) => patch({ [key]: value } as unknown as Partial<T>),
    };
  };

  return { field, patch, commit };
}

/** Edits one member of a live rectangle, vector or pair, and keeps the others. */
export function liveMember<V extends object, K extends keyof V>(
  { value, onScrub, onCommit, ...rest }: LiveField<V>,
  key: K,
): LiveField<V[K]> {
  const replace = (next: V[K]): V => {
    const copy = (Array.isArray(value) ? [...value] : { ...value }) as V;
    copy[key] = next;
    return copy;
  };
  return {
    ...rest,
    value: value[key],
    onScrub: onScrub ? (next) => onScrub(replace(next)) : undefined,
    onCommit: (next) => onCommit(replace(next)),
  };
}
