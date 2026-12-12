import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { parseProjectNumberText } from '@/commands/project-number-input';
import { buildJsonPointer } from '@/project/json-pointer';
import { usePendingInputStore } from '@/workbench/pending-input-store';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { resolveMaterialData } from '../../../shared/project-schema/authoring-materials';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { DurableStageInput, type StageFieldScope } from './DurableStageInput';

type Driver = NonNullable<StageNodeData['reactiveDrivers']>[number];
type SpeechDriver = Extract<Driver, { type: 'speech-reactive' }>;

const properties = ['position', 'rotationDeg', 'scale', 'pivot', 'materialParameter'] as const;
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
  disabled,
  onCommit,
}: {
  node: StageNodeData;
  project: AuthoringProject;
  scope: StageFieldScope;
  disabled: boolean;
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
    <Label key={field.join('/')}>
      {label}
      <DurableStageInput
        scope={scope}
        field={[String(index), ...field]}
        inputMode="decimal"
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
    const { parameter: _parameter, ...fields } = rest as typeof rest & { parameter?: string };
    return {
      ...fields,
      property,
      amplitude: Array.isArray(amplitude) ? amplitude : [amplitude, 0, 0],
    };
  };
  return (
    <section className="mt-4 space-y-2">
      <h3 className="font-medium">{t('reactiveDrivers.title')}</h3>
      {drivers.map((driver, index) => (
        <div key={index} className="space-y-2 border-t pt-2">
          <div className="flex items-center justify-between gap-2">
            <span>
              {driver.type === 'speech-reactive' ? t('reactiveDrivers.speech') : driver.type}
            </span>
            {driver.type === 'speech-reactive' && (
              <Button
                type="button"
                size="sm"
                variant="ghost"
                disabled={disabled || hasPendingDrivers}
                onClick={async () => {
                  const next = drivers.filter((_, i) => i !== index);
                  await onCommit(next.length ? next : undefined);
                }}
              >
                {t('reactiveDrivers.remove')}
              </Button>
            )}
          </div>
          {driver.type === 'speech-reactive' && (
            <>
              <Label>
                {t('reactiveDrivers.property')}
                <Select
                  value={driver.property}
                  disabled={disabled}
                  onValueChange={(property) => {
                    if (property && property !== driver.property)
                      void update(index, changeProperty(driver, property));
                  }}
                >
                  {properties.map((property) => (
                    <SelectItem
                      key={property}
                      value={property}
                      disabled={
                        property === 'materialParameter' &&
                        parameters.length === 0 &&
                        driver.property !== property
                      }
                    >
                      {t(`reactiveDrivers.${property}`)}
                    </SelectItem>
                  ))}
                </Select>
              </Label>
              {driver.property === 'materialParameter' && (
                <Label>
                  {t('reactiveDrivers.parameter')}
                  <Select
                    value={driver.parameter}
                    disabled={disabled}
                    onValueChange={(parameter) => {
                      if (parameter) void update(index, { ...driver, parameter });
                    }}
                  >
                    {[...new Set([driver.parameter, ...parameters])].map((parameter) => (
                      <SelectItem key={parameter} value={parameter}>
                        {parameter}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
              )}
              <Label>
                {t('reactiveDrivers.source')}
                <Select
                  value={driver.source ?? 'auto'}
                  disabled={disabled}
                  onValueChange={(source) => {
                    if (source) void update(index, { ...driver, source });
                  }}
                >
                  {(['auto', 'voice', 'text'] as const).map((source) => (
                    <SelectItem key={source} value={source}>
                      {t(`reactiveDrivers.${source}`)}
                    </SelectItem>
                  ))}
                </Select>
              </Label>
              <Label>
                {t('reactiveDrivers.speaker')}
                <Select
                  value={driver.speaker ?? '__any__'}
                  disabled={disabled}
                  onValueChange={(speaker) => {
                    if (speaker) {
                      const { speaker: _, ...rest } = driver;
                      void update(index, speaker === '__any__' ? rest : { ...rest, speaker });
                    }
                  }}
                >
                  <SelectItem value="__any__">{t('reactiveDrivers.anySpeaker')}</SelectItem>
                  {driver.speaker && !project.characters[driver.speaker] && (
                    <SelectItem value={driver.speaker}>{driver.speaker}</SelectItem>
                  )}
                  {Object.values(project.characters).map(({ id, label }) => (
                    <SelectItem key={id} value={id}>
                      {label}
                    </SelectItem>
                  ))}
                </Select>
              </Label>
              <Label>
                {t('reactiveDrivers.clock')}
                <Select
                  value={driver.clock ?? 'gameplay'}
                  disabled={disabled}
                  onValueChange={(clock) => {
                    if (clock) void update(index, { ...driver, clock });
                  }}
                >
                  <SelectItem value="gameplay">{t('reactiveDrivers.gameplay')}</SelectItem>
                  <SelectItem value="unscaled">{t('reactiveDrivers.unscaled')}</SelectItem>
                </Select>
              </Label>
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
              {driver.property === 'materialParameter'
                ? number(
                    index,
                    t('reactiveDrivers.amplitude'),
                    ['amplitude'],
                    driver.amplitude,
                    (amplitude) => update(index, { ...driver, amplitude }),
                  )
                : driver.amplitude.map((value, axis) =>
                    number(
                      index,
                      t('reactiveDrivers.axisAmplitude', { axis: ['X', 'Y', 'Z'][axis] }),
                      ['amplitude', String(axis)],
                      value,
                      (next) => {
                        const amplitude = [...driver.amplitude] as [number, number, number];
                        amplitude[axis] = next;
                        return update(index, { ...driver, amplitude });
                      },
                    ),
                  )}
            </>
          )}
        </div>
      ))}
      <Button
        type="button"
        size="sm"
        variant="outline"
        disabled={disabled || drivers.length >= 64}
        onClick={() =>
          void onCommit([
            ...drivers,
            { type: 'speech-reactive', property: 'position', amplitude: [0, 0, 0] },
          ])
        }
      >
        {t('reactiveDrivers.addSpeech')}
      </Button>
    </section>
  );
}
