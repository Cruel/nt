import { StageNodeSelector } from './StageNodeSelector';
import { useEffect, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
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
const input = 'block w-full rounded border bg-background px-2 py-1 text-xs';
const button = 'rounded border px-2 py-1 text-xs hover:bg-accent disabled:opacity-50';

function Choice({
  label,
  value,
  options,
  onChange,
}: {
  label: string;
  value: string;
  options: readonly { key: string; label: string }[];
  onChange: (value: string) => void;
}) {
  return (
    <label className="block text-xs">
      {label}
      <select
        className={input}
        value={value}
        onChange={(event) => onChange(event.currentTarget.value)}
      >
        {value && !options.some((option) => option.key === value) && (
          <option value={value}>{value}</option>
        )}
        {options.map((option) => (
          <option key={option.key} value={option.key}>
            {option.label}
          </option>
        ))}
      </select>
    </label>
  );
}

function NumberField({
  label,
  value,
  onChange,
  min,
  max,
  step = 'any',
}: {
  label: string;
  value: number;
  onChange: (value: number) => void;
  min?: number;
  max?: number;
  step?: number | 'any';
}) {
  return (
    <label className="block text-xs">
      {label}
      <input
        className={input}
        type="number"
        step={step}
        min={min}
        max={max}
        value={Number.isFinite(value) ? value : ''}
        onChange={(event) => onChange(event.currentTarget.valueAsNumber)}
      />
    </label>
  );
}

export function ModelVectorFields({
  label,
  value,
  onChange,
}: {
  label: string;
  value: Vector;
  onChange: (value: Vector) => void;
}) {
  return (
    <fieldset className="grid grid-cols-3 gap-1">
      <legend className="text-xs">{label}</legend>
      {(['X', 'Y', 'Z'] as const).map((axis, index) => (
        <NumberField
          key={axis}
          label={`${label} ${axis}`}
          value={value[index]!}
          onChange={(n) => {
            const next = [...value] as Vector;
            next[index] = n;
            onChange(next);
          }}
        />
      ))}
    </fieldset>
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
  onChange,
}: {
  target: Gaze;
  ik?: boolean;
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
        options={kinds.map((kind) => ({ key: kind, label: t(`humanoidModel.${kind}`) }))}
        onChange={(kind) =>
          onChange({ ...targetForKind(kind as Gaze['kind']), smoothMs: target.smoothMs })
        }
      />
      {target.kind === 'worldPoint' && (
        <ModelVectorFields
          label={t('humanoidModel.worldPoint')}
          value={target.position}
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
        <label className="block text-xs">
          {t('humanoidModel.anchor')}
          <input
            className={input}
            value={target.anchor}
            onChange={(event) => onChange({ ...target, anchor: event.currentTarget.value })}
          />
        </label>
      )}
      {(target.kind === 'stageNode' || target.kind === 'anchor') && (
        <ModelVectorFields
          label={t('humanoidModel.offset')}
          value={target.offset ?? [0, 0, 0]}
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
  onChange,
}: {
  label: string;
  value?: string;
  nodes: readonly ModelSelector[];
  onChange: (value: string) => void;
}) {
  return (
    <Choice
      label={label}
      value={value ?? ''}
      options={[{ key: '', label: '—' }, ...nodes]}
      onChange={onChange}
    />
  );
}

function GazeFields({
  value,
  nodes,
  humanoid,
  onChange,
}: {
  value: Fields;
  nodes: readonly ModelSelector[];
  humanoid: boolean;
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
    <fieldset className="space-y-2">
      <legend className="text-xs font-medium">{t('humanoidModel.gaze')}</legend>
      <TargetFields target={gaze} onChange={setGaze} />
      <NumberField
        label={t('humanoidModel.smoothMs')}
        min={0}
        max={4294967295}
        step={1}
        value={gaze.smoothMs ?? 0}
        onChange={(smoothMs) =>
          setGaze({ ...gaze, smoothMs: smoothMs === 0 ? undefined : smoothMs })
        }
      />
      <NodeChoice
        label={t('humanoidModel.head')}
        value={binding?.head}
        nodes={nodes}
        onChange={(head) => setBinding(head ? { ...binding, head } : undefined)}
      />
      {binding && (
        <>
          <NodeChoice
            label={t('humanoidModel.neck')}
            value={binding.neck}
            nodes={nodes.filter((node) => node.key !== binding.head)}
            onChange={(neck) => setBinding({ ...binding, neck: neck || undefined })}
          />
          <NodeChoice
            label={t('humanoidModel.chest')}
            value={binding.chest}
            nodes={nodes.filter((node) => node.key !== binding.head && node.key !== binding.neck)}
            onChange={(chest) => setBinding({ ...binding, chest: chest || undefined })}
          />
        </>
      )}
      <div className="flex gap-2">
        <button
          type="button"
          className={button}
          disabled={!value.gaze && !value.gazeBinding}
          onClick={() => {
            setGazeDraft({ kind: 'none' });
            setBindingDraft(undefined);
            pending.current.push(JSON.stringify([undefined, undefined]));
            onChange({ gaze: undefined, gazeBinding: undefined });
          }}
        >
          {t('humanoidModel.clearGaze')}
        </button>
      </div>
    </fieldset>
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
  onChange,
}: {
  chain: Ik;
  nodes: readonly ModelSelector[];
  humanoid: boolean;
  numericBindings?: boolean;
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
      onChange={(value) => onChange({ ...chain, [key]: value === fallback ? undefined : value })}
    />
  );
  return (
    <>
      <Choice
        label={t('humanoidModel.binding')}
        value={'limb' in binding ? binding.limb : 'explicit'}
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
        onChange={(target) => {
          if (target.kind === 'none' || target.kind === 'activeCamera') return;
          const { smoothMs: _smoothMs, ...intent } = target;
          onChange({ ...chain, target: intent });
        }}
      />
      <label className="flex items-center gap-2 text-xs">
        <input
          type="checkbox"
          checked={chain.poleVector !== undefined}
          onChange={(event) =>
            onChange({ ...chain, poleVector: event.currentTarget.checked ? [0, 0, 1] : undefined })
          }
        />
        {t('humanoidModel.poleVector')}
      </label>
      {chain.poleVector && (
        <ModelVectorFields
          label={t('humanoidModel.poleVector')}
          value={chain.poleVector}
          onChange={(poleVector) => onChange({ ...chain, poleVector })}
        />
      )}
      {number('weight', 1, 0, 1)}
      {number('twistAngleDeg', 0)}
      {number('soften', 1, 0, 1)}
      {number('smoothMs', 0, 0, 4294967295, 1)}
    </>
  );
}

function IkFields({
  value,
  nodes,
  humanoid,
  onChange,
}: {
  value: Ik[];
  nodes: readonly ModelSelector[];
  humanoid: boolean;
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
    <fieldset className="space-y-2">
      <legend className="text-xs font-medium">{t('humanoidModel.ik')}</legend>
      {draft.map((chain, index) => (
        <fieldset key={index} className="space-y-2 rounded border p-2">
          <legend className="text-xs">{t('humanoidModel.chain', { number: index + 1 })}</legend>
          <IkChainFields
            chain={chain}
            nodes={nodes}
            humanoid={humanoid}
            onChange={(next) => update(draft.map((item, i) => (i === index ? next : item)))}
          />
          <button
            type="button"
            className={button}
            onClick={() => update(draft.filter((_, i) => i !== index))}
          >
            {t('humanoidModel.removeChain')}
          </button>
        </fieldset>
      ))}
      <div className="flex gap-2">
        <button
          type="button"
          className={button}
          disabled={draft.length >= 4 || (!humanoid && nodes.length < 3)}
          onClick={() => update([...draft, defaultIk(humanoid, draft)])}
        >
          {t('humanoidModel.addChain')}
        </button>
      </div>
    </fieldset>
  );
}

export function HumanoidModelFields({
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
  return (
    <details>
      <summary>{t('humanoidModel.title')}</summary>
      <fieldset className="space-y-3" disabled={disabled}>
        <GazeFields value={value} nodes={nodes} humanoid={humanoid} onChange={onChange} />
        <IkFields
          value={value.ik ?? []}
          nodes={nodes}
          humanoid={humanoid}
          onChange={(ik) => onChange({ ik })}
        />
      </fieldset>
    </details>
  );
}

export function SpringWindFields({
  value,
  onChange,
}: {
  value?: Vector;
  onChange: (value: Vector | undefined) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <ModelVectorFields
      label={t('humanoidModel.wind')}
      value={value ?? [0, 0, 0]}
      onChange={(next) => {
        if (next.every(Number.isFinite)) onChange(next.every((n) => n === 0) ? undefined : next);
      }}
    />
  );
}
