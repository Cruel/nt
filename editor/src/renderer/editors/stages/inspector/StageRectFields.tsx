import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { maximumLocalEdge } from '../../../../shared/project-schema/stage-node-attachments';
import { ScrubNumberField } from './ScrubNumberField';

type Rect = NonNullable<StageNodeData['bounds']>;

const AXES = [
  ['x', 'X'],
  ['y', 'Y'],
  ['width', 'W'],
  ['height', 'H'],
] as const;

/** Edits a node-local rectangle whose edges stay inside the supported range. */
export function StageRectFields({
  name,
  value,
  disabled,
  onScrub,
  onScrubCancel,
  onCommit,
}: {
  name: string;
  value: Rect;
  disabled: boolean;
  onScrub?: (next: Rect) => void;
  onScrubCancel?: () => void;
  onCommit: (next: Rect) => Promise<unknown>;
}) {
  return (
    <div role="group" aria-label={name} className="grid grid-cols-2 gap-1">
      {AXES.map(([key, label]) => (
        <ScrubNumberField
          key={key}
          label={label}
          ariaLabel={`${name} ${label}`}
          value={value[key]}
          min={key === 'width' || key === 'height' ? 0.001 : -maximumLocalEdge}
          max={
            key === 'x'
              ? maximumLocalEdge - value.width
              : key === 'y'
                ? maximumLocalEdge - value.height
                : key === 'width'
                  ? maximumLocalEdge - value.x
                  : maximumLocalEdge - value.y
          }
          step={1}
          disabled={disabled}
          onScrub={onScrub ? (next) => onScrub({ ...value, [key]: next }) : undefined}
          onScrubCancel={onScrubCancel}
          onCommit={(next) => onCommit({ ...value, [key]: next })}
        />
      ))}
    </div>
  );
}
