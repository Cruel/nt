import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Switch } from '@/components/ui/switch';
import { buildJsonPointer, parseJsonPointer } from '@/project/json-pointer';
import { selectPendingInput, usePendingInputStore } from '@/workbench/pending-input-store';
import { PROJECT_SETTINGS_SAVE_UNIT_ID } from '@/project/save-unit-registry';
import { isValidLayoutContractId } from '../../shared/project-schema/authoring-common';
import {
  layoutPersistableValueSchema,
  layoutStateShapeTypeValues,
  stateValueMatchesShape,
  type LayoutPersistableValue,
  type LayoutStateShapeData,
  type LayoutStateShapeType,
} from '../../shared/project-schema/authoring-layouts';

export function defaultStateShape(
  type: LayoutStateShapeType,
  withDefault = false,
): LayoutStateShapeData {
  const value: LayoutStateShapeData =
    type === 'array'
      ? { type, nullable: false, items: { type: 'string', nullable: false } }
      : type === 'object'
        ? { type, nullable: false, fields: {} }
        : { type, nullable: false };
  return withDefault ? { ...value, defaultValue: defaultValue(value) } : value;
}

function defaultValue(shape: LayoutStateShapeData): LayoutPersistableValue {
  if (shape.nullable) return null;
  switch (shape.type) {
    case 'boolean':
      return false;
    case 'integer':
    case 'number':
      return 0;
    case 'string':
      return '';
    case 'array':
      return [];
    case 'object':
      return Object.fromEntries(
        Object.entries(shape.fields)
          .filter(([, field]) => field.required)
          .map(([id, field]) => [id, defaultValue(field.shape)]),
      );
  }
}

function reconcileValue(
  shape: LayoutStateShapeData,
  previous: LayoutPersistableValue | undefined,
): LayoutPersistableValue {
  if (previous !== undefined && stateValueMatchesShape(shape, previous)) return previous;
  // Structural edits should preserve unaffected defaults rather than reset the
  // entire authored value when just one required member is added or retyped.
  if (
    shape.type === 'object' &&
    previous &&
    typeof previous === 'object' &&
    !Array.isArray(previous)
  )
    return Object.fromEntries(
      Object.entries(shape.fields)
        .filter(([id, field]) => field.required || Object.hasOwn(previous, id))
        .map(([id, field]) => [id, reconcileValue(field.shape, previous[id])]),
    );
  if (shape.type === 'array' && Array.isArray(previous))
    return previous.map((item) => reconcileValue(shape.items, item));
  return defaultValue(shape);
}

function reconcileDefault(shape: LayoutStateShapeData, required: boolean): LayoutStateShapeData {
  if (shape.defaultValue !== undefined && stateValueMatchesShape(shape, shape.defaultValue))
    return shape;
  if (required || shape.defaultValue !== undefined)
    return { ...shape, defaultValue: reconcileValue(shape, shape.defaultValue) };
  return shape;
}

export function clearShapePending(path: string) {
  usePendingInputStore.getState().clearPendingInputsByPrefix(PROJECT_SETTINGS_SAVE_UNIT_ID, path);
}

function childPath(path: string, ...segments: string[]) {
  return buildJsonPointer([...parseJsonPointer(path), ...segments]);
}

function ShapeDefaultField({
  value,
  path,
  onChange,
}: {
  value: LayoutStateShapeData;
  path: string;
  onChange: (value: LayoutPersistableValue) => void;
}) {
  const { t } = useTranslation('workspace');
  const canonical = JSON.stringify(value.defaultValue);
  const [draft, setDraft] = useState<string | null>(null);
  const pending = usePendingInputStore((state) =>
    selectPendingInput(state, PROJECT_SETTINGS_SAVE_UNIT_ID, path),
  );
  const raw = draft ?? pending?.value ?? canonical ?? '';
  let parsed: LayoutPersistableValue | undefined;
  try {
    const result = layoutPersistableValueSchema.safeParse(JSON.parse(raw));
    if (result.success && stateValueMatchesShape(value, result.data)) parsed = result.data;
  } catch {
    /* Incomplete JSON remains visible until corrected. */
  }
  return (
    <Label>
      {t('stateShape.defaultValueLabel')}
      <Input
        value={raw}
        aria-invalid={parsed === undefined}
        onChange={(event) => {
          const text = event.target.value;
          setDraft(text);
          try {
            const result = layoutPersistableValueSchema.safeParse(JSON.parse(text));
            if (result.success && stateValueMatchesShape(value, result.data)) {
              usePendingInputStore
                .getState()
                .clearPendingInput(PROJECT_SETTINGS_SAVE_UNIT_ID, path);
              onChange(result.data);
              return;
            }
          } catch {
            /* Do not submit a nonrepresentable value. */
          }
          usePendingInputStore
            .getState()
            .setPendingInput(PROJECT_SETTINGS_SAVE_UNIT_ID, path, { value: text });
        }}
        onBlur={() => setDraft(null)}
      />
      {parsed === undefined && (
        <span className="text-xs text-destructive">{t('stateShape.invalidDefault')}</span>
      )}
    </Label>
  );
}

export function StateShapeFields({
  value,
  path,
  onChange,
  requireDefault = false,
  fixedObject = false,
}: {
  value: LayoutStateShapeData;
  path: string;
  onChange: (shape: LayoutStateShapeData) => void;
  requireDefault?: boolean;
  fixedObject?: boolean;
}) {
  const { t } = useTranslation('workspace');
  const [fieldId, setFieldId] = useState('');
  const update = (next: LayoutStateShapeData) => onChange(reconcileDefault(next, requireDefault));
  return (
    <div className="space-y-2">
      {!fixedObject && (
        <>
          <Label>
            {t('stateShape.typeLabel')}
            <select
              className="w-full rounded border bg-background p-1"
              value={value.type}
              onChange={(event) => {
                clearShapePending(path);
                const next = defaultStateShape(event.target.value as LayoutStateShapeType);
                update(
                  value.defaultValue === undefined
                    ? next
                    : { ...next, defaultValue: value.defaultValue },
                );
              }}
            >
              {layoutStateShapeTypeValues.map((type) => (
                <option key={type}>{type}</option>
              ))}
            </select>
          </Label>
          <label className="flex items-center gap-2">
            <Switch
              checked={value.nullable}
              onCheckedChange={(nullable) => update({ ...value, nullable })}
            />
            {t('stateShape.nullable')}
          </label>
        </>
      )}
      {value.type === 'array' && (
        <div className="space-y-1 border-l pl-3">
          <Label>{t('stateShape.itemShape')}</Label>
          <StateShapeFields
            path={childPath(path, 'items')}
            value={value.items}
            onChange={(items) => update({ ...value, items })}
          />
        </div>
      )}
      {value.type === 'object' && (
        <div className="space-y-2 border-l pl-3">
          <div className="flex items-end gap-2">
            <Label className="flex-1">
              {t('stateShape.fieldIdLabel')}
              <Input value={fieldId} onChange={(event) => setFieldId(event.target.value)} />
            </Label>
            <Button
              variant="outline"
              disabled={!isValidLayoutContractId(fieldId) || Object.hasOwn(value.fields, fieldId)}
              onClick={() => {
                update({
                  ...value,
                  fields: {
                    ...value.fields,
                    [fieldId]: { required: true, shape: defaultStateShape('string') },
                  },
                });
                setFieldId('');
              }}
            >
              {t('stateShape.addField')}
            </Button>
          </div>
          {Object.entries(value.fields).map(([id, field]) => (
            <div key={id} className="space-y-2 rounded border p-2">
              <div className="flex items-center justify-between">
                <span>{id}</span>
                <Button
                  variant="outline"
                  size="sm"
                  onClick={() => {
                    clearShapePending(childPath(path, 'fields', id));
                    update({
                      ...value,
                      fields: Object.fromEntries(
                        Object.entries(value.fields).filter(([key]) => key !== id),
                      ),
                    });
                  }}
                >
                  {t('stateShape.removeField', { id })}
                </Button>
              </div>
              <label className="flex items-center gap-2">
                <Switch
                  checked={field.required}
                  onCheckedChange={(required) =>
                    update({ ...value, fields: { ...value.fields, [id]: { ...field, required } } })
                  }
                />
                {t('stateShape.required')}
              </label>
              <StateShapeFields
                path={childPath(path, 'fields', id, 'shape')}
                value={field.shape}
                onChange={(shape) =>
                  update({ ...value, fields: { ...value.fields, [id]: { ...field, shape } } })
                }
              />
            </div>
          ))}
        </div>
      )}
      {!requireDefault && (
        <label className="flex items-center gap-2">
          <Switch
            checked={value.defaultValue !== undefined}
            onCheckedChange={(checked) => {
              if (checked) update({ ...value, defaultValue: defaultValue(value) });
              else {
                clearShapePending(childPath(path, 'defaultValue'));
                const { defaultValue: _, ...shape } = value;
                onChange(shape);
              }
            }}
          />
          {t('stateShape.hasDefault')}
        </label>
      )}
      {value.defaultValue !== undefined && (
        <ShapeDefaultField
          key={value.type}
          path={childPath(path, 'defaultValue')}
          value={value}
          onChange={(next) => onChange({ ...value, defaultValue: next })}
        />
      )}
    </div>
  );
}
