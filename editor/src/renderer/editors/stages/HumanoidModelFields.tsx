import { StageNodeSelector } from './StageNodeSelector';
import { useEffect, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Plus, X } from 'lucide-react';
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
import { InspectorSection } from './inspector/InspectorSection';
import {
  modelAuthoritativeGazeSchema,
  modelIkIntentSchema,
} from '../../../shared/project-schema/authoring-spatial';
import type { ModelAttachment, ModelSelector } from './model-occurrence-editing';

type Gaze = NonNullable<ModelAttachment['gaze']>;
type GazeBinding = NonNullable<ModelAttachment['gazeBinding']>;
type Ik = NonNullable<ModelAttachment['ik']>[number];
type Vector = [number, number, number];
type Fields = Pick<ModelAttachment, 'gaze' | 'gazeBinding' | 'ik'>;
const limbs = ['leftArm', 'rightArm', 'leftLeg', 'rightLeg'] as const;

const AXIS_BADGE_STYLES = [
  'bg-rose-500/15 text-rose-500 border-rose-500/30',
  'bg-emerald-500/15 text-emerald-500 border-emerald-500/30',
  'bg-sky-500/15 text-sky-500 border-sky-500/30',
] as const;

function Choice({
  label,
  value,
  options,
  disabled,
  onChange,
  empty,
}: {
  label: string;
  value: string;
  options: readonly { key: string; label: string }[];
  disabled?: boolean;
  onChange: (value: string) => void;
  empty?: string;
}) {
  const hasUnknown = Boolean(value && !options.some((option) => option.key === value));
  return (
    <div className="space-y-1">
      <span className="block text-[11px] text-muted-foreground">{label}</span>
      <Select
        value={empty !== undefined ? value || null : value}
        placeholderItem={empty}
        disabled={disabled}
        onValueChange={(next) => onChange(next ?? '')}
      >
        <SelectTrigger size="sm" aria-label={label} className="w-full">
          <SelectValue />
        </SelectTrigger>
        <SelectContent>
          {hasUnknown && <SelectItem value={value}>{value}</SelectItem>}
          {options.map((option) => (
            <SelectItem key={option.key} value={option.key}>
              {option.label}
            </SelectItem>
          ))}
        </SelectContent>
      </Select>
    </div>
  );
}

function NumberField({
  label,
  value,
  onChange,
  disabled,
  min,
  max,
  step = 'any',
}: {
  label: string;
  value: number;
  onChange: (value: number) => void;
  disabled?: boolean;
  min?: number;
  max?: number;
  step?: number | 'any';
}) {
  return (
    <label className="block space-y-1">
      <span className="block text-[11px] text-muted-foreground">{label}</span>
      <Input
        className="h-6 font-mono text-xs"
        type="number"
        step={step}
        min={min}
        max={max}
        disabled={disabled}
        value={Number.isFinite(value) ? value : ''}
        onChange={(event) => onChange(event.currentTarget.valueAsNumber)}
      />
    </label>
  );
}

export function ModelVectorFields({
  label,
  value,
  disabled,
  onChange,
}: {
  label: string;
  value: Vector;
  disabled?: boolean;
  onChange: (value: Vector) => void;
}) {
  return (
    <div role="group" aria-label={label} className="space-y-1">
      <div className="text-[11px] text-muted-foreground">{label}</div>
      <div className="grid grid-cols-3 gap-1">
        {(['X', 'Y', 'Z'] as const).map((axis, index) => (
          <div
            key={axis}
            className="flex h-6 min-w-0 items-center overflow-hidden rounded border border-input bg-background text-xs focus-within:border-ring focus-within:ring-1 focus-within:ring-ring/40"
          >
            <span
              aria-hidden="true"
              className={`flex h-full w-5 shrink-0 select-none items-center justify-center border-r font-mono text-[10px] font-semibold uppercase ${AXIS_BADGE_STYLES[index]}`}
            >
              {axis}
            </span>
            <input
              aria-label={`${label} ${axis}`}
              type="number"
              step="any"
              disabled={disabled}
              value={Number.isFinite(value[index]!) ? value[index]! : ''}
              onChange={(event) => {
                const next = [...value] as Vector;
                next[index] = event.currentTarget.valueAsNumber;
                onChange(next);
              }}
              className="h-full min-w-0 flex-1 bg-transparent px-1.5 font-mono text-[11px] text-foreground outline-none disabled:cursor-not-allowed disabled:opacity-50"
            />
          </div>
        ))}
      </div>
    </div>
  );
}

function targetForKind(kind: Gaze['kind']): Gaze {
  switch (kind) {
    case 'none':
    case 'activeCamera':
      return { kind };
    case 'worldPoint':
      return { kind, position: [0, 0, 0] };
    case 'stageNode':
      return { kind, address: { compositionInstances: [], terminal: [] } };
    case 'anchor':
      return { kind, anchor: '' };
  }
}

export function TargetFields({
  target,
  ik = false,
  disabled,
  onChange,
}: {
  target: Gaze;
  ik?: boolean;
  disabled?: boolean;
  onChange: (value: Gaze) => void;
}) {
  const { t } = useTranslation('workspace');
  const kinds: Gaze['kind'][] = ik
    ? ['worldPoint', 'stageNode', 'anchor']
    : ['none', 'activeCamera', 'worldPoint', 'stageNode', 'anchor'];
  return (
    <>
      <Choice
        label={t('humanoidModel.target')}
        value={target.kind}
        disabled={disabled}
        options={kinds.map((kind) => ({ key: kind, label: t(`humanoidModel.${kind}`) }))}
        onChange={(kind) =>
          onChange({ ...targetForKind(kind as Gaze['kind']), smoothMs: target.smoothMs })
        }
      />
      {target.kind === 'worldPoint' && (
        <ModelVectorFields
          label={t('humanoidModel.worldPoint')}
          value={target.position}
          disabled={disabled}
          onChange={(position) => onChange({ ...target, position })}
        />
      )}
      {target.kind === 'stageNode' && (
        <StageNodeSelector
          value={target.address}
          onChange={(address) => onChange({ ...target, address })}
        />
      )}
      {target.kind === 'anchor' && (
        <label className="block space-y-1">
          <span className="block text-[11px] text-muted-foreground">
            {t('humanoidModel.anchor')}
          </span>
          <Input
            className="h-6 text-xs"
            disabled={disabled}
            value={target.anchor}
            onChange={(event) => onChange({ ...target, anchor: event.currentTarget.value })}
          />
        </label>
      )}
      {(target.kind === 'stageNode' || target.kind === 'anchor') && (
        <ModelVectorFields
          label={t('humanoidModel.offset')}
          value={target.offset ?? [0, 0, 0]}
          disabled={disabled}
          onChange={(offset) =>
            onChange({ ...target, offset: offset.every((n) => n === 0) ? undefined : offset })
          }
        />
      )}
    </>
  );
}

function NodeChoice({
  label,
  value,
  nodes,
  disabled,
  onChange,
}: {
  label: string;
  value?: string;
  nodes: readonly ModelSelector[];
  disabled?: boolean;
  onChange: (value: string) => void;
}) {
  return (
    <Choice
      label={label}
      value={value ?? ''}
      options={nodes}
      disabled={disabled}
      empty="—"
      onChange={onChange}
    />
  );
}

function GazeFields({
  value,
  nodes,
  humanoid,
  disabled,
  onChange,
}: {
  value: Fields;
  nodes: readonly ModelSelector[];
  humanoid: boolean;
  disabled?: boolean;
  onChange: (patch: Partial<Fields>) => void;
}) {
  const { t } = useTranslation('workspace');
  const [gaze, setGazeDraft] = useState<Gaze>(value.gaze ?? { kind: 'none' });
  const [binding, setBindingDraft] = useState<GazeBinding | undefined>(value.gazeBinding);
  const pending = useRef<string[]>([]);
  const valueRef = useRef(value);
  valueRef.current = value;
  const acknowledged = JSON.stringify([value.gaze, value.gazeBinding]);
  useEffect(() => {
    const index = pending.current.lastIndexOf(acknowledged);
    if (index >= 0) pending.current.splice(0, index + 1);
    else {
      pending.current = [];
      setGazeDraft(valueRef.current.gaze ?? { kind: 'none' });
      setBindingDraft(valueRef.current.gazeBinding);
    }
  }, [acknowledged]);
  const update = (next: Gaze, nextBinding: GazeBinding | undefined) => {
    setGazeDraft(next);
    setBindingDraft(nextBinding);
    if (
      !modelAuthoritativeGazeSchema.safeParse(next).success ||
      (nextBinding && !nextBinding.head) ||
      (next.kind !== 'none' && !humanoid && !nextBinding?.head)
    )
      return;
    const key = JSON.stringify([next, nextBinding]);
    if (key === (pending.current.at(-1) ?? acknowledged)) return;
    pending.current.push(key);
    onChange({ gaze: next, gazeBinding: nextBinding });
  };
  const setGaze = (next: Gaze) => update(next, binding);
  const setBinding = (next: GazeBinding | undefined) => update(gaze, next);
  return (
    <div
      role="group"
      aria-label={t('humanoidModel.gaze')}
      className="space-y-2 rounded-md border border-border/60 bg-background/40 p-2"
    >
      <div className="flex items-center justify-between gap-2">
        <span className="text-[11px] font-medium text-foreground">{t('humanoidModel.gaze')}</span>
        <Button
          type="button"
          size="xs"
          variant="ghost"
          disabled={disabled || (!value.gaze && !value.gazeBinding)}
          onClick={() => {
            setGazeDraft({ kind: 'none' });
            setBindingDraft(undefined);
            pending.current.push(JSON.stringify([undefined, undefined]));
            onChange({ gaze: undefined, gazeBinding: undefined });
          }}
        >
          {t('humanoidModel.clearGaze')}
        </Button>
      </div>
      <TargetFields target={gaze} disabled={disabled} onChange={setGaze} />
      <NumberField
        label={t('humanoidModel.smoothMs')}
        min={0}
        max={4294967295}
        step={1}
        disabled={disabled}
        value={gaze.smoothMs ?? 0}
        onChange={(smoothMs) =>
          setGaze({ ...gaze, smoothMs: smoothMs === 0 ? undefined : smoothMs })
        }
      />
      <NodeChoice
        label={t('humanoidModel.head')}
        value={binding?.head}
        nodes={nodes}
        disabled={disabled}
        onChange={(head) => setBinding(head ? { ...binding, head } : undefined)}
      />
      {binding && (
        <>
          <NodeChoice
            label={t('humanoidModel.neck')}
            value={binding.neck}
            nodes={nodes.filter((node) => node.key !== binding.head)}
            disabled={disabled}
            onChange={(neck) => setBinding({ ...binding, neck: neck || undefined })}
          />
          <NodeChoice
            label={t('humanoidModel.chest')}
            value={binding.chest}
            nodes={nodes.filter((node) => node.key !== binding.head && node.key !== binding.neck)}
            disabled={disabled}
            onChange={(chest) => setBinding({ ...binding, chest: chest || undefined })}
          />
        </>
      )}
    </div>
  );
}

export function defaultIk(humanoid: boolean, current: Ik[]): Ik {
  const limb =
    humanoid &&
    limbs.find(
      (limb) => !current.some((chain) => 'limb' in chain.binding && chain.binding.limb === limb),
    );
  return {
    binding: limb ? { limb } : { start: '', mid: '', end: '' },
    target: { kind: 'worldPoint', position: [0, 0, 0] },
  };
}

export function IkChainFields({
  chain,
  nodes,
  humanoid,
  numericBindings = false,
  disabled,
  onChange,
}: {
  chain: Ik;
  nodes: readonly ModelSelector[];
  humanoid: boolean;
  numericBindings?: boolean;
  disabled?: boolean;
  onChange: (value: Ik) => void;
}) {
  const { t } = useTranslation('workspace');
  const binding = chain.binding;
  const number = (
    key: 'weight' | 'twistAngleDeg' | 'soften' | 'smoothMs',
    fallback: number,
    min?: number,
    max?: number,
    step?: number,
  ) => (
    <NumberField
      label={t(`humanoidModel.${key}`)}
      value={chain[key] ?? fallback}
      min={min}
      max={max}
      step={step}
      disabled={disabled}
      onChange={(value) => onChange({ ...chain, [key]: value === fallback ? undefined : value })}
    />
  );
  return (
    <>
      <Choice
        label={t('humanoidModel.binding')}
        value={'limb' in binding ? binding.limb : 'explicit'}
        disabled={disabled}
        options={[
          ...(humanoid ? limbs.map((key) => ({ key, label: t(`humanoidModel.${key}`) })) : []),
          { key: 'explicit', label: t('humanoidModel.explicit') },
        ]}
        onChange={(key) =>
          onChange({
            ...chain,
            binding:
              key === 'explicit'
                ? { start: '', mid: '', end: '' }
                : { limb: key as (typeof limbs)[number] },
          })
        }
      />
      {'start' in binding &&
        (['start', 'mid', 'end'] as const).map((key) =>
          numericBindings ? (
            <NumberField
              key={key}
              label={t(`humanoidModel.${key}`)}
              min={0}
              max={1023}
              step={1}
              disabled={disabled}
              value={binding[key] === '' ? NaN : Number(binding[key])}
              onChange={(value) =>
                onChange({
                  ...chain,
                  binding: { ...binding, [key]: Number.isFinite(value) ? String(value) : '' },
                })
              }
            />
          ) : (
            <NodeChoice
              key={key}
              label={t(`humanoidModel.${key}`)}
              value={binding[key]}
              disabled={disabled}
              nodes={nodes.filter(
                (node) =>
                  !Object.entries(binding).some(
                    ([other, value]) => other !== key && value === node.key,
                  ),
              )}
              onChange={(value) => onChange({ ...chain, binding: { ...binding, [key]: value } })}
            />
          ),
        )}
      <TargetFields
        target={chain.target}
        ik
        disabled={disabled}
        onChange={(target) => {
          if (target.kind === 'none' || target.kind === 'activeCamera') return;
          const { smoothMs: _smoothMs, ...intent } = target;
          onChange({ ...chain, target: intent });
        }}
      />
      <label className="flex items-center justify-between gap-2 text-xs">
        <span className="text-muted-foreground">{t('humanoidModel.poleVector')}</span>
        <Switch
          size="sm"
          checked={chain.poleVector !== undefined}
          disabled={disabled}
          onCheckedChange={(checked) =>
            onChange({ ...chain, poleVector: checked ? [0, 0, 1] : undefined })
          }
        />
      </label>
      {chain.poleVector && (
        <ModelVectorFields
          label={t('humanoidModel.poleVector')}
          value={chain.poleVector}
          disabled={disabled}
          onChange={(poleVector) => onChange({ ...chain, poleVector })}
        />
      )}
      <div className="grid grid-cols-2 gap-1.5">
        {number('weight', 1, 0, 1)}
        {number('twistAngleDeg', 0)}
        {number('soften', 1, 0, 1)}
        {number('smoothMs', 0, 0, 4294967295, 1)}
      </div>
    </>
  );
}

function IkFields({
  value,
  nodes,
  humanoid,
  disabled,
  onChange,
}: {
  value: Ik[];
  nodes: readonly ModelSelector[];
  humanoid: boolean;
  disabled?: boolean;
  onChange: (ik: Ik[] | undefined) => void;
}) {
  const { t } = useTranslation('workspace');
  const [draft, setDraft] = useState(value);
  const isValid = (draft: Ik[]) =>
    draft.length <= 4 &&
    new Set(draft.map((chain) => JSON.stringify(chain.binding))).size === draft.length &&
    draft.every(
      (chain) =>
        modelIkIntentSchema.safeParse(chain).success &&
        (!chain.poleVector || Math.abs(Math.hypot(...chain.poleVector) - 1) < 1e-4) &&
        ('limb' in chain.binding || new Set(Object.values(chain.binding)).size === 3),
    );
  const pending = useRef<string[]>([]);
  const valueRef = useRef(value);
  valueRef.current = value;
  const acknowledged = JSON.stringify(value);
  useEffect(() => {
    const index = pending.current.lastIndexOf(acknowledged);
    if (index >= 0) pending.current.splice(0, index + 1);
    else {
      pending.current = [];
      setDraft(valueRef.current);
    }
  }, [acknowledged]);
  const update = (next: Ik[]) => {
    setDraft(next);
    const key = JSON.stringify(next);
    if (isValid(next) && key !== (pending.current.at(-1) ?? acknowledged)) {
      pending.current.push(key);
      onChange(next.length ? next : undefined);
    }
  };
  return (
    <div role="group" aria-label={t('humanoidModel.ik')} className="space-y-2">
      <div className="text-[11px] font-medium text-muted-foreground">{t('humanoidModel.ik')}</div>
      {draft.map((chain, index) => (
        <div
          key={index}
          role="group"
          aria-label={t('humanoidModel.chain', { number: index + 1 })}
          className="space-y-2 rounded-md border border-border/60 bg-background/40 p-2"
        >
          <div className="flex items-center justify-between gap-2">
            <span className="text-xs font-medium text-foreground">
              {t('humanoidModel.chain', { number: index + 1 })}
            </span>
            <Button
              type="button"
              size="xs"
              variant="ghost"
              disabled={disabled}
              onClick={() => update(draft.filter((_, i) => i !== index))}
            >
              <X className="size-3" aria-hidden="true" />
              {t('humanoidModel.removeChain')}
            </Button>
          </div>
          <IkChainFields
            chain={chain}
            nodes={nodes}
            humanoid={humanoid}
            disabled={disabled}
            onChange={(next) => update(draft.map((item, i) => (i === index ? next : item)))}
          />
        </div>
      ))}
      <Button
        type="button"
        size="xs"
        variant="outline"
        className="w-full"
        disabled={disabled || draft.length >= 4 || (!humanoid && nodes.length < 3)}
        onClick={() => update([...draft, defaultIk(humanoid, draft)])}
      >
        <Plus className="size-3" aria-hidden="true" />
        {t('humanoidModel.addChain')}
      </Button>
    </div>
  );
}

export function HumanoidModelFields({
  value,
  nodes,
  humanoid,
  disabled,
  embedded = false,
  onChange,
}: {
  value: Fields;
  nodes: readonly ModelSelector[];
  humanoid: boolean;
  disabled?: boolean;
  embedded?: boolean;
  onChange: (patch: Partial<Fields>) => void;
}) {
  const { t } = useTranslation('workspace');
  const content = (
    <div className="space-y-3 text-xs">
      <GazeFields
        value={value}
        nodes={nodes}
        humanoid={humanoid}
        disabled={disabled}
        onChange={onChange}
      />
      <IkFields
        value={value.ik ?? []}
        nodes={nodes}
        humanoid={humanoid}
        disabled={disabled}
        onChange={(ik) => onChange({ ik })}
      />
    </div>
  );
  if (embedded) return content;
  return (
    <InspectorSection title={t('humanoidModel.title')} defaultOpen={false}>
      {content}
    </InspectorSection>
  );
}

export function SpringWindFields({
  value,
  disabled,
  onChange,
}: {
  value?: Vector;
  disabled?: boolean;
  onChange: (value: Vector | undefined) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <ModelVectorFields
      label={t('humanoidModel.wind')}
      value={value ?? [0, 0, 0]}
      disabled={disabled}
      onChange={(next) => {
        if (next.every(Number.isFinite)) onChange(next.every((n) => n === 0) ? undefined : next);
      }}
    />
  );
}
