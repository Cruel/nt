import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Switch } from '@/components/ui/switch';
import { parseProjectNumberText } from '@/commands/project-number-input';
import { selectPendingInput, usePendingInputStore } from '@/workbench/pending-input-store';
import { isValidEntityId } from '../../../shared/project-schema/authoring-common';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { TestExpectationData } from '../../../shared/project-schema/authoring-tests';
import {
  audioFilterBounds,
  audioFilterKindValues,
} from '../../../shared/project-schema/authoring-audio';

type Filter = TestExpectationData['audioFilter'];
type Desired = TestExpectationData['desiredAudio'];
type Owner = NonNullable<Desired['instanceOwner']>;
type Target = Filter['target'];
type Recovery = { owner: string; path: string };
const ownerKinds = ['session', 'current-room', 'named-room', 'scene', 'dialogue'] as const;
const purposes = ['music', 'ambience', 'voice', 'sound-effect'] as const;

function OperandInput<T extends string | number>({
  recovery,
  label,
  value,
  parse,
  onChange,
}: {
  recovery: Recovery;
  label: string;
  value: T;
  parse: (raw: string) => T | undefined;
  onChange: (value: T) => void;
}) {
  const pending = usePendingInputStore((state) =>
    selectPendingInput(state, recovery.owner, recovery.path),
  );
  const [editing, setEditing] = useState<string | null>(null);
  return (
    <Label>
      {label}
      <Input
        value={editing ?? pending?.value ?? String(value)}
        aria-invalid={!!pending}
        inputMode={typeof value === 'number' ? 'decimal' : undefined}
        onChange={(event) => {
          const raw = event.currentTarget.value;
          setEditing(raw);
          const parsed = parse(raw);
          if (parsed === undefined) {
            usePendingInputStore.getState().setPendingInput(recovery.owner, recovery.path, {
              value: raw,
              diagnosticCode:
                typeof value === 'number'
                  ? 'editor.pending-input.number.invalid'
                  : 'editor.pending-input.invalid',
            });
          } else {
            usePendingInputStore.getState().clearPendingInput(recovery.owner, recovery.path);
            if (parsed !== value) onChange(parsed);
          }
        }}
        onBlur={() => setEditing(null)}
      />
    </Label>
  );
}

function Picker<T extends string>({
  label,
  value,
  options,
  onChange,
  disabled,
}: {
  label: string;
  value: T;
  options: readonly { value: T; label: string; disabled?: boolean }[];
  onChange: (value: T) => void;
  disabled?: boolean;
}) {
  return (
    <Label>
      {label}
      <select
        className="w-full rounded border bg-background p-1"
        value={value}
        disabled={disabled}
        onChange={(event) => onChange(event.currentTarget.value as T)}
      >
        {options.map((option) => (
          <option key={option.value} value={option.value} disabled={option.disabled}>
            {option.label}
          </option>
        ))}
      </select>
    </Label>
  );
}

function OwnerPicker({
  project,
  label,
  value,
  onChange,
  optional,
}: {
  project: AuthoringProject;
  label: string;
  value: Owner | undefined;
  onChange: (value: Owner | undefined) => void;
  optional?: boolean;
}) {
  const { t } = useTranslation('workspace');
  const records = {
    'named-room': project.rooms,
    scene: project.scenes,
    dialogue: project.dialogues,
  };
  const makeOwner = (kind: Owner['kind'], id?: string): Owner => {
    if (kind === 'named-room') return { kind, room: id ?? Object.keys(records[kind])[0]! };
    if (kind === 'scene') return { kind, scene: id ?? Object.keys(records[kind])[0]! };
    if (kind === 'dialogue') return { kind, dialogue: id ?? Object.keys(records[kind])[0]! };
    return { kind };
  };
  const kind = value?.kind ?? 'none';
  const id =
    value &&
    ('room' in value
      ? value.room
      : 'scene' in value
        ? value.scene
        : 'dialogue' in value
          ? value.dialogue
          : undefined);
  return (
    <>
      <Picker
        label={label}
        value={kind}
        options={[
          ...(optional ? [{ value: 'none' as const, label: t('audioExpectations.none') }] : []),
          ...ownerKinds.map((kind) => ({
            value: kind,
            label: t(`audioExpectations.${kind}`),
            disabled:
              kind in records &&
              !Object.keys(records[kind as keyof typeof records]).length &&
              value?.kind !== kind,
          })),
        ]}
        onChange={(kind) => onChange(kind === 'none' ? undefined : makeOwner(kind))}
      />
      {id !== undefined && kind !== 'none' && kind !== 'session' && kind !== 'current-room' && (
        <Picker
          label={t('audioExpectations.ownerRecord', { owner: label })}
          value={id}
          options={[
            ...(!records[kind][id] ? [{ value: id, label: id }] : []),
            ...Object.values(records[kind]).map(({ id, label }) => ({ value: id, label })),
          ]}
          onChange={(id) => onChange(makeOwner(kind, id))}
        />
      )}
    </>
  );
}

function useAudioFields(recovery: Recovery) {
  const { t } = useTranslation('workspace');
  const field = (name: string) => ({ ...recovery, path: recovery.path + '/' + name });
  const clear = (name = '') =>
    usePendingInputStore
      .getState()
      .clearPendingInputsByPrefix(recovery.owner, name ? field(name).path : recovery.path);
  const number = (
    name: string,
    value: number,
    onChange: (value: number) => void,
    min: number,
    max: number,
    integer = false,
  ) => (
    <OperandInput
      key={name}
      recovery={field(name)}
      label={t(`audioExpectations.${name.split('/').at(-1)}`)}
      value={value}
      parse={(raw) =>
        parseProjectNumberText(raw, { min, max, mode: integer ? 'integer' : 'decimal' })
      }
      onChange={onChange}
    />
  );
  const instanceId = (name: string, value: string, onChange: (value: string) => void) => (
    <OperandInput
      recovery={field(name)}
      label={t('audioExpectations.instanceId')}
      value={value}
      parse={(raw) => (isValidEntityId(raw) ? raw : undefined)}
      onChange={onChange}
    />
  );
  return { t, clear, number, instanceId };
}

export function AudioFilterExpectationFields({
  project,
  value,
  recovery,
  onChange,
}: {
  project: AuthoringProject;
  value: Filter;
  recovery: Recovery;
  onChange: (value: Filter) => void;
}) {
  const { t, clear, number, instanceId } = useAudioFields(recovery);
  const setTarget = (target: Target) => onChange({ ...value, target });
  const setKind = (kind: Filter['filterKind'], absent: boolean) => {
    for (const operand of ['cutoffHz', 'order', 'wet', 'roomSize', 'damping', 'width'])
      clear(operand);
    if (absent) onChange({ target: value.target, filterKind: kind, absent: true });
    else {
      const owner =
        !value.absent && value.declaringOwner ? { declaringOwner: value.declaringOwner } : {};
      if (kind === 'reverb')
        onChange({
          ...owner,
          target: value.target,
          filterKind: kind,
          absent: false,
          roomSize: 0.5,
          damping: 0.5,
          wet: 1,
          width: 1,
        });
      else
        onChange({
          ...owner,
          target: value.target,
          filterKind: kind === 'any' ? 'low-pass' : kind,
          absent: false,
          cutoffHz: 1000,
          order: 2,
          wet: 1,
        });
    }
  };
  return (
    <div className="space-y-2">
      <Picker
        label={t('audioExpectations.target')}
        value={value.target.kind}
        options={(['bus', 'instance'] as const).map((kind) => ({
          value: kind,
          label: t(`audioExpectations.${kind}`),
        }))}
        onChange={(kind) => {
          if (kind === value.target.kind) return;
          clear('target');
          setTarget(
            kind === 'bus'
              ? { kind, purpose: 'music' }
              : { kind, instanceOwner: { kind: 'session' }, instanceId: 'background-music' },
          );
        }}
      />
      {value.target.kind === 'bus' ? (
        <Picker
          label={t('audioExpectations.purpose')}
          value={value.target.purpose}
          options={purposes.map((purpose) => ({
            value: purpose,
            label: t(`audioExpectations.${purpose}`),
          }))}
          onChange={(purpose) => setTarget({ kind: 'bus', purpose })}
        />
      ) : (
        <>
          <OwnerPicker
            project={project}
            label={t('audioExpectations.instanceOwner')}
            value={value.target.instanceOwner}
            onChange={(instanceOwner) =>
              instanceOwner &&
              value.target.kind === 'instance' &&
              setTarget({ ...value.target, instanceOwner })
            }
          />
          {instanceId('target/instanceId', value.target.instanceId, (instanceId) => {
            if (value.target.kind === 'instance') setTarget({ ...value.target, instanceId });
          })}
        </>
      )}
      <Label className="flex items-center gap-2">
        <Switch
          checked={value.absent}
          onCheckedChange={(absent) => setKind(value.filterKind, absent)}
        />
        {t('audioExpectations.absent')}
      </Label>
      <Picker
        label={t('audioExpectations.filterKind')}
        value={value.filterKind}
        options={[...audioFilterKindValues, ...(value.absent ? ['any' as const] : [])].map(
          (kind) => ({
            value: kind,
            label: t(`audioExpectations.${kind}`),
          }),
        )}
        onChange={(kind) => {
          if (kind !== value.filterKind) setKind(kind, value.absent);
        }}
      />
      {!value.absent && (
        <>
          <OwnerPicker
            project={project}
            label={t('audioExpectations.declaringOwner')}
            value={value.declaringOwner}
            optional
            onChange={(declaringOwner) => {
              const { declaringOwner: _, ...rest } = value;
              onChange(declaringOwner ? { ...rest, declaringOwner } : rest);
            }}
          />
          {value.filterKind === 'reverb' ? (
            (['roomSize', 'damping', 'wet', 'width'] as const).map((name) =>
              number(name, value[name], (next) => onChange({ ...value, [name]: next }), 0, 1),
            )
          ) : (
            <>
              {number(
                'cutoffHz',
                value.cutoffHz,
                (cutoffHz) => onChange({ ...value, cutoffHz }),
                ...audioFilterBounds.cutoffHz,
              )}
              <Picker
                label={t('audioExpectations.order')}
                value={String(value.order)}
                options={[
                  { value: '2', label: '2' },
                  { value: '4', label: '4' },
                ]}
                onChange={(order) => onChange({ ...value, order: order === '4' ? 4 : 2 })}
              />
              {number('wet', value.wet, (wet) => onChange({ ...value, wet }), 0, 1)}
            </>
          )}
        </>
      )}
    </div>
  );
}

export function DesiredAudioExpectationFields({
  project,
  value,
  recovery,
  onChange,
}: {
  project: AuthoringProject;
  value: Desired;
  recovery: Recovery;
  onChange: (value: Desired) => void;
}) {
  const { t, clear, number, instanceId } = useAudioFields(recovery);
  const assets = Object.values(project.assets).filter((record) => record.data.kind === 'audio');
  const identity = {
    instanceId: value.instanceId,
    ...(value.instanceOwner ? { instanceOwner: value.instanceOwner } : {}),
  };
  return (
    <div className="space-y-2">
      <OwnerPicker
        project={project}
        label={t('audioExpectations.instanceOwner')}
        value={value.instanceOwner}
        optional={value.instanceId === 'background-music'}
        onChange={(instanceOwner) => {
          const { instanceOwner: _, ...rest } = value;
          onChange(instanceOwner ? { ...rest, instanceOwner } : rest);
        }}
      />
      {instanceId('instanceId', value.instanceId, (instanceId) =>
        onChange({
          ...value,
          instanceId,
          ...(!value.instanceOwner && instanceId !== 'background-music'
            ? { instanceOwner: { kind: 'session' as const } }
            : {}),
        }),
      )}
      <Label className="flex items-center gap-2">
        <Switch
          checked={value.absent}
          disabled={value.absent && assets.length === 0}
          onCheckedChange={(absent) => {
            clear('loopRange');
            onChange(
              absent
                ? { ...identity, absent: true }
                : {
                    ...identity,
                    absent: false,
                    asset: assets[0]!.id,
                    purpose: 'music',
                  },
            );
          }}
        />
        {t('audioExpectations.absent')}
      </Label>
      {!value.absent && (
        <>
          <Picker
            label={t('audioExpectations.asset')}
            value={value.asset}
            options={[
              ...(!assets.some((asset) => asset.id === value.asset)
                ? [{ value: value.asset, label: value.asset }]
                : []),
              ...assets.map(({ id, label }) => ({ value: id, label })),
            ]}
            onChange={(asset) => onChange({ ...value, asset })}
          />
          <Picker
            label={t('audioExpectations.purpose')}
            value={value.purpose}
            options={(['music', 'ambience'] as const).map((purpose) => ({
              value: purpose,
              label: t(`audioExpectations.${purpose}`),
            }))}
            onChange={(purpose) => onChange({ ...value, purpose })}
          />
          <Picker
            label={t('audioExpectations.loopRange')}
            value={typeof value.loopRange === 'object' ? 'custom' : (value.loopRange ?? 'none')}
            options={[
              { value: 'none', label: t('audioExpectations.none') },
              { value: 'full', label: t('audioPlayback.full') },
              { value: 'custom', label: t('audioPlayback.custom') },
            ]}
            onChange={(mode) => {
              clear('loopRange');
              const { loopRange: _, ...rest } = value;
              onChange(
                mode === 'none'
                  ? rest
                  : { ...rest, loopRange: mode === 'full' ? 'full' : { startMs: 0, endMs: 1000 } },
              );
            }}
          />
          {typeof value.loopRange === 'object' &&
            (['startMs', 'endMs'] as const).map((key) => {
              const range = value.loopRange as { startMs: number; endMs: number };
              return number(
                'loopRange/' + key,
                range[key],
                (next) => onChange({ ...value, loopRange: { ...range, [key]: next } }),
                key === 'startMs' ? 0 : range.startMs + 1,
                key === 'startMs' ? range.endMs - 1 : Number.MAX_SAFE_INTEGER,
                true,
              );
            })}
        </>
      )}
    </div>
  );
}
