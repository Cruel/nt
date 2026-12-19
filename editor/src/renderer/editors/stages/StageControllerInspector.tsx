import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Select, SelectItem } from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import { buildScriptModuleDetailTabForRecord } from '@/workbench/editor-registry';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { stageControllerSchema } from '../../../shared/project-schema/authoring-spatial';
import {
  assetKinds,
  defaultType,
  inputKinds,
  validName,
  type InputType,
} from './composition-contract-editing';

import type { ActivityContract, ControllerAttachment } from './stage-activity-contract';
import { DurableStageInput, type StageFieldScope } from './DurableStageInput';
import { parseProjectNumberText } from '@/commands/project-number-input';
type Dependencies = NonNullable<ControllerAttachment['dependencies']>;
type DependencyKind = keyof Dependencies;
type PayloadType = NonNullable<ActivityContract['outcomes'][string]['payload']>;
const dependencyKinds = [
  'assets',
  'materials',
  'animations',
  'textStyles',
  'compositions',
  'audio',
  'stages',
] as const satisfies readonly DependencyKind[];
const payloadKinds = ['boolean', 'integer', 'number', 'string', 'enum'] as const;

function ControllerNumber({
  scope,
  field,
  label,
  value,
  min,
  max,
  placeholder,
  disabled,
  onValue,
}: {
  scope: StageFieldScope;
  field: string;
  label: string;
  value: number | undefined;
  min: number;
  max: number;
  placeholder: string;
  disabled: boolean;
  onValue: (value: number | undefined) => Promise<boolean>;
}) {
  return (
    <label className="block space-y-1">
      {label}
      <DurableStageInput
        scope={scope}
        field={[field]}
        inputMode="numeric"
        value={value === undefined ? '' : String(value)}
        placeholder={placeholder}
        disabled={disabled}
        code="editor.pending-input.number.invalid"
        validate={(raw) =>
          raw === '' || parseProjectNumberText(raw, { mode: 'integer', min, max }) !== undefined
        }
        onCommit={(raw) => onValue(raw === '' ? undefined : Number(raw))}
      />
    </label>
  );
}

function TypeFields({
  scope,
  label,
  value,
  kinds,
  project,
  disabled,
  onValue,
}: {
  scope: StageFieldScope;
  label: string;
  value: InputType;
  kinds: readonly InputType['type'][];
  project: AuthoringProject;
  disabled: boolean;
  onValue: (value: InputType) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  return (
    <div className="space-y-1">
      <label className="block space-y-1">
        {label}
        <Select
          value={value.type}
          disabled={disabled}
          onValueChange={(type) => {
            if (type && type !== value.type) void onValue(defaultType(type, project));
          }}
        >
          {kinds.map((type) => (
            <SelectItem
              key={type}
              value={type}
              disabled={
                type === 'text-style' && !Object.keys(project.typography?.styles ?? {}).length
              }
            >
              {type}
            </SelectItem>
          ))}
        </Select>
      </label>
      {value.type === 'enum' && (
        <DurableStageInput
          scope={scope}
          field={['values']}
          aria-label={t('stageController.enumValues', { name: label })}
          value={(value.values ?? []).join(', ')}
          disabled={disabled}
          code="editor.pending-input.invalid"
          validate={(raw) => {
            const values = raw.split(',').map((item) => item.trim());
            return values.every(Boolean) && new Set(values).size === values.length;
          }}
          onCommit={(raw) =>
            onValue({ type: 'enum', values: raw.split(',').map((item) => item.trim()) })
          }
        />
      )}
      {value.type === 'asset' && (
        <fieldset className="grid grid-cols-2 gap-1">
          <legend>{t('stageController.assetKinds')}</legend>
          {assetKinds.map((kind) => {
            const current = value.allowedKinds ?? [];
            const checked = current.includes(kind);
            return (
              <label key={kind} className="flex items-center gap-2">
                <Switch
                  checked={checked}
                  disabled={disabled || (checked && current.length === 1)}
                  onCheckedChange={(on) =>
                    onValue({
                      type: 'asset',
                      allowedKinds: on
                        ? [...current, kind]
                        : current.filter((item) => item !== kind),
                    })
                  }
                />
                {kind}
              </label>
            );
          })}
        </fieldset>
      )}
      {value.type === 'text-style' && (
        <fieldset className="space-y-1">
          <legend>{t('stageController.allowedStyles')}</legend>
          {Object.keys(project.typography?.styles ?? {}).map((id) => {
            const current = value.allowedStyles ?? [];
            const checked = current.includes(id);
            return (
              <label key={id} className="flex items-center gap-2">
                <Switch
                  checked={checked}
                  disabled={disabled || (checked && current.length === 1)}
                  onCheckedChange={(on) =>
                    onValue({
                      type: 'text-style',
                      allowedStyles: on ? [...current, id] : current.filter((item) => item !== id),
                    })
                  }
                />
                {id}
              </label>
            );
          })}
        </fieldset>
      )}
    </div>
  );
}

function DependencyFields({
  project,
  dependencies,
  disabled,
  onValue,
}: {
  project: AuthoringProject;
  dependencies: Dependencies;
  disabled: boolean;
  onValue: (value: Dependencies) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <details className="space-y-2">
      <summary className="cursor-pointer font-medium">{t('stageController.dependencies')}</summary>
      {dependencyKinds.map((kind) => {
        const collection = kind === 'audio' ? 'assets' : kind;
        const options =
          collection === 'textStyles'
            ? Object.keys(project.typography?.styles ?? {}).map((id) => ({ id, label: id }))
            : Object.values(project[collection]).filter(
                (record) =>
                  kind !== 'audio' || ('kind' in record.data && record.data.kind === 'audio'),
              );
        const entries = dependencies[kind] ?? [];
        const ids = entries.map((entry) => (typeof entry === 'string' ? entry : entry.$ref.id));
        const update = (next: string[]) => {
          const result = stageControllerSchema.shape.dependencies.safeParse({
            ...dependencies,
            [kind]: next.length
              ? next.map((id) => (collection === 'textStyles' ? id : { $ref: { collection, id } }))
              : undefined,
          });
          if (result.success && result.data) onValue(result.data);
        };
        return (
          <div key={kind} className="space-y-1">
            <label className="block">
              {t('stageController.dependencyKind.' + kind)}
              <Select
                value={null}
                placeholderItem={t('stageController.addDependency')}
                disabled={disabled || options.every((option) => ids.includes(option.id))}
                onValueChange={(id) => {
                  if (id && !ids.includes(id)) update([...ids, id]);
                }}
              >
                {options
                  .filter((option) => !ids.includes(option.id))
                  .map((option) => (
                    <SelectItem key={option.id} value={option.id}>
                      {option.label}
                    </SelectItem>
                  ))}
              </Select>
            </label>
            {ids.map((id) => (
              <div key={id} className="flex items-center justify-between gap-1">
                <span className="min-w-0 truncate">
                  {options.find((option) => option.id === id)?.label ?? id}
                </span>
                <Button
                  size="xs"
                  variant="ghost"
                  disabled={disabled}
                  aria-label={t('stageController.removeDependency', { name: id })}
                  onClick={() => update(ids.filter((item) => item !== id))}
                >
                  ×
                </Button>
              </div>
            ))}
          </div>
        );
      })}
    </details>
  );
}

function ActivityFields({
  scope,
  value,
  project,
  disabled,
  onValue,
}: {
  scope: StageFieldScope;
  value: ActivityContract;
  project: AuthoringProject;
  disabled: boolean;
  onValue: (value: ActivityContract) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const [inputName, setInputName] = useState('');
  const [outcomeName, setOutcomeName] = useState('');
  const inputs = value.inputs ?? {};
  const outcomes = value.outcomes;
  return (
    <div className="space-y-3">
      <label className="flex items-center gap-2">
        <Switch
          checked={value.allowCancel ?? false}
          disabled={disabled}
          onCheckedChange={(allowCancel) => onValue({ ...value, allowCancel })}
        />
        {t('stageController.allowCancel')}
      </label>
      <h4 className="font-medium">{t('stageController.inputs')}</h4>
      <div className="flex gap-1">
        <Input
          aria-label={t('stageController.inputName')}
          value={inputName}
          disabled={disabled}
          onChange={(event) => setInputName(event.currentTarget.value)}
        />
        <Button
          size="sm"
          variant="outline"
          disabled={disabled || !validName(inputName) || Object.hasOwn(inputs, inputName)}
          onClick={() => {
            void onValue({
              ...value,
              inputs: { ...inputs, [inputName]: { type: 'boolean' } },
            }).then((accepted) => {
              if (accepted) setInputName('');
            });
          }}
        >
          {t('stageController.addInput')}
        </Button>
      </div>
      {Object.entries(inputs).map(([name, type]) => (
        <div key={name} className="space-y-1 rounded border p-2">
          <TypeFields
            scope={{ ...scope, pathParts: [...scope.pathParts, 'inputs', name] }}
            label={name}
            value={type}
            kinds={inputKinds}
            project={project}
            disabled={disabled}
            onValue={(next) => onValue({ ...value, inputs: { ...inputs, [name]: next } })}
          />
          <Button
            size="xs"
            variant="ghost"
            disabled={disabled}
            onClick={() => {
              const { [name]: _removed, ...rest } = inputs;
              void onValue({ ...value, inputs: rest });
            }}
          >
            {t('stageController.removeInput', { name })}
          </Button>
        </div>
      ))}
      <h4 className="font-medium">{t('stageController.outcomes')}</h4>
      <div className="flex gap-1">
        <Input
          aria-label={t('stageController.outcomeName')}
          value={outcomeName}
          disabled={disabled}
          onChange={(event) => setOutcomeName(event.currentTarget.value)}
        />
        <Button
          size="sm"
          variant="outline"
          disabled={disabled || !validName(outcomeName) || Object.hasOwn(outcomes, outcomeName)}
          onClick={() => {
            void onValue({ ...value, outcomes: { ...outcomes, [outcomeName]: {} } }).then(
              (accepted) => {
                if (accepted) setOutcomeName('');
              },
            );
          }}
        >
          {t('stageController.addOutcome')}
        </Button>
      </div>
      {Object.entries(outcomes).map(([name, outcome]) => (
        <div key={name} className="space-y-1 rounded border p-2">
          <label className="flex items-center gap-2">
            <Switch
              checked={!!outcome.payload}
              disabled={disabled}
              onCheckedChange={(on) =>
                onValue({
                  ...value,
                  outcomes: { ...outcomes, [name]: on ? { payload: { type: 'boolean' } } : {} },
                })
              }
            />
            {t('stageController.outcomePayload', { name })}
          </label>
          {outcome.payload && (
            <TypeFields
              scope={{ ...scope, pathParts: [...scope.pathParts, 'outcomes', name, 'payload'] }}
              label={name}
              value={outcome.payload}
              kinds={payloadKinds}
              project={project}
              disabled={disabled}
              onValue={(payload) =>
                onValue({
                  ...value,
                  outcomes: { ...outcomes, [name]: { payload: payload as PayloadType } },
                })
              }
            />
          )}
          <Button
            size="xs"
            variant="ghost"
            disabled={disabled || Object.keys(outcomes).length === 1}
            onClick={() => {
              const { [name]: _removed, ...rest } = outcomes;
              void onValue({ ...value, outcomes: rest });
            }}
          >
            {t('stageController.removeOutcome', { name })}
          </Button>
        </div>
      ))}
    </div>
  );
}

export function StageControllerInspector({
  scope,
  value,
  project,
  allowActivity,
  disabled,
  hideRemove = false,
  onCommit,
  onError,
}: {
  scope: StageFieldScope;
  value: ControllerAttachment | undefined;
  project: AuthoringProject;
  allowActivity: boolean;
  disabled: boolean;
  hideRemove?: boolean;
  onCommit: (value: ControllerAttachment | undefined) => Promise<boolean>;
  onError: (message: string | null) => void;
}) {
  const { t } = useTranslation('workspace');
  const openTab = useWorkbenchStore((state) => state.openTab);
  const [busy, setBusy] = useState(false);
  const scripts = Object.values(project.scripts);
  const [scriptToAttach, setScriptToAttach] = useState<string | null>(null);
  const selectedScript = scripts.length === 1 ? scripts[0]!.id : scriptToAttach;
  const blocked = disabled || busy;
  async function commit(next: ControllerAttachment | undefined) {
    if (blocked) return false;
    const parsed = next && stageControllerSchema.safeParse(next);
    if (parsed && !parsed.success) {
      onError(parsed.error.issues[0]?.message ?? t('stageController.invalid'));
      return false;
    }
    setBusy(true);
    try {
      const accepted = await onCommit(
        parsed && parsed.success
          ? (JSON.parse(JSON.stringify(parsed.data)) as ControllerAttachment)
          : undefined,
      );
      if (accepted) onError(null);
      return accepted;
    } catch (error) {
      onError(error instanceof Error ? error.message : String(error));
      return false;
    } finally {
      setBusy(false);
    }
  }
  const update = (patch: Partial<ControllerAttachment>) =>
    value ? commit({ ...value, ...patch }) : Promise.resolve(false);
  return (
    <section className="mt-4 space-y-2 border-t pt-3" aria-label={t('stageController.title')}>
      <h3 className="font-medium">{t('stageController.title')}</h3>
      {!value ? (
        <div className="space-y-2">
          <label className="block space-y-1">
            {t('stageController.script')}
            <Select
              value={selectedScript}
              placeholderItem={t('stageController.selectScript')}
              disabled={blocked || !scripts.length}
              onValueChange={setScriptToAttach}
            >
              {scripts.map((script) => (
                <SelectItem key={script.id} value={script.id}>
                  {script.label}
                </SelectItem>
              ))}
            </Select>
          </label>
          <Button
            size="sm"
            variant="outline"
            disabled={blocked || !selectedScript || !project.scripts[selectedScript]}
            onClick={() => {
              if (selectedScript)
                void commit({ script: { $ref: { collection: 'scripts', id: selectedScript } } });
            }}
          >
            {t('stageController.add')}
          </Button>
        </div>
      ) : (
        <>
          <label className="block space-y-1">
            {t('stageController.script')}
            <Select
              value={value.script.$ref.id}
              disabled={blocked}
              onValueChange={(id) => {
                if (id) void update({ script: { $ref: { collection: 'scripts', id } } });
              }}
            >
              {!project.scripts[value.script.$ref.id] && (
                <SelectItem value={value.script.$ref.id} disabled>
                  {value.script.$ref.id}
                </SelectItem>
              )}
              {scripts.map((script) => (
                <SelectItem key={script.id} value={script.id}>
                  {script.label}
                </SelectItem>
              ))}
            </Select>
          </label>
          <Button
            size="xs"
            variant="outline"
            disabled={!project.scripts[value.script.$ref.id]}
            onClick={() =>
              openTab(
                buildScriptModuleDetailTabForRecord(
                  value.script.$ref.id,
                  project.scripts[value.script.$ref.id]?.label,
                ),
              )
            }
          >
            {t('stageController.openScript')}
          </Button>
          <label className="block space-y-1">
            {t('stageController.clock')}
            <Select
              value={value.clock ?? 'gameplay'}
              disabled={blocked}
              onValueChange={(clock) => {
                if (clock) void update({ clock });
              }}
            >
              <SelectItem value="gameplay">{t('stageController.gameplay')}</SelectItem>
              <SelectItem value="unscaled">{t('stageController.unscaled')}</SelectItem>
            </Select>
          </label>
          <ControllerNumber
            scope={scope}
            field="fixedStepMs"
            label={t('stageController.fixedStep')}
            value={value.fixedStepMs}
            min={8}
            max={250}
            placeholder={t('stageController.disabledFixedStep')}
            disabled={blocked}
            onValue={(fixedStepMs) => update({ fixedStepMs })}
          />
          <ControllerNumber
            scope={scope}
            field="maxTransientNodes"
            label={t('stageController.transientLimit')}
            value={value.maxTransientNodes}
            min={1}
            max={2048}
            placeholder="512"
            disabled={blocked}
            onValue={(maxTransientNodes) => update({ maxTransientNodes })}
          />
          <label className="block space-y-1">
            {t('stageController.escape')}
            <Select
              value={value.escapeBehavior ?? 'shell-pause'}
              disabled={blocked}
              onValueChange={(escapeBehavior) => {
                if (escapeBehavior) void update({ escapeBehavior });
              }}
            >
              <SelectItem value="shell-pause">{t('stageController.shellPause')}</SelectItem>
              <SelectItem value="cancel-activity" disabled={!value.activityContract?.allowCancel}>
                {t('stageController.cancelActivity')}
              </SelectItem>
              <SelectItem value="controller-input">
                {t('stageController.controllerInput')}
              </SelectItem>
            </Select>
          </label>
          {(allowActivity || value.activityContract) && (
            <label className="flex items-center gap-2">
              <Switch
                checked={!!value.activityContract}
                disabled={blocked}
                onCheckedChange={(on) =>
                  update({
                    activityContract: on ? { outcomes: { complete: {} } } : undefined,
                    escapeBehavior:
                      !on && value.escapeBehavior === 'cancel-activity'
                        ? undefined
                        : value.escapeBehavior,
                  })
                }
              />
              {t('stageController.activity')}
            </label>
          )}
          {value.activityContract && (
            <ActivityFields
              scope={{ ...scope, pathParts: [...scope.pathParts, 'activityContract'] }}
              value={value.activityContract}
              project={project}
              disabled={blocked}
              onValue={(activityContract) =>
                update({
                  activityContract,
                  escapeBehavior:
                    !activityContract.allowCancel && value.escapeBehavior === 'cancel-activity'
                      ? undefined
                      : value.escapeBehavior,
                })
              }
            />
          )}
          <DependencyFields
            project={project}
            dependencies={value.dependencies ?? {}}
            disabled={blocked}
            onValue={(dependencies) => update({ dependencies })}
          />
          {!hideRemove && (
            <Button
              size="sm"
              variant="outline"
              disabled={blocked}
              onClick={() => void commit(undefined)}
            >
              {t('stageController.remove')}
            </Button>
          )}
        </>
      )}
    </section>
  );
}
