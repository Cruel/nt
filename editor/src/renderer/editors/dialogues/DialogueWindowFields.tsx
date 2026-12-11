import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import {
  ProjectFieldError,
  ProjectFieldNumber,
  useProjectField,
} from '@/commands/use-project-field';
import { optionalProjectFieldCommand } from '@/commands/optional-project-field';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Switch } from '@/components/ui/switch';
import { buildJsonPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import { selectPendingInput, usePendingInputStore } from '@/workbench/pending-input-store';
import {
  isSystemLayoutCompatible,
  layoutPersistableValueSchema,
  layoutRecordRef,
  type LayoutPersistableValue,
} from '../../../shared/project-schema/authoring-layouts';
import type { DialogueData } from '../../../shared/project-schema/authoring-dialogues';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';

type WindowFields = Pick<DialogueData, 'presentationMode' | 'windowPolicy' | 'meta'>;

export function DialogueWindowFields({
  value,
  onChange,
  owner,
  metaPath,
}: {
  value: WindowFields;
  onChange: (patch: Partial<WindowFields>) => void;
  owner: string;
  metaPath: string;
}) {
  const { t } = useTranslation('workspace');
  const pending = usePendingInputStore((state) => selectPendingInput(state, owner, metaPath));
  const [editing, setEditing] = useState<string | null>(null);
  const canonical = value.meta === undefined ? '' : JSON.stringify(value.meta);
  return (
    <div className="space-y-2">
      <Label>
        {t('dialogueWindow.presentationMode')}
        <Input
          value={value.presentationMode ?? ''}
          placeholder={t('dialogueWindow.inherit')}
          onChange={(event) => onChange({ presentationMode: event.target.value || undefined })}
        />
      </Label>
      <Label>
        {t('dialogueWindow.windowPolicy')}
        <select
          className="w-full rounded border bg-background p-1"
          value={value.windowPolicy ?? ''}
          onChange={(event) =>
            onChange({
              windowPolicy: (event.target.value || undefined) as WindowFields['windowPolicy'],
            })
          }
        >
          <option value="">{t('dialogueWindow.inherit')}</option>
          <option value="replace">{t('dialogueWindow.replace')}</option>
          <option value="append">{t('dialogueWindow.append')}</option>
        </select>
      </Label>
      <Label>
        {t('dialogueWindow.metadataLabel')}
        <Input
          value={editing ?? pending?.value ?? canonical}
          placeholder={t('dialogueWindow.inherit')}
          aria-invalid={Boolean(pending)}
          onChange={(event) => {
            const raw = event.target.value;
            setEditing(raw);
            try {
              const parsed = raw.trim()
                ? layoutPersistableValueSchema.parse(JSON.parse(raw))
                : undefined;
              if (
                parsed !== undefined &&
                (parsed === null || typeof parsed !== 'object' || Array.isArray(parsed))
              )
                throw new Error('Expected an object.');
              usePendingInputStore.getState().clearPendingInput(owner, metaPath);
              onChange({ meta: parsed as Record<string, LayoutPersistableValue> | undefined });
            } catch {
              usePendingInputStore.getState().setPendingInput(owner, metaPath, { value: raw });
            }
          }}
          onBlur={() => setEditing(null)}
        />
        {pending && (
          <span className="text-xs text-destructive">{t('dialogueWindow.invalidMetadata')}</span>
        )}
      </Label>
    </div>
  );
}

export function DialogueSettingsFields({
  project,
  dialogueId,
  tabId,
  data,
}: {
  project: AuthoringProject;
  dialogueId: string;
  tabId: string;
  data: DialogueData;
}) {
  const { t } = useTranslation('workspace');
  const saveUnitId = recordSaveUnitId('dialogues', dialogueId);
  const path = (field: string) => buildJsonPointer(['dialogues', dialogueId, 'data', field]);
  const options = (field: string, label: string) => ({
    tabId,
    saveUnitId,
    path: path(field),
    label,
    buildCommand: (value: import('@/project/json-value').JsonValue) =>
      optionalProjectFieldCommand(saveUnitId, path(field), label, value),
  });
  const layout = useProjectField({
    ...options('layout', t('dialogueWindow.commands.setLayout')),
    value: toJsonValue(data.layout ?? null),
  });
  const mode = useProjectField({
    ...options('presentationMode', t('dialogueWindow.commands.setPresentationMode')),
    value: data.presentationMode ?? null,
  });
  const policy = useProjectField({
    ...options('windowPolicy', t('dialogueWindow.commands.setWindowPolicy')),
    value: data.windowPolicy ?? null,
  });
  const meta = useProjectField({
    ...options('meta', t('dialogueWindow.commands.setMetadata')),
    value: toJsonValue(data.meta ?? null),
  });
  const include = useProjectField({
    ...options('includeChoicesInWindow', t('dialogueWindow.commands.setIncludeChoices')),
    value: data.includeChoicesInWindow ?? false,
  });
  const selected = (layout.value as DialogueData['layout'])?.$ref.id ?? '';
  const compatible = Object.entries(project.layouts).filter(([, record]) =>
    isSystemLayoutCompatible(record.data),
  );
  return (
    <section className="space-y-2 rounded border p-3" data-workbench-anchor="dialogue.window">
      <h3 className="text-sm font-medium">{t('dialogueWindow.title')}</h3>
      <Label>
        {t('dialogueWindow.layoutOverride')}
        <select
          className="w-full rounded border bg-background p-1"
          value={selected}
          onChange={(event) => {
            layout.change(
              event.target.value ? toJsonValue(layoutRecordRef(event.target.value)) : null,
            );
            layout.endSession();
          }}
        >
          <option value="">{t('dialogueWindow.projectDefault')}</option>
          {selected && !compatible.some(([id]) => id === selected) && (
            <option value={selected}>
              {t('dialogueWindow.unavailableOption', { id: selected })}
            </option>
          )}
          {compatible.map(([id, record]) => (
            <option key={id} value={id}>
              {record.label || id}
            </option>
          ))}
        </select>
      </Label>
      <DialogueWindowFields
        value={{
          presentationMode: mode.value ?? undefined,
          windowPolicy: policy.value ?? undefined,
          meta: (meta.value ?? undefined) as WindowFields['meta'],
        }}
        owner={saveUnitId}
        metaPath={path('meta')}
        onChange={(patch) => {
          if ('presentationMode' in patch) mode.change(patch.presentationMode ?? null);
          if ('windowPolicy' in patch) {
            policy.change(patch.windowPolicy ?? null);
            policy.endSession();
          }
          if ('meta' in patch) meta.change(toJsonValue(patch.meta ?? null));
        }}
      />
      <label className="flex items-center gap-2">
        <Switch
          checked={include.value}
          onCheckedChange={(checked) => {
            include.change(checked);
            include.endSession();
          }}
        />
        {t('dialogueWindow.includeChoices')}
      </label>
      <Label>
        {t('dialogueWindow.maxEntries')}
        <ProjectFieldNumber
          {...options('maxWindowEntries', t('dialogueWindow.commands.setWindowLimit'))}
          value={data.maxWindowEntries ?? null}
          optional
          min={1}
          max={100000}
          placeholder={t('dialogueWindow.defaultMaxPlaceholder')}
        />
      </Label>
      {[layout, mode, policy, meta, include].map((field) => (
        <ProjectFieldError key={field.fieldKey} field={field} />
      ))}
    </section>
  );
}
