import { useTranslation } from 'react-i18next';
import { Plus, X } from 'lucide-react';
import { Button } from '@/components/ui/button';
import { Label } from '@/components/ui/label';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { parseProjectNumberText } from '@/commands/project-number-input';
import { buildJsonPointer } from '@/project/json-pointer';
import { usePendingInputStore } from '@/workbench/pending-input-store';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { resolveMaterialData } from '../../../shared/project-schema/authoring-materials';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import {
  resolveStageParameterPath,
  stageNodeParameterPaths,
} from '../../../shared/project-schema/stage-node-attachments';
import { DurableStageInput, type StageFieldScope } from './DurableStageInput';

import { StagePointerBrushFields } from './inspector/StagePointerBrushFields';

type Driver = NonNullable<StageNodeData['reactiveDrivers']>[number];
type SpeechDriver = Extract<Driver, { type: 'speech-reactive' }>;

const properties = [
  'position',
  'rotationDeg',
  'scale',
  'pivot',
  'materialParameter',
  'stageParameter',
] as const;
const speechNumbers = [
  { key: 'threshold', fallback: 0.03, min: 0, max: 0.95 },
  { key: 'gain', fallback: 1, min: Number.MIN_VALUE, max: 16 },
  { key: 'attackMs', fallback: 35, min: 0, max: 1000 },
  { key: 'releaseMs', fallback: 140, min: 0, max: 2000 },
] as const;

function availableParameters(node: StageNodeData, project: AuthoringProject) {
  const counts = new Map<string, number>();
  for (const application of [
    node.materialApplication,
    node.flattenMaterialApplication,
    node.mesh?.materialApplication,
    node.layoutSurface?.materialApplication,
  ]) {
    if (!application) continue;
    const material = resolveMaterialData(project, application.material.$ref.id).data;
    for (const [name, parameter] of Object.entries(material?.parameters ?? {})) {
      const override = application.parameters[name];
      if (
        parameter.type === 'float' &&
        !parameter.binding &&
        (!override || (override.type === 'float' && override.source.kind === 'literal'))
      )
        counts.set(name, (counts.get(name) ?? 0) + 1);
    }
  }
  return [...counts]
    .filter(([, count]) => count === 1)
    .map(([name]) => name)
    .sort();
}

export function StageReactiveDriverInspector({
  node,
  project,
  scope,
  derivedBounds,
  defaultBounds,
  disabled,
  hideHeader = false,
  onCommit,
}: {
  node: StageNodeData;
  project: AuthoringProject;
  scope: StageFieldScope;
  derivedBounds: boolean;
  defaultBounds: NonNullable<StageNodeData['bounds']>;
  disabled: boolean;
  hideHeader?: boolean;
  onCommit: (drivers: StageNodeData['reactiveDrivers']) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const drivers = node.reactiveDrivers ?? [];
  const driverPrefix = buildJsonPointer(scope.pathParts);
  const hasPendingDrivers = usePendingInputStore((state) =>
    Object.keys(state.entriesBySaveUnitId[scope.saveUnitId] ?? {}).some((path) =>
      path.startsWith(`${driverPrefix}/`),
    ),
  );
  const parameters = availableParameters(node, project);
  const stageParameters = stageNodeParameterPaths(node, 'reactive-driver');
  const stageParameterType = (path: string): 'number' | 'vector2' => {
    const found = resolveStageParameterPath(path, 'reactive-driver');
    return typeof found !== 'string' && found.type === 'vector2' ? 'vector2' : 'number';
  };
  const update = (index: number, driver: Driver) =>
    onCommit(drivers.map((candidate, i) => (index === i ? driver : candidate)));
  const number = (
    index: number,
    label: string,
    field: string[],
    value: number,
    onValue: (next: number) => Promise<boolean>,
    min?: number,
    max?: number,
  ) => (
    <Label
      key={field.join('/')}
      className="block space-y-1 text-[11px] font-normal text-muted-foreground"
    >
      <span className="block">{label}</span>
      <DurableStageInput
        scope={scope}
        field={[String(index), ...field]}
        inputMode="decimal"
        className="h-6 font-mono text-xs text-foreground"
        value={String(value)}
        disabled={disabled}
        code="editor.pending-input.number.invalid"
        validate={(raw) => parseProjectNumberText(raw, { mode: 'decimal', min, max }) !== undefined}
        onCommit={(raw) => onValue(Number(raw))}
      />
    </Label>
  );
  const changeProperty = (
    driver: SpeechDriver,
    property: SpeechDriver['property'],
  ): SpeechDriver => {
    const { property: _, amplitude, ...rest } = driver;
    if (property === 'materialParameter')
      return {
        ...rest,
        property,
        parameter: parameters[0]!,
        amplitude: Array.isArray(amplitude) ? amplitude[0] : amplitude,
      };
    if (property === 'stageParameter') {
      const parameter = stageParameters[0]!;
      const scalar = stageParameterType(parameter) === 'number';
      const first = Array.isArray(amplitude) ? amplitude[0] : amplitude;
      const second = Array.isArray(amplitude) ? amplitude[1] : 0;
      return {
        ...rest,
        property,
        parameter,
        amplitude: scalar ? first : ([first, second] as [number, number]),
      } as SpeechDriver;
    }
    const { parameter: _parameter, ...fields } = rest as typeof rest & { parameter?: string };
    return {
      ...fields,
      property,
      amplitude: Array.isArray(amplitude)
        ? [amplitude[0], amplitude[1], amplitude[2] ?? 0]
        : [amplitude, 0, 0],
    };
  };
  return (
    <div data-workbench-anchor="reactiveDrivers" className="space-y-2 text-xs">
      {!hideHeader && <h3 className="font-medium">{t('reactiveDrivers.title')}</h3>}
      {drivers.map((driver, index) => (
        <div
          key={index}
          className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0"
        >
          <div className="flex items-center justify-between gap-2">
            <span className="font-medium text-foreground">
              {driver.type === 'speech-reactive'
                ? t('reactiveDrivers.speech')
                : driver.type === 'spring'
                  ? t('simulationSurface.spring')
                  : driver.type}
            </span>
            {(driver.type === 'speech-reactive' || driver.type === 'spring') && (
              <Button
                type="button"
                size="xs"
                variant="ghost"
                disabled={disabled || hasPendingDrivers}
                onClick={async () => {
                  const next = drivers.filter((_, i) => i !== index);
                  await onCommit(next.length ? next : undefined);
                }}
              >
                <X className="size-3" aria-hidden="true" />
                {t('reactiveDrivers.remove')}
              </Button>
            )}
          </div>
          {driver.type === 'spring' && (
            <>
              <div className="grid grid-cols-2 gap-1.5">
                {(['stiffness', 'dampingRatio', 'maxDisplacement'] as const).map((key) =>
                  number(
                    index,
                    t(`simulationSurface.${key}`),
                    [key],
                    driver[key],
                    (value) => update(index, { ...driver, [key]: value }),
                    Number.MIN_VALUE,
                  ),
                )}
              </div>
              <StagePointerBrushFields
                value={driver.pointerBrush}
                scope={{ ...scope, pathParts: [...scope.pathParts, String(index), 'pointerBrush'] }}
                disabled={disabled}
                derivedBounds={derivedBounds}
                defaultBounds={defaultBounds}
                onCommit={(pointerBrush) => update(index, { ...driver, pointerBrush })}
              />
            </>
          )}
          {driver.type === 'speech-reactive' && (
            <>
              <div className="space-y-1">
                <span className="block text-[11px] text-muted-foreground">
                  {t('reactiveDrivers.property')}
                </span>
                <Select
                  items={properties.map((value) => ({
                    value,
                    label: t(`reactiveDrivers.${value}`),
                  }))}
                  value={driver.property}
                  disabled={disabled}
                  onValueChange={(property) => {
                    if (property && property !== driver.property)
                      void update(index, changeProperty(driver, property));
                  }}
                >
                  <SelectTrigger
                    size="sm"
                    aria-label={t('reactiveDrivers.property')}
                    className="w-full"
                  >
                    <SelectValue />
                  </SelectTrigger>
                  <SelectContent>
                    {properties.map((property) => (
                      <SelectItem
                        key={property}
                        value={property}
                        disabled={
                          (property === 'materialParameter' &&
                            parameters.length === 0 &&
                            driver.property !== property) ||
                          (property === 'stageParameter' &&
                            stageParameters.length === 0 &&
                            driver.property !== property)
                        }
                      >
                        {t(`reactiveDrivers.${property}`)}
                      </SelectItem>
                    ))}
                  </SelectContent>
                </Select>
              </div>
              {(driver.property === 'materialParameter' ||
                driver.property === 'stageParameter') && (
                <div className="space-y-1">
                  <span className="block text-[11px] text-muted-foreground">
                    {t('reactiveDrivers.parameter')}
                  </span>
                  <Select
                    items={[
                      ...new Set([
                        driver.parameter,
                        ...(driver.property === 'stageParameter' ? stageParameters : parameters),
                      ]),
                    ].map((value) => ({
                      value,
                      label: value,
                    }))}
                    value={driver.parameter}
                    disabled={disabled}
                    onValueChange={(parameter) => {
                      if (!parameter) return;
                      if (driver.property === 'stageParameter') {
                        const scalar = stageParameterType(parameter) === 'number';
                        const first = Array.isArray(driver.amplitude)
                          ? driver.amplitude[0]
                          : driver.amplitude;
                        const second = Array.isArray(driver.amplitude) ? driver.amplitude[1] : 0;
                        void update(index, {
                          ...driver,
                          parameter,
                          amplitude: scalar ? first : ([first, second] as [number, number]),
                        } as SpeechDriver);
                      } else {
                        void update(index, { ...driver, parameter });
                      }
                    }}
                  >
                    <SelectTrigger
                      size="sm"
                      aria-label={t('reactiveDrivers.parameter')}
                      className="w-full"
                    >
                      <SelectValue />
                    </SelectTrigger>
                    <SelectContent>
                      {[
                        ...new Set([
                          driver.parameter,
                          ...(driver.property === 'stageParameter' ? stageParameters : parameters),
                        ]),
                      ].map((parameter) => (
                        <SelectItem key={parameter} value={parameter}>
                          {parameter}
                        </SelectItem>
                      ))}
                    </SelectContent>
                  </Select>
                </div>
              )}
              <div className="grid grid-cols-2 gap-1.5">
                <div className="space-y-1">
                  <span className="block text-[11px] text-muted-foreground">
                    {t('reactiveDrivers.source')}
                  </span>
                  <Select
                    items={(['auto', 'voice', 'text'] as const).map((value) => ({
                      value,
                      label: t(`reactiveDrivers.${value}`),
                    }))}
                    value={driver.source ?? 'auto'}
                    disabled={disabled}
                    onValueChange={(source) => {
                      if (source) void update(index, { ...driver, source });
                    }}
                  >
                    <SelectTrigger
                      size="sm"
                      aria-label={t('reactiveDrivers.source')}
                      className="w-full"
                    >
                      <SelectValue />
                    </SelectTrigger>
                    <SelectContent>
                      {(['auto', 'voice', 'text'] as const).map((source) => (
                        <SelectItem key={source} value={source}>
                          {t(`reactiveDrivers.${source}`)}
                        </SelectItem>
                      ))}
                    </SelectContent>
                  </Select>
                </div>
                <div className="space-y-1">
                  <span className="block text-[11px] text-muted-foreground">
                    {t('reactiveDrivers.clock')}
                  </span>
                  <Select
                    items={[
                      { value: 'gameplay' as const, label: t('reactiveDrivers.gameplay') },
                      { value: 'unscaled' as const, label: t('reactiveDrivers.unscaled') },
                    ]}
                    value={driver.clock ?? 'gameplay'}
                    disabled={disabled}
                    onValueChange={(clock) => {
                      if (clock) void update(index, { ...driver, clock });
                    }}
                  >
                    <SelectTrigger
                      size="sm"
                      aria-label={t('reactiveDrivers.clock')}
                      className="w-full"
                    >
                      <SelectValue />
                    </SelectTrigger>
                    <SelectContent>
                      <SelectItem value="gameplay">{t('reactiveDrivers.gameplay')}</SelectItem>
                      <SelectItem value="unscaled">{t('reactiveDrivers.unscaled')}</SelectItem>
                    </SelectContent>
                  </Select>
                </div>
              </div>
              <div className="space-y-1">
                <span className="block text-[11px] text-muted-foreground">
                  {t('reactiveDrivers.speaker')}
                </span>
                <Select
                  items={[
                    { value: '__any__', label: t('reactiveDrivers.anySpeaker') },
                    ...(driver.speaker && !project.characters[driver.speaker]
                      ? [{ value: driver.speaker, label: driver.speaker }]
                      : []),
                    ...Object.values(project.characters).map(({ id, label }) => ({
                      value: id,
                      label,
                    })),
                  ]}
                  value={driver.speaker ?? '__any__'}
                  disabled={disabled}
                  onValueChange={(speaker) => {
                    if (speaker) {
                      const { speaker: _, ...rest } = driver;
                      void update(index, speaker === '__any__' ? rest : { ...rest, speaker });
                    }
                  }}
                >
                  <SelectTrigger
                    size="sm"
                    aria-label={t('reactiveDrivers.speaker')}
                    className="w-full"
                  >
                    <SelectValue />
                  </SelectTrigger>
                  <SelectContent>
                    <SelectItem value="__any__">{t('reactiveDrivers.anySpeaker')}</SelectItem>
                    {driver.speaker && !project.characters[driver.speaker] && (
                      <SelectItem value={driver.speaker}>{driver.speaker}</SelectItem>
                    )}
                    {Object.values(project.characters).map(({ id, label }) => (
                      <SelectItem key={id} value={id}>
                        {label}
                      </SelectItem>
                    ))}
                  </SelectContent>
                </Select>
              </div>
              <div className="grid grid-cols-2 gap-1.5">
                {speechNumbers.map(({ key, fallback, min, max }) =>
                  number(
                    index,
                    t(`reactiveDrivers.${key}`),
                    [key],
                    driver[key] ?? fallback,
                    (value) => update(index, { ...driver, [key]: value }),
                    min,
                    max,
                  ),
                )}
              </div>
              {typeof driver.amplitude === 'number'
                ? number(
                    index,
                    t('reactiveDrivers.amplitude'),
                    ['amplitude'],
                    driver.amplitude,
                    (amplitude) => update(index, { ...driver, amplitude } as SpeechDriver),
                  )
                : (() => {
                    const vectorAmplitude = driver.amplitude;
                    return (
                      <div
                        className={
                          vectorAmplitude.length === 2
                            ? 'grid grid-cols-2 gap-1'
                            : 'grid grid-cols-3 gap-1'
                        }
                      >
                        {vectorAmplitude.map((value, axis) =>
                          number(
                            index,
                            t('reactiveDrivers.axisAmplitude', { axis: ['X', 'Y', 'Z'][axis] }),
                            ['amplitude', String(axis)],
                            value,
                            (next) => {
                              const amplitude = [...vectorAmplitude];
                              amplitude[axis] = next;
                              return update(index, { ...driver, amplitude } as SpeechDriver);
                            },
                          ),
                        )}
                      </div>
                    );
                  })()}
            </>
          )}
        </div>
      ))}
      <Button
        type="button"
        size="xs"
        variant="outline"
        className="w-full"
        disabled={disabled || drivers.length >= 64}
        onClick={() =>
          void onCommit([
            ...drivers,
            {
              type: 'spring',
              property: 'position',
              stiffness: 120,
              dampingRatio: 0.7,
              maxDisplacement: 1,
            },
          ])
        }
      >
        <Plus className="size-3" aria-hidden="true" />
        {t('simulationSurface.addSpring')}
      </Button>
      <Button
        type="button"
        size="xs"
        variant="outline"
        className="w-full"
        disabled={disabled || drivers.length >= 64}
        onClick={() =>
          void onCommit([
            ...drivers,
            { type: 'speech-reactive', property: 'position', amplitude: [0, 0, 0] },
          ])
        }
      >
        <Plus className="size-3" aria-hidden="true" />
        {t('reactiveDrivers.addSpeech')}
      </Button>
    </div>
  );
}
