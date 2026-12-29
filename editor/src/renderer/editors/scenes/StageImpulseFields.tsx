import { useTranslation } from 'react-i18next';
import { parseProjectNumberText } from '@/commands/project-number-input';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { SceneData, SceneStepData } from '../../../shared/project-schema/authoring-scenes';
import { resolveStageParameterPath } from '../../../shared/project-schema/stage-node-attachments';
import { DurableStageInput, type StageFieldScope } from '../stages/DurableStageInput';
import { addressLabel } from '../stages/StageNodeSelector';
import { StageTargetSelect, stageNodeTargets } from './StagePlaybackFields';

type Step = Extract<SceneStepData, { type: 'inject-stage-impulse' }>;
type Impulse = Step['impulse'];
type Spring = Extract<Impulse, { kind: 'spring' }>;
type Channel = Spring['channel'];
type Owner = Step['owner'];

const owners = ['active-room', 'invocation', 'runtime-session'] as const;
const kinds = ['simulation', 'spring'] as const;
const simulationFields = [
  ['u', 0.5, 0, 1],
  ['v', 0.5, 0, 1],
  ['radius', 0.08, Number.MIN_VALUE, 1],
  ['strength', 0.05, -1, 1],
  ['dirX', 0],
  ['dirY', 0],
  ['dirZ', 0],
  ['flags', 0],
] as const;

const targetKey = (target: Step['target']) => target.slotId + ' / ' + addressLabel(target.address);
const channelKey = (channel: Channel) =>
  'parameter' in channel ? channel.property + '/' + channel.parameter : channel.property;

function targets(project: AuthoringProject, scene: SceneData, owner: Owner, kind: Impulse['kind']) {
  const channels = new Map<string, Map<string, Spring>>();
  const choices = stageNodeTargets(project, scene, owner, (node, key) => {
    if (kind === 'simulation') return Boolean(node.simulationSurface || node.particleEmitter);
    const options = channels.get(key) ?? new Map<string, Spring>();
    for (const driver of node.reactiveDrivers ?? []) {
      if (driver.type !== 'spring') continue;
      let impulse: Spring;
      if (driver.property === 'materialParameter') {
        impulse = {
          kind: 'spring',
          channel: { property: driver.property, parameter: driver.parameter },
          velocity: 0,
        };
      } else if (driver.property === 'stageParameter') {
        const parameter = resolveStageParameterPath(driver.parameter, 'reactive-driver');
        impulse =
          parameter && typeof parameter !== 'string' && parameter.type === 'vector2'
            ? {
                kind: 'spring',
                channel: { property: driver.property, parameter: driver.parameter },
                velocity: [0, 0],
              }
            : {
                kind: 'spring',
                channel: { property: driver.property, parameter: driver.parameter },
                velocity: 0,
              };
      } else {
        impulse = { kind: 'spring', channel: { property: driver.property }, velocity: [0, 0, 0] };
      }
      options.set(channelKey(impulse.channel), impulse);
    }
    channels.set(key, options);
    return options.size > 0;
  });
  return { choices, channels };
}

export function initialStageImpulse(project: AuthoringProject, scene: SceneData, step: Step): Step {
  for (const kind of kinds)
    for (const owner of owners) {
      const { choices, channels } = targets(project, scene, owner, kind);
      const target = choices.values().next().value;
      if (!target) continue;
      const impulse =
        kind === 'spring' ? channels.get(targetKey(target))?.values().next().value : step.impulse;
      if (impulse) return { ...step, owner, target, impulse };
    }
  return step;
}

export function StageImpulseFields({
  project,
  scene,
  scope,
  step,
  replace,
}: {
  project: AuthoringProject;
  scene: SceneData;
  scope: StageFieldScope;
  step: Step;
  replace: (step: Step) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const { impulse } = step;
  const currentTarget = targetKey(step.target);
  const { choices, channels } = targets(project, scene, step.owner, impulse.kind);
  const options = channels.get(currentTarget);
  const update = (impulse: Impulse) => replace({ ...step, impulse });

  const changeTarget = (owner: Owner, kind: Impulse['kind'], desired = step.target) => {
    const { choices, channels } = targets(project, scene, owner, kind);
    const target = choices.get(targetKey(desired)) ?? choices.values().next().value ?? desired;
    const springs = channels.get(targetKey(target));
    const next =
      kind === 'simulation'
        ? impulse.kind === kind
          ? impulse
          : ({ kind, u: 0.5, v: 0.5, radius: 0.08, strength: 0.05 } as const)
        : impulse.kind === kind &&
            springs?.has(channelKey(impulse.channel)) &&
            targetKey(target) === currentTarget &&
            owner === step.owner
          ? impulse
          : (springs?.values().next().value ??
            ({ kind, channel: { property: 'position' }, velocity: [0, 0, 0] } as Spring));
    void replace({ ...step, owner, target, impulse: next });
  };

  const label = (field: string) => t(`stageImpulse.${field}`);
  const number = (
    field: string[],
    name: string,
    value: number,
    change: (value: number) => Promise<boolean>,
    min?: number,
    max?: number,
    integer = false,
  ) => (
    <label className="block space-y-1 text-xs" key={field.join('/')}>
      <span>{name}</span>
      <DurableStageInput
        scope={scope}
        field={['impulse', ...field]}
        inputMode={integer ? 'numeric' : 'decimal'}
        value={String(value)}
        code="editor.pending-input.number.invalid"
        validate={(raw) =>
          parseProjectNumberText(raw, { min, max, mode: integer ? 'integer' : 'decimal' }) !==
          undefined
        }
        onCommit={(raw) => change(Number(raw))}
      />
    </label>
  );
  const channelLabel = (channel: Channel) =>
    'parameter' in channel
      ? `${t(`reactiveDrivers.${channel.property}`)} · ${channel.parameter}`
      : t(`reactiveDrivers.${channel.property}`);
  return (
    <section data-workbench-anchor="impulse" className="space-y-2">
      <div className="grid grid-cols-2 gap-2">
        <Select
          value={step.owner}
          items={owners.map((value) => ({ value, label: label(value) }))}
          onValueChange={(owner) => owner && changeTarget(owner, impulse.kind)}
        >
          <SelectTrigger aria-label={label('owner')}>
            <SelectValue />
          </SelectTrigger>
          <SelectContent>
            {owners.map((owner) => (
              <SelectItem key={owner} value={owner}>
                {label(owner)}
              </SelectItem>
            ))}
          </SelectContent>
        </Select>
        <Select
          value={impulse.kind}
          items={kinds.map((value) => ({ value, label: label(value) }))}
          onValueChange={(kind) => kind && changeTarget(step.owner, kind)}
        >
          <SelectTrigger aria-label={label('kind')}>
            <SelectValue />
          </SelectTrigger>
          <SelectContent>
            {kinds.map((kind) => (
              <SelectItem key={kind} value={kind}>
                {label(kind)}
              </SelectItem>
            ))}
          </SelectContent>
        </Select>
      </div>
      <StageTargetSelect
        label={label('target')}
        choices={choices}
        target={step.target}
        onChange={(target) => changeTarget(step.owner, impulse.kind, target)}
      />
      {impulse.kind === 'simulation' ? (
        <div className="grid grid-cols-2 gap-2">
          {simulationFields.map(([key, fallback, min, max]) =>
            number(
              [key],
              label(key),
              impulse[key] ?? fallback,
              (value) => update({ ...impulse, [key]: value }),
              min,
              max,
            ),
          )}
        </div>
      ) : (
        <>
          <Select
            value={channelKey(impulse.channel)}
            items={[
              ...[...(options ?? [])].map(([value, option]) => ({
                value,
                label: channelLabel(option.channel),
              })),
              ...(!options?.has(channelKey(impulse.channel))
                ? [{ value: channelKey(impulse.channel), label: channelLabel(impulse.channel) }]
                : []),
            ]}
            onValueChange={(key) => {
              const next = key && options?.get(key);
              if (next) void update(next);
            }}
          >
            <SelectTrigger aria-label={label('channel')}>
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              {!options?.has(channelKey(impulse.channel)) && (
                <SelectItem disabled value={channelKey(impulse.channel)}>
                  {channelLabel(impulse.channel)}
                </SelectItem>
              )}
              {[...(options ?? [])].map(([key, option]) => (
                <SelectItem key={key} value={key}>
                  {channelLabel(option.channel)}
                </SelectItem>
              ))}
            </SelectContent>
          </Select>
          {number(
            ['driverIndex'],
            label('driverIndex'),
            impulse.driverIndex ?? 0,
            (driverIndex) => update({ ...impulse, driverIndex: driverIndex || undefined }),
            0,
            64,
            true,
          )}
          <div className="grid grid-cols-3 gap-2">
            {typeof impulse.velocity === 'number'
              ? number(['velocity'], label('velocity'), impulse.velocity, (velocity) =>
                  update({ ...impulse, velocity } as Spring),
                )
              : impulse.velocity.map((value, index) =>
                  number(
                    ['velocity', String(index)],
                    t('stageImpulse.velocityAxis', { axis: ['X', 'Y', 'Z'][index] }),
                    value,
                    (next) => {
                      const velocity = [
                        ...(impulse.velocity as [number, number] | [number, number, number]),
                      ];
                      velocity[index] = next;
                      return update({ ...impulse, velocity } as Spring);
                    },
                  ),
                )}
          </div>
        </>
      )}
    </section>
  );
}
