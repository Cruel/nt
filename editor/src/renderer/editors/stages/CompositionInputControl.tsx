import { useState } from 'react';
import type { z } from 'zod';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { compositionSchemas } from '../../../shared/project-schema/authoring-composition-contract';

export type CompositionValue = z.infer<typeof compositionSchemas.values>[string];
export type CompositionInput = z.infer<typeof compositionSchemas.inputs>[string];

export function CompositionInputControl({
  name,
  declaration,
  value,
  project,
  onValue,
  disabled = false,
}: {
  name: string;
  declaration: CompositionInput;
  value: CompositionValue;
  project: AuthoringProject;
  onValue: (value: CompositionValue) => void;
  disabled?: boolean;
}) {
  const label = declaration.label ?? name;
  const [draft, setDraft] = useState<string | null>(null);
  const [invalid, setInvalid] = useState(false);
  const type = declaration.type;
  const resourceCollection =
    type === 'asset'
      ? 'assets'
      : type === 'animation'
        ? 'animations'
        : type === 'material'
          ? 'materials'
          : type === 'motion-track'
            ? 'motion-tracks'
            : null;
  const options = resourceCollection
    ? Object.values(project[resourceCollection])
        .filter(
          (record) =>
            type !== 'asset' ||
            declaration.allowedKinds?.includes(
              record.data.kind as NonNullable<CompositionInput['allowedKinds']>[number],
            ),
        )
        .sort((a, b) => a.label.localeCompare(b.label))
    : [];
  const numeric = type === 'number' || type === 'integer';
  const vector = type === 'vec2' || type === 'vec3';
  const textValue = Array.isArray(value)
    ? value.join(', ')
    : typeof value === 'object'
      ? 'kind' in value
        ? value.id
        : value.$ref.id
      : String(value);
  function commitText(text: string) {
    let next: CompositionValue = text;
    if (numeric) {
      next = text.trim() ? Number(text) : NaN;
      if (!Number.isFinite(next) || (type === 'integer' && !Number.isSafeInteger(next))) {
        setInvalid(true);
        return;
      }
    } else if (vector) {
      const parts = text.split(',').map((part) => (part.trim() ? Number(part) : NaN));
      if (parts.length !== (type === 'vec2' ? 2 : 3) || !parts.every(Number.isFinite)) {
        setInvalid(true);
        return;
      }
      next = parts as [number, number] | [number, number, number];
    } else if (type === 'color' && !/^#[0-9a-f]{6}([0-9a-f]{2})?$/iu.test(text)) {
      setInvalid(true);
      return;
    }
    setInvalid(false);
    setDraft(null);
    if (JSON.stringify(next) !== JSON.stringify(value)) onValue(next);
  }
  return (
    <div className="min-w-0 space-y-1">
      <label className="block text-xs">
        <span className="block text-muted-foreground">{label}</span>
        {type === 'boolean' ? (
          <input
            aria-label={label}
            type="checkbox"
            checked={value === true}
            disabled={disabled}
            onChange={(event) => onValue(event.currentTarget.checked)}
          />
        ) : resourceCollection || type === 'enum' || type === 'text-style' ? (
          <select
            aria-label={label}
            className="w-full rounded border bg-background"
            disabled={disabled}
            value={textValue}
            onChange={(event) =>
              onValue(
                resourceCollection
                  ? { $ref: { collection: resourceCollection, id: event.currentTarget.value } }
                  : type === 'text-style'
                    ? { kind: 'text-style', id: event.currentTarget.value }
                    : event.currentTarget.value,
              )
            }
          >
            {resourceCollection
              ? options.map((record) => (
                  <option key={record.id} value={record.id}>
                    {record.label}
                  </option>
                ))
              : (type === 'text-style' ? declaration.allowedStyles : declaration.values)?.map(
                  (option) => <option key={option}>{option}</option>,
                )}
          </select>
        ) : (
          <input
            aria-label={label}
            className="w-full rounded border bg-background px-1 py-0.5"
            type={numeric ? 'number' : 'text'}
            min={numeric ? declaration.min : undefined}
            max={numeric ? declaration.max : undefined}
            step={numeric ? (declaration.step ?? (type === 'integer' ? 1 : 'any')) : undefined}
            disabled={disabled}
            aria-invalid={invalid}
            value={draft ?? textValue}
            onChange={(event) => {
              setDraft(event.currentTarget.value);
              setInvalid(false);
            }}
            onBlur={(event) => {
              if (draft !== null) commitText(event.currentTarget.value);
            }}
            onKeyDown={(event) => {
              if (event.key === 'Enter') event.currentTarget.blur();
              if (event.key === 'Escape') {
                setDraft(null);
                setInvalid(false);
              }
            }}
          />
        )}
      </label>
    </div>
  );
}
