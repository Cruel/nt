import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { ExternalLink, Plus, X } from 'lucide-react';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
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
import { InspectorSection } from './inspector/InspectorSection';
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
      <span className="block text-[11px] text-muted-foreground">{label}</span>
      <DurableStageInput
        scope={scope}
        field={[field]}
        inputMode="numeric"
        className="h-6 font-mono text-xs"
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
    <div className="space-y-1.5">
      <div className="space-y-1">
        <span className="block text-[11px] text-muted-foreground">{label}</span>
        <Select
          items={kinds.map((value) => ({ value, label: value }))}
          value={value.type}
          disabled={disabled}
          onValueChange={(type) => {
            if (type && type !== value.type) void onValue(defaultType(type, project));
          }}
        >
          <SelectTrigger size="sm" aria-label={label} className="w-full">
            <SelectValue />
          </SelectTrigger>
          <SelectContent>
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
          </SelectContent>
        </Select>
      </div>
      {value.type === 'enum' && (
        <DurableStageInput
          scope={scope}
          field={['values']}
          className="h-6 text-xs"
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
        <div
          role="group"
          aria-label={t('stageController.assetKinds')}
          className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0"
        >
          <div className="text-[11px] text-muted-foreground">{t('stageController.assetKinds')}</div>
          <div className="grid grid-cols-2 gap-1">
            {assetKinds.map((kind) => {
              const current = value.allowedKinds ?? [];
              const checked = current.includes(kind);
              return (
                <label key={kind} className="flex items-center gap-1.5 text-xs">
                  <Switch
                    size="sm"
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
                  <span>{kind}</span>
                </label>
              );
            })}
          </div>
        </div>
      )}
      {value.type === 'text-style' && (
        <div
          role="group"
          aria-label={t('stageController.allowedStyles')}
          className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0"
        >
          <div className="text-[11px] text-muted-foreground">
            {t('stageController.allowedStyles')}
          </div>
          {Object.keys(project.typography?.styles ?? {}).map((id) => {
            const current = value.allowedStyles ?? [];
            const checked = current.includes(id);
            return (
              <label key={id} className="flex items-center gap-1.5 text-xs">
                <Switch
                  size="sm"
                  checked={checked}
                  disabled={disabled || (checked && current.length === 1)}
                  onCheckedChange={(on) =>
                    onValue({
                      type: 'text-style',
                      allowedStyles: on ? [...current, id] : current.filter((item) => item !== id),
                    })
                  }
                />
                <span className="truncate">{id}</span>
              </label>
            );
          })}
        </div>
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
  const totalCount = dependencyKinds.reduce(
    (sum, kind) => sum + (dependencies[kind]?.length ?? 0),
    0,
  );
  return (
    <InspectorSection
      title={t('stageController.dependencies')}
      defaultOpen={false}
      badge={
        totalCount > 0 ? (
          <span className="rounded bg-muted px-1 text-[10px] text-muted-foreground">
            {totalCount}
          </span>
        ) : undefined
      }
    >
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
        const label = t('stageController.dependencyKind.' + kind);
        return (
          <div key={kind} className="space-y-1">
            <span className="block text-[11px] text-muted-foreground">{label}</span>
            <Select
              items={options
                .filter((option) => !ids.includes(option.id))
                .map(({ id, label }) => ({ value: id, label }))}
              value={null}
              placeholderItem={t('stageController.addDependency')}
              disabled={disabled || options.every((option) => ids.includes(option.id))}
              onValueChange={(id) => {
                if (id && !ids.includes(id)) update([...ids, id]);
              }}
            >
              <SelectTrigger size="sm" aria-label={label} className="w-full">
                <SelectValue />
              </SelectTrigger>
              <SelectContent>
                {options
                  .filter((option) => !ids.includes(option.id))
                  .map((option) => (
                    <SelectItem key={option.id} value={option.id}>
                      {option.label}
                    </SelectItem>
                  ))}
              </SelectContent>
            </Select>
            {ids.map((id) => (
              <div
                key={id}
                className="flex items-center justify-between gap-1 rounded bg-muted/40 px-1.5 py-0.5"
              >
                <span className="min-w-0 truncate text-xs">
                  {options.find((option) => option.id === id)?.label ?? id}
                </span>
                <Button
                  size="icon-xs"
                  variant="ghost"
                  disabled={disabled}
                  aria-label={t('stageController.removeDependency', { name: id })}
                  onClick={() => update(ids.filter((item) => item !== id))}
                >
                  <X className="size-3" aria-hidden="true" />
                </Button>
              </div>
            ))}
          </div>
        );
      })}
    </InspectorSection>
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
    <div className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0">
      <label className="flex items-center justify-between gap-2 text-xs">
        <span>{t('stageController.allowCancel')}</span>
        <Switch
          size="sm"
          checked={value.allowCancel ?? false}
          disabled={disabled}
          onCheckedChange={(allowCancel) => onValue({ ...value, allowCancel })}
        />
      </label>
      <div className="space-y-1.5">
        <div className="text-[11px] font-medium text-muted-foreground">
          {t('stageController.inputs')}
        </div>
        <div className="flex gap-1">
          <Input
            aria-label={t('stageController.inputName')}
            className="h-6 text-xs"
            value={inputName}
            disabled={disabled}
            onChange={(event) => setInputName(event.currentTarget.value)}
          />
          <Button
            size="xs"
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
            <Plus className="size-3" aria-hidden="true" />
            {t('stageController.addInput')}
          </Button>
        </div>
        {Object.entries(inputs).map(([name, type]) => (
          <div
            key={name}
            className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0"
          >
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
      </div>
      <div className="space-y-1.5">
        <div className="text-[11px] font-medium text-muted-foreground">
          {t('stageController.outcomes')}
        </div>
        <div className="flex gap-1">
          <Input
            aria-label={t('stageController.outcomeName')}
            className="h-6 text-xs"
            value={outcomeName}
            disabled={disabled}
            onChange={(event) => setOutcomeName(event.currentTarget.value)}
          />
          <Button
            size="xs"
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
            <Plus className="size-3" aria-hidden="true" />
            {t('stageController.addOutcome')}
          </Button>
        </div>
        {Object.entries(outcomes).map(([name, outcome]) => (
          <div
            key={name}
            className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0"
          >
            <label className="flex items-center justify-between gap-2 text-xs">
              <span>{t('stageController.outcomePayload', { name })}</span>
              <Switch
                size="sm"
                checked={!!outcome.payload}
                disabled={disabled}
                onCheckedChange={(on) =>
                  onValue({
                    ...value,
                    outcomes: { ...outcomes, [name]: on ? { payload: { type: 'boolean' } } : {} },
                  })
                }
              />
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
  const hudLayoutId = value?.hudLayout?.$ref.id;
  const hudLayouts = Object.values(project.layouts).filter(
    (layout) => layout.id === hudLayoutId || layout.data.contract.hud,
  );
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
    <div
      className={hideRemove ? 'space-y-2 text-xs' : 'mt-4 space-y-2 border-t pt-3 text-xs'}
      aria-label={t('stageController.title')}
    >
      {!hideRemove && <h3 className="font-medium">{t('stageController.title')}</h3>}
      {!value ? (
        <div className="space-y-2">
          <div className="space-y-1">
            <span className="block text-[11px] text-muted-foreground">
              {t('stageController.script')}
            </span>
            <Select
              items={scripts.map(({ id, label }) => ({ value: id, label }))}
              value={selectedScript}
              placeholderItem={t('stageController.selectScript')}
              disabled={blocked || !scripts.length}
              onValueChange={setScriptToAttach}
            >
              <SelectTrigger size="sm" aria-label={t('stageController.script')} className="w-full">
                <SelectValue />
              </SelectTrigger>
              <SelectContent>
                {scripts.map((script) => (
                  <SelectItem key={script.id} value={script.id}>
                    {script.label}
                  </SelectItem>
                ))}
              </SelectContent>
            </Select>
          </div>
          <Button
            size="xs"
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
          <div className="space-y-1">
            <span className="block text-[11px] text-muted-foreground">
              {t('stageController.script')}
            </span>
            <div className="flex items-center gap-1">
              <div className="min-w-0 flex-1">
                <Select
                  items={[
                    ...(project.scripts[value.script.$ref.id]
                      ? []
                      : [{ value: value.script.$ref.id, label: value.script.$ref.id }]),
                    ...scripts.map(({ id, label }) => ({ value: id, label })),
                  ]}
                  value={value.script.$ref.id}
                  disabled={blocked}
                  onValueChange={(id) => {
                    if (id) void update({ script: { $ref: { collection: 'scripts', id } } });
                  }}
                >
                  <SelectTrigger
                    size="sm"
                    aria-label={t('stageController.script')}
                    className="w-full"
                  >
                    <SelectValue />
                  </SelectTrigger>
                  <SelectContent>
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
                  </SelectContent>
                </Select>
              </div>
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
                <ExternalLink className="size-3" aria-hidden="true" />
                {t('stageController.openScript')}
              </Button>
            </div>
          </div>
          <div className="grid grid-cols-2 gap-1.5">
            <div className="space-y-1">
              <span className="block text-[11px] text-muted-foreground">
                {t('stageController.clock')}
              </span>
              <Select
                items={[
                  { value: 'gameplay' as const, label: t('stageController.gameplay') },
                  { value: 'unscaled' as const, label: t('stageController.unscaled') },
                ]}
                value={value.clock ?? 'gameplay'}
                disabled={blocked}
                onValueChange={(clock) => {
                  if (clock) void update({ clock });
                }}
              >
                <SelectTrigger size="sm" aria-label={t('stageController.clock')} className="w-full">
                  <SelectValue />
                </SelectTrigger>
                <SelectContent>
                  <SelectItem value="gameplay">{t('stageController.gameplay')}</SelectItem>
                  <SelectItem value="unscaled">{t('stageController.unscaled')}</SelectItem>
                </SelectContent>
              </Select>
            </div>
            <div className="space-y-1">
              <span className="block text-[11px] text-muted-foreground">
                {t('stageController.escape')}
              </span>
              <Select
                items={[
                  { value: 'shell-pause' as const, label: t('stageController.shellPause') },
                  { value: 'cancel-activity' as const, label: t('stageController.cancelActivity') },
                  {
                    value: 'controller-input' as const,
                    label: t('stageController.controllerInput'),
                  },
                ]}
                value={value.escapeBehavior ?? 'shell-pause'}
                disabled={blocked}
                onValueChange={(escapeBehavior) => {
                  if (escapeBehavior) void update({ escapeBehavior });
                }}
              >
                <SelectTrigger
                  size="sm"
                  aria-label={t('stageController.escape')}
                  className="w-full"
                >
                  <SelectValue />
                </SelectTrigger>
                <SelectContent>
                  <SelectItem value="shell-pause">{t('stageController.shellPause')}</SelectItem>
                  <SelectItem
                    value="cancel-activity"
                    disabled={!value.activityContract?.allowCancel}
                  >
                    {t('stageController.cancelActivity')}
                  </SelectItem>
                  <SelectItem value="controller-input">
                    {t('stageController.controllerInput')}
                  </SelectItem>
                </SelectContent>
              </Select>
            </div>
          </div>
          <div className="grid grid-cols-2 gap-1.5">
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
          </div>
          {(hudLayouts.length > 0 || hudLayoutId) && (
            <div className="space-y-1">
              <span className="block text-[11px] text-muted-foreground">
                {t('stageController.hudLayout')}
              </span>
              <Select
                items={[
                  { value: '__none__', label: t('stageController.noHudLayout') },
                  ...hudLayouts.map((layout) => ({ value: layout.id, label: layout.label })),
                ]}
                value={hudLayoutId ?? '__none__'}
                disabled={blocked}
                onValueChange={(id) =>
                  void update({
                    hudLayout:
                      id && id !== '__none__' ? { $ref: { collection: 'layouts', id } } : undefined,
                  })
                }
              >
                <SelectTrigger
                  size="sm"
                  aria-label={t('stageController.hudLayout')}
                  className="w-full"
                >
                  <SelectValue />
                </SelectTrigger>
                <SelectContent>
                  <SelectItem value="__none__">{t('stageController.noHudLayout')}</SelectItem>
                  {hudLayouts.map((layout) => (
                    <SelectItem key={layout.id} value={layout.id}>
                      {layout.label}
                    </SelectItem>
                  ))}
                </SelectContent>
              </Select>
            </div>
          )}
          {(allowActivity || value.activityContract) && (
            <label className="flex items-center justify-between gap-2 text-xs">
              <span>{t('stageController.activity')}</span>
              <Switch
                size="sm"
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
              size="xs"
              variant="outline"
              disabled={blocked}
              onClick={() => void commit(undefined)}
            >
              {t('stageController.remove')}
            </Button>
          )}
        </>
      )}
    </div>
  );
}
