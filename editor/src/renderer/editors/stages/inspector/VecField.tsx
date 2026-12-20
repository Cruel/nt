import { cn } from '@/lib/utils';
import { ScrubNumberField, type ScrubAxis } from './ScrubNumberField';

export type Vec3Tuple = [number, number, number];

export interface VecFieldProps {
  label: string;
  value: readonly [number, number, number];
  dimensions: 2 | 3;
  min?: number;
  max?: number;
  step?: number;
  precision?: number;
  suffix?: string;
  disabled?: boolean;
  liveCommitDebounceMs?: number;
  onScrub?: (next: Vec3Tuple) => void;
  onScrubCancel?: () => void;
  onCommit: (next: Vec3Tuple) => void | Promise<unknown>;
  className?: string;
}

const AXES_2D: readonly ScrubAxis[] = ['x', 'y'];
const AXES_3D: readonly ScrubAxis[] = ['x', 'y', 'z'];

export function VecField({
  label,
  value,
  dimensions,
  min,
  max,
  step = 0.1,
  precision = 3,
  suffix,
  disabled = false,
  liveCommitDebounceMs,
  onScrub,
  onScrubCancel,
  onCommit,
  className,
}: VecFieldProps) {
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
