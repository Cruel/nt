import {
  resolveStageParameter,
  stageParameterPath,
  stageParameterAccepts,
  type StageParameterAddress,
  type StageParameterUnit,
} from '../../../../shared/project-schema/stage-node-attachments';
import { ScrubNumberField } from './ScrubNumberField';
import { StageParameterControl } from './StageParameterControl';

const UNIT_STEP: Record<StageParameterUnit, number> = {
  artwork: 0.01,
  degrees: 1,
  direction: 0.1,
  hertz: 0.1,
  local: 1,
  'local-per-second': 1,
  'logical-pixels': 1,
  'mask-coordinates': 0.01,
  ratio: 0.01,
  srgb: 0.01,
};
const UNIT_SUFFIX: Partial<Record<StageParameterUnit, string>> = { degrees: '°', hertz: 'Hz' };

/** Edits one numeric control, with its range, unit and default from the parameter contract. */
export function StageParameterField({
  address,
  label,
  componentLabels = ['X', 'Y'],
  value,
  step,
  disabled,
  onScrub,
  onScrubCancel,
  onCommit,
}: {
  address: StageParameterAddress;
  label: string;
  componentLabels?: readonly [string, string];
  value: number | readonly number[] | undefined;
  step?: number;
  disabled: boolean;
  onScrub?: (next: number | [number, number]) => void;
  onScrubCancel?: () => void;
  onCommit: (next: number | [number, number]) => unknown;
}) {
  const descriptor = resolveStageParameter(address, 'authored');
  if (typeof descriptor === 'string') return null;
  const { domain, unit } = descriptor;
  const current = value ?? descriptor.default;
  const field = (
    key: string,
    ariaLabel: string,
    component: number,
    readOnly: boolean,
    commit: (next: number) => number | [number, number],
  ) => (
    <ScrubNumberField
      key={ariaLabel}
      label={key}
      ariaLabel={ariaLabel}
      value={component}
      min={domain.minimum ?? (domain.exclusiveMinimum === 0 ? 0.001 : domain.exclusiveMinimum)}
      max={domain.maximum}
      step={step ?? UNIT_STEP[unit]}
      suffix={UNIT_SUFFIX[unit]}
      disabled={disabled}
      readOnly={readOnly}
      onScrub={
        onScrub
          ? (next) => {
              const scrubbed = commit(next);
              if (stageParameterAccepts(descriptor, scrubbed)) onScrub(scrubbed);
            }
          : undefined
      }
      onScrubCancel={onScrubCancel}
      onCommit={async (next) => {
        const committed = commit(next);
        if (stageParameterAccepts(descriptor, committed)) await onCommit(committed);
      }}
    />
  );
  return (
    <StageParameterControl path={stageParameterPath(address)} label={label} value={current}>
      {({ value: shown, readOnly }) => {
        if (typeof shown === 'number') return field(label, label, shown, readOnly, (next) => next);
        const [x = 0, y = 0] = shown;
        return (
          <div className="grid grid-cols-2 gap-1">
            {field(componentLabels[0], `${label} X`, x, readOnly, (next) => [next, y])}
            {field(componentLabels[1], `${label} Y`, y, readOnly, (next) => [x, next])}
          </div>
        );
      }}
    </StageParameterControl>
  );
}
