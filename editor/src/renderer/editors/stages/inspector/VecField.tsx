import { cn } from '@/lib/utils';
import { ScrubNumberField, type ScrubAxis } from './ScrubNumberField';
import { StageParameterControl } from './StageParameterControl';

export type Vec3Tuple = [number, number, number];

export interface VecFieldProps {
  /** Address that bindings use for this field. It adds the source menu. */
  parameter?: string;
  label: string;
  value: readonly [number, number, number];
  dimensions: 2 | 3;
  min?: number;
  max?: number;
  step?: number;
  precision?: number;
  suffix?: string;
  disabled?: boolean;
  readOnly?: boolean;
  liveCommitDebounceMs?: number;
  onScrub?: (next: Vec3Tuple) => void;
  onScrubCancel?: () => void;
  onCommit: (next: Vec3Tuple) => void | Promise<unknown>;
  className?: string;
}

const AXES_2D: readonly ScrubAxis[] = ['x', 'y'];
const AXES_3D: readonly ScrubAxis[] = ['x', 'y', 'z'];

export function VecField({ parameter, ...props }: VecFieldProps) {
  if (!parameter) return <VecInputs {...props} />;
  return (
    <StageParameterControl
      path={parameter}
      label={props.label}
      value={props.value}
      components={props.dimensions}
    >
      {({ value, readOnly }) => <VecInputs {...props} value={value} readOnly={readOnly} />}
    </StageParameterControl>
  );
}

function VecInputs({
  label,
  value,
  dimensions,
  min,
  max,
  step = 0.1,
  precision = 3,
  suffix,
  disabled = false,
  readOnly,
  liveCommitDebounceMs,
  onScrub,
  onScrubCancel,
  onCommit,
  className,
}: Omit<VecFieldProps, 'parameter'>) {
  const axes = dimensions === 2 ? AXES_2D : AXES_3D;

  const replaceAxis = (index: number, nextComponent: number): Vec3Tuple => {
    const next: Vec3Tuple = [value[0], value[1], value[2]];
    next[index] = nextComponent;
    return next;
  };

  return (
    <div className={cn('space-y-1', className)}>
      <div className="text-[11px] text-muted-foreground">{label}</div>
      <div className={cn('grid gap-1', dimensions === 2 ? 'grid-cols-2' : 'grid-cols-3')}>
        {axes.map((axis, index) => (
          <ScrubNumberField
            key={axis}
            axis={axis}
            ariaLabel={`${label} ${axis.toUpperCase()}`}
            value={value[index] ?? 0}
            min={min}
            max={max}
            step={step}
            precision={precision}
            suffix={suffix}
            disabled={disabled}
            readOnly={readOnly}
            liveCommitDebounceMs={liveCommitDebounceMs}
            onScrub={onScrub ? (next) => onScrub(replaceAxis(index, next)) : undefined}
            onScrubCancel={onScrubCancel}
            onCommit={(next) => onCommit(replaceAxis(index, next))}
          />
        ))}
      </div>
    </div>
  );
}
