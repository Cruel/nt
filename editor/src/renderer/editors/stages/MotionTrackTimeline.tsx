import {
  resolveStageParameterPath,
  stageNodeParameterPaths,
  stageParameterPaths,
} from '../../../shared/project-schema/stage-node-attachments';
import { createContext, useContext, useEffect, useRef, useState, type ReactNode } from 'react';
import {
  registerSpeculativeGesture,
  registerSpeculativeQueue,
} from '@/commands/speculative-gesture';
import { useCommandStore } from '@/commands/command-store';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import { spatialEditSaveUnit } from '@/project/spatial-edit-owner';
import { useProjectStore } from '@/project/project-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { buildMotionTrackDetailTab } from '@/workbench/editor-registry';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { MotionSegmentData } from '../../../shared/project-schema/authoring-motion-tracks';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { FocusedPreviewPlayhead, type TimelineView } from './FocusedPreviewPlayhead';
import { uniqueSpatialId } from './spatial-record-editing';
import {
  asInlineTrack,
  commitMotionTracks,
  createInlineTrack,
  editFrame,
  editSegment,
  easingPresets,
  initialFrameValue,
  normalizeTrack,
  nodeTargets,
  properties,
  requiresReplace,
  updateMarker,
  type InlineTrack,
  type Frame,
  type Marker,
  type Target,
  type TrackOwner,
} from './motion-track-editing';

const control = 'max-w-full rounded border bg-background px-1.5 py-0.5 text-xs disabled:opacity-50';
const action = 'rounded px-2 py-1 hover:bg-muted disabled:opacity-50';
const emptyNodes: StageNodeData[] = [];
const emptyTracks: InlineTrack[] = [];
const targetName = (target: Target) => (target === 'self' ? 'self' : target.join(' / '));
const errorText = (error: unknown) => (error instanceof Error ? error.message : String(error));
const parameterValueKind = (value: Frame['value']) =>
  Array.isArray(value) ? `vec${value.length}` : typeof value === 'object' ? 'color' : 'number';
function parameterDefault(kind: string): Frame['value'] {
  switch (kind) {
    case 'color':
      return { r: 1, g: 1, b: 1, a: 1 };
    case 'vec2':
      return [0, 0];
    case 'vec3':
      return [0, 0, 0];
    case 'vec4':
      return [0, 0, 0, 0];
    default:
      return 1;
  }
}
const noNodes: readonly StageNodeData[] = [];
const TimelineNodes = createContext<readonly StageNodeData[]>([]);
/** The Stage parameters of a target. A node outside this owner may carry any of them. */
function targetParameters(nodes: readonly StageNodeData[], target: Target): string[] {
  let found: StageNodeData | undefined;
  let level = nodes;
  for (const id of target === 'self' ? [] : target) {
    found = level.find((node) => node.id === id);
    level = found?.children ?? [];
  }
  return found
    ? stageNodeParameterPaths(found, 'motion-track')
    : stageParameterPaths('motion-track');
}
const isNumericParameter = (path: string) => {
  const found = resolveStageParameterPath(path, 'motion-track');
  return typeof found !== 'string' && found.type === 'number';
};
function stageParameterDefault(path: string): Frame['value'] {
  const found = resolveStageParameterPath(path, 'motion-track');
  if (typeof found === 'string') throw new Error('Unknown Stage parameter.');
  return typeof found.default === 'number'
    ? found.default
    : ([...found.default] as [number, number] | [number, number, number]);
}
const TimelineError = createContext<(message: string) => void>(() => undefined);
const TimelineRange = createContext<TimelineView>({ start: 0, end: 1000, sample: null });

/** A draft may not cross an acknowledged Project revision, session switch,
 * or window focus loss, even when its specific track happens to be unchanged. */
function beginTimelineGesture(cancel: () => void): (() => void) | null {
  const project = useProjectStore.getState();
  const working = useCommandStore.getState().nativeWorkingRevision;
  const unregister = registerSpeculativeGesture(cancel);
  if (!unregister) return null;
  const check = () => {
    const current = useProjectStore.getState();
    if (
      current.projectInstanceId !== project.projectInstanceId ||
      current.projectSessionId !== project.projectSessionId ||
      current.projectRevision !== project.projectRevision ||
      useCommandStore.getState().nativeWorkingRevision !== working
    )
      cancel();
  };
  const unsubProject = useProjectStore.subscribe(check);
  const unsubCommand = useCommandStore.subscribe(check);
  window.addEventListener('blur', cancel);
  return () => {
    unregister();
    unsubProject();
    unsubCommand();
    window.removeEventListener('blur', cancel);
  };
}

function Lane({ children }: { children: ReactNode }) {
  const { start, end, sample } = useContext(TimelineRange);
  return (
    <div className="relative mx-2 h-6 overflow-hidden rounded bg-muted/50">
      {sample !== null && sample >= start && sample <= end && (
        <div
          aria-hidden="true"
          className="pointer-events-none absolute inset-y-0 z-10 w-px bg-foreground"
          style={{ left: `${((sample - start) / Math.max(1, end - start)) * 100}%` }}
        />
      )}
      {children}
    </div>
  );
}

/** A repeated stagger occurrence shares the authored template. Display its
 * scheduled interval without introducing a second independently editable track. */
function ScheduledLane({
  segment,
  target,
  offset,
}: {
  segment: Extract<MotionSegmentData, { target: Target }>;
  target: Target;
  offset: number;
}) {
  const { start, end } = useContext(TimelineRange);
  const span = Math.max(1, end - start);
  const left = (time: number) => `${((time - start) / span) * 100}%`;
  const label =
    segment.type === 'oscillate'
      ? `${targetName(target)} · ${segment.parameter ?? segment.kind} oscillation`
      : `${targetName(target)}${segment.modelMorph || segment.modelNode ? ` / ${segment.modelMorph ?? segment.modelNode}` : ''} · ${segment.property}${segment.parameter ? ` / ${segment.parameter}` : ''}`;
  return (
    <div className="grid grid-cols-[minmax(100px,1fr)_3fr] items-center gap-3" title={label}>
      <span className="truncate text-xs">{label}</span>
      <Lane>
        <div
          className="absolute inset-y-1 rounded bg-primary/25"
          style={{ left: left(offset), width: `${(segment.durationMs / span) * 100}%` }}
          title={`${offset}–${offset + segment.durationMs} ms`}
        />
        {segment.type === 'keyframes' &&
          segment.frames.map((frame) => (
            <span
              key={frame.timeMs}
              className="absolute top-1/2 size-2 -translate-x-1/2 -translate-y-1/2 rotate-45 bg-primary/70"
              style={{ left: left(offset + frame.timeMs) }}
              title={`${offset + frame.timeMs} ms · shared stagger template`}
            />
          ))}
      </Lane>
    </div>
  );
}

function Field({
  label,
  value,
  disabled,
  onValue,
  numeric = false,
}: {
  label: string;
  value: string | number;
  disabled: boolean;
  onValue: (value: string) => void;
  numeric?: boolean;
}) {
  const onError = useContext(TimelineError);
  const release = useRef<(() => void) | null>(null);
  useEffect(
    () => () => {
      release.current?.();
      release.current = null;
    },
    [value, disabled],
  );
  return (
    <label className="flex items-center gap-1 text-xs">
      <span>{label}</span>
      <input
        key={value}
        aria-label={label}
        className={`${control} w-24`}
        type={numeric ? 'number' : 'text'}
        defaultValue={value}
        disabled={disabled}
        onChange={(event) => {
          const input = event.currentTarget;
          if (release.current) return;
          release.current = beginTimelineGesture(() => {
            release.current?.();
            release.current = null;
            input.value = String(value);
          });
          if (!release.current) input.value = String(value);
        }}
        onBlur={(event) => {
          const next = event.currentTarget.value;
          const hadDraft = release.current !== null;
          release.current?.();
          release.current = null;
          if (next !== String(value)) {
            event.currentTarget.value = String(value);
            if (!disabled && hadDraft) {
              try {
                onValue(next);
              } catch (error) {
                onError(errorText(error));
              }
            }
          }
        }}
        onKeyDown={(event) => {
          if (event.key === 'Escape') {
            event.currentTarget.value = String(value);
            event.currentTarget.blur();
            event.stopPropagation();
          } else if (event.key === 'Enter') event.currentTarget.blur();
        }}
      />
    </label>
  );
}

function Choice({
  label,
  value,
  options,
  disabled,
  onValue,
}: {
  label: string;
  value: string;
  options: readonly (string | { value: string; label: string })[];
  disabled: boolean;
  onValue: (value: string) => void;
}) {
  return (
    <label className="flex items-center gap-1 text-xs">
      <span>{label}</span>
      <select
        aria-label={label}
        className={control}
        value={value}
        disabled={disabled}
        onChange={(event) => onValue(event.currentTarget.value)}
      >
        {options.map((option) =>
          typeof option === 'string' ? (
            <option key={option}>{option}</option>
          ) : (
            <option key={option.value} value={option.value}>
              {option.label}
            </option>
          ),
        )}
      </select>
    </label>
  );
}

function parseNumber(value: string) {
  if (!value.trim() || !Number.isFinite(Number(value))) throw new Error('Enter a finite number.');
  return Number(value);
}

function leaf(target: Target): MotionSegmentData {
  return createInlineTrack('new', target).root;
}

function appendChild(segment: MotionSegmentData, targets: Target[]): MotionSegmentData {
  if (!('children' in segment)) return segment;
  for (const target of targets.length ? targets : ['self' as const]) {
    for (const property of properties.filter(
      (item) => item !== 'materialParameter' && item !== 'stageParameter',
    )) {
      const child: MotionSegmentData = {
        type: 'keyframes',
        target,
        property,
        durationMs: 1000,
        frames: [{ timeMs: 0, value: initialFrameValue(property) }],
      };
      const root = { ...segment, children: [...segment.children, child] };
      try {
        normalizeTrack({ id: 'new', durationMs: root.durationMs, root });
        return root;
      } catch {
        /* Try the next channel rather than introduce an overlapping writer. */
      }
    }
  }
  throw new Error('No available Motion Track channel for this group.');
}

/** Locate only actual references, including typed Composition overrides/defaults. */
function referencedPresets(
  project: AuthoringProject,
  nodes: StageNodeData[],
  inputs: unknown,
): string[] {
  const ids = new Set<string>();
  const visited = new Set<string>();
  function refs(value: unknown) {
    if (!value || typeof value !== 'object') return;
    if ('$ref' in value) {
      const ref = value.$ref as { collection?: string; id?: string } | undefined;
      if (ref?.collection === 'motion-tracks' && ref.id && project['motion-tracks'][ref.id])
        ids.add(ref.id);
      if (ref?.collection === 'compositions' && ref.id && !visited.has(ref.id)) {
        visited.add(ref.id);
        refs(project.compositions[ref.id]?.data);
      }
      return;
    }
    Object.values(value).forEach(refs);
  }
  refs(nodes);
  refs(inputs);
  return [...ids];
}

function FrameDot({
  time,
  duration,
  disabled,
  label,
  onSelect,
  onMove,
}: {
  time: number;
  duration: number;
  disabled: boolean;
  label: string;
  onSelect: () => void;
  onMove: (time: number) => void;
}) {
  const { start, end } = useContext(TimelineRange);
  const span = Math.max(1, end - start);
  const [draft, setDraft] = useState<number | null>(null);
  const suppressClick = useRef(false);
  const gesture = useRef<{
    release: () => void;
    startX: number;
    time: number;
    move: (time: number) => void;
    span: number;
    width: number;
    pointerId: number;
  } | null>(null);
  const cancel = () => {
    gesture.current?.release();
    gesture.current = null;
    setDraft(null);
  };
  useEffect(() => () => gesture.current?.release(), []);
  useEffect(() => {
    if (disabled) {
      gesture.current?.release();
      gesture.current = null;
      setDraft(null);
    }
  }, [disabled]);
  const visible = (draft ?? time) >= start && (draft ?? time) <= end;
  return (
    <button
      type="button"
      aria-label={label}
      title={label}
      className="absolute top-1/2 size-3 -translate-x-1/2 -translate-y-1/2 rotate-45 border border-background bg-primary focus-visible:ring-2"
      style={{
        left: `${(((draft ?? time) - start) / span) * 100}%`,
        visibility: visible ? 'visible' : 'hidden',
      }}
      onClick={(event) => {
        // A synthesized click after retime must not select the obsolete
        // timestamp again while the native command is being acknowledged.
        if (!suppressClick.current || event.detail === 0) onSelect();
        suppressClick.current = false;
      }}
      onPointerDown={(event) => {
        suppressClick.current = false;
        if (disabled || event.button !== 0) return;
        const release = beginTimelineGesture(cancel);
        if (!release) return;
        gesture.current = {
          release,
          startX: event.clientX,
          time,
          move: onMove,
          span,
          width: event.currentTarget.parentElement?.getBoundingClientRect().width ?? 0,
          pointerId: event.pointerId,
        };
        onSelect();
        event.currentTarget.setPointerCapture?.(event.pointerId);
      }}
      onPointerMove={(event) => {
        const active = gesture.current;
        if (!active || event.pointerId !== active.pointerId) return;
        const width = active.width;
        if (width > 0)
          setDraft(
            Math.max(
              0,
              Math.min(
                duration,
                Math.round(active.time + ((event.clientX - active.startX) * active.span) / width),
              ),
            ),
          );
      }}
      onPointerUp={(event) => {
        const active = gesture.current;
        if (!active || event.pointerId !== active.pointerId || event.button !== 0) return;
        const width = active.width;
        const next = width
          ? Math.max(
              0,
              Math.min(
                duration,
                Math.round(active.time + ((event.clientX - active.startX) * active.span) / width),
              ),
            )
          : time;
        cancel();
        if (!disabled && next !== active.time) {
          suppressClick.current = true;
          active.move(next);
        }
      }}
      onPointerCancel={(event) => {
        if (event.pointerId === gesture.current?.pointerId) cancel();
      }}
      onLostPointerCapture={(event) => {
        if (event.pointerId === gesture.current?.pointerId) cancel();
      }}
      onKeyDown={(event) => {
        if (event.key === 'Escape') {
          cancel();
          event.stopPropagation();
        }
      }}
    />
  );
}

function SegmentRows({
  segment,
  path,
  targets,
  disabled,
  edit,
  remove,
  duration,
  offset = 0,
  displayTarget,
}: {
  segment: MotionSegmentData;
  path: number[];
  targets: Target[];
  disabled: boolean;
  edit: (path: number[], change: (segment: MotionSegmentData) => MotionSegmentData) => void;
  remove?: () => void;
  duration: number;
  offset?: number;
  displayTarget?: Target;
}) {
  const [selectedTime, setSelectedTime] = useState<number | null>(null);
  const { sample } = useContext(TimelineRange);
  const nodes = useContext(TimelineNodes);
  const selected =
    segment.type === 'keyframes'
      ? segment.frames.findIndex((frame) => frame.timeMs === selectedTime)
      : -1;
  const change = (fn: (segment: MotionSegmentData) => MotionSegmentData) => edit(path, fn);
  const target = 'target' in segment ? segment.target : (targets[0] ?? 'self');
  const changeKind = (kind: string) =>
    change((old) => {
      if (kind === 'keyframes') return { ...leaf(target), durationMs: old.durationMs };
      if (kind === 'oscillate')
        return {
          type: 'oscillate',
          target,
          durationMs: old.durationMs,
          kind: 'vertical',
          amplitude: 0.1,
          periodMs: 1000,
        };
      const children = 'children' in old ? old.children : [old];
      return kind === 'stagger'
        ? { type: 'stagger', durationMs: old.durationMs, stepMs: 100, children }
        : { type: kind as 'sequence' | 'parallel', durationMs: old.durationMs, children };
    });
  const setFrame = (index: number | null, next: Frame | null) => {
    change((old) => {
      if (old.type !== 'keyframes') throw new Error('Keyframe segment changed.');
      return editFrame(old, index, next);
    });
    setSelectedTime(next?.timeMs ?? null);
  };
  const frame =
    segment.type === 'keyframes' && selected >= 0 ? segment.frames[selected] : undefined;
  return (
    <div className="space-y-1" style={{ paddingLeft: path.length ? 12 : 0 }}>
      <div className="flex flex-wrap items-center gap-2">
        <Choice
          label="Segment"
          value={segment.type}
          options={['keyframes', 'oscillate', 'sequence', 'parallel', 'stagger']}
          disabled={disabled}
          onValue={changeKind}
        />
        <Field
          label="Duration (ms)"
          value={segment.durationMs}
          numeric
          disabled={disabled}
          onValue={(value) => change((old) => ({ ...old, durationMs: parseNumber(value) }))}
        />
        {remove && (
          <button type="button" className={action} disabled={disabled} onClick={remove}>
            Remove segment
          </button>
        )}
        {'target' in segment && !displayTarget && (
          <Choice
            label="Node"
            value={JSON.stringify(segment.target)}
            options={[
              ...targets,
              ...(!targets.some((item) => JSON.stringify(item) === JSON.stringify(segment.target))
                ? [segment.target]
                : []),
            ].map((item) => ({ value: JSON.stringify(item), label: targetName(item) }))}
            disabled={disabled}
            onValue={(value) => change((old) => ({ ...old, target: JSON.parse(value) as Target }))}
          />
        )}
        {'target' in segment && !displayTarget && targets.includes('self') && (
          <Field
            label="Relative node path (JSON)"
            value={JSON.stringify(segment.target)}
            disabled={disabled}
            onValue={(value) => change((old) => ({ ...old, target: JSON.parse(value) as Target }))}
          />
        )}
        {segment.type === 'keyframes' && (
          <>
            {segment.property !== 'model-morph-weight' && (
              <Field
                label="Model Node binding or name"
                value={segment.modelNode ?? ''}
                disabled={disabled}
                onValue={(value) =>
                  change((old) => {
                    if (old.type !== 'keyframes') return old;
                    const { modelNode: _, ...rest } = old;
                    const modelNode = value.trim();
                    return modelNode ? { ...rest, modelNode } : rest;
                  })
                }
              />
            )}
            <Field
              label="Model morph binding or name"
              value={segment.modelMorph ?? ''}
              disabled={disabled}
              onValue={(value) =>
                change((old) => {
                  if (old.type !== 'keyframes') return old;
                  const modelMorph = value.trim();
                  if (!modelMorph) throw new Error('Enter a Model morph binding or name.');
                  if (old.property === 'model-morph-weight') return { ...old, modelMorph };
                  const { modelNode: _node, parameter: _parameter, ...rest } = old;
                  return {
                    ...rest,
                    property: 'model-morph-weight',
                    modelMorph,
                    frames: old.frames.map((item) => ({ ...item, value: 0 })),
                  };
                })
              }
            />
            <Choice
              label="Property"
              value={segment.property}
              options={
                segment.modelNode
                  ? ['position', 'rotationDeg', 'scale']
                  : segment.property === 'model-morph-weight'
                    ? [...properties, 'model-morph-weight']
                    : properties
              }
              disabled={disabled}
              onValue={(value) =>
                change((old) => {
                  if (old.type !== 'keyframes') return old;
                  const property = value as typeof old.property;
                  const stageParameter =
                    property === 'stageParameter'
                      ? targetParameters(nodes, displayTarget ?? old.target)[0]
                      : undefined;
                  if (property === 'stageParameter' && !stageParameter)
                    throw new Error('This node has no Compositing or Deformation parameter.');
                  const { parameter: _parameter, modelMorph: _morph, ...rest } = old;
                  return {
                    ...rest,
                    property,
                    ...(property === 'model-morph-weight' ? { modelMorph: old.modelMorph } : {}),
                    ...(property === 'materialParameter' ? { parameter: 'value' } : {}),
                    ...(stageParameter ? { parameter: stageParameter } : {}),
                    frames: old.frames.map((item) => ({
                      ...item,
                      value: stageParameter
                        ? stageParameterDefault(stageParameter)
                        : initialFrameValue(property),
                    })),
                  };
                })
              }
            />
            {segment.property === 'stageParameter' && (
              <Choice
                label="Stage parameter"
                value={segment.parameter ?? ''}
                options={[
                  ...new Set([
                    ...targetParameters(nodes, displayTarget ?? segment.target),
                    ...(segment.parameter ? [segment.parameter] : []),
                  ]),
                ]}
                disabled={disabled}
                onValue={(parameter) =>
                  change((old) =>
                    old.type === 'keyframes'
                      ? {
                          ...old,
                          parameter,
                          frames: old.frames.map((item) => ({
                            ...item,
                            value: stageParameterDefault(parameter),
                          })),
                        }
                      : old,
                  )
                }
              />
            )}
            {segment.property === 'materialParameter' && (
              <>
                <Field
                  label="Parameter"
                  value={segment.parameter ?? ''}
                  disabled={disabled}
                  onValue={(value) => change((old) => ({ ...old, parameter: value }))}
                />
                <Choice
                  label="Parameter value type"
                  value={parameterValueKind(segment.frames[0]!.value)}
                  options={['number', 'vec2', 'vec3', 'vec4', 'color']}
                  disabled={disabled}
                  onValue={(value) =>
                    change((old) =>
                      old.type === 'keyframes'
                        ? {
                            ...old,
                            frames: old.frames.map((item) => ({
                              ...item,
                              value: parameterDefault(value),
                            })),
                          }
                        : old,
                    )
                  }
                />
              </>
            )}
          </>
        )}
      </div>
      {segment.type === 'keyframes' && (
        <>
          <div className="grid grid-cols-[minmax(100px,1fr)_3fr] items-center gap-3">
            <span className="truncate">
              {targetName(displayTarget ?? segment.target)}
              {segment.modelMorph || segment.modelNode
                ? ' / ' + (segment.modelMorph ?? segment.modelNode)
                : ''}{' '}
              · {segment.property}
              {segment.parameter ? ` / ${segment.parameter}` : ''}
            </span>
            <Lane>
              {segment.frames.map((item, i) => (
                <FrameDot
                  key={item.timeMs}
                  time={offset + item.timeMs}
                  duration={duration}
                  label={`Keyframe ${item.timeMs} ms`}
                  disabled={disabled}
                  onSelect={() => setSelectedTime(item.timeMs)}
                  onMove={(time) => setFrame(i, { ...item, timeMs: Math.max(0, time - offset) })}
                />
              ))}
            </Lane>
          </div>
          <div className="flex flex-wrap items-center gap-2">
            <button
              type="button"
              className={action}
              disabled={disabled || segment.frames.length >= 256}
              onClick={() => {
                let timeMs = Math.max(0, Math.min(segment.durationMs, (sample ?? offset) - offset));
                while (segment.frames.some((item) => item.timeMs === timeMs)) timeMs += 1;
                setFrame(null, { timeMs, value: segment.frames[0]!.value });
              }}
            >
              Add keyframe
            </button>
            {frame && selected >= 0 && (
              <>
                <Field
                  label="Keyframe time (ms)"
                  value={frame.timeMs}
                  numeric
                  disabled={disabled}
                  onValue={(value) => setFrame(selected, { ...frame, timeMs: parseNumber(value) })}
                />
                <Field
                  label="Keyframe value (JSON)"
                  value={JSON.stringify(frame.value)}
                  disabled={disabled}
                  onValue={(value) =>
                    setFrame(selected, { ...frame, value: JSON.parse(value) as Frame['value'] })
                  }
                />
                <Choice
                  label="Easing"
                  value={
                    typeof frame.easing === 'object' ? 'cubic-bezier' : (frame.easing ?? 'linear')
                  }
                  options={[...easingPresets, 'cubic-bezier']}
                  disabled={disabled}
                  onValue={(value) =>
                    setFrame(selected, {
                      ...frame,
                      easing:
                        value === 'cubic-bezier'
                          ? { x1: 0.25, y1: 0.1, x2: 0.25, y2: 1 }
                          : (value as Frame['easing']),
                    })
                  }
                />
                {typeof frame.easing === 'object' &&
                  (['x1', 'y1', 'x2', 'y2'] as const).map((axis) => (
                    <Field
                      key={axis}
                      label={axis}
                      value={typeof frame.easing === 'object' ? frame.easing[axis] : 0}
                      numeric
                      disabled={disabled}
                      onValue={(value) => {
                        if (typeof frame.easing === 'object')
                          setFrame(selected, {
                            ...frame,
                            easing: { ...frame.easing, [axis]: parseNumber(value) },
                          });
                      }}
                    />
                  ))}
                <button
                  type="button"
                  className={action}
                  disabled={disabled || segment.frames.length === 1}
                  onClick={() => {
                    setFrame(selected, null);
                    setSelectedTime(null);
                  }}
                >
                  Delete keyframe
                </button>
              </>
            )}
          </div>
        </>
      )}
      {segment.type === 'oscillate' && (
        <div className="flex flex-wrap items-center gap-2">
          <Choice
            label="Oscillation"
            value={segment.kind}
            options={['horizontal', 'vertical', 'scale', 'parameter']}
            disabled={disabled}
            onValue={(value) =>
              change((old) => {
                if (old.type !== 'oscillate') return old;
                const { parameter: _parameter, ...rest } = old;
                const kind = value as typeof segment.kind;
                if (kind !== 'parameter') return { ...rest, kind };
                const parameter = targetParameters(nodes, displayTarget ?? old.target).find(
                  isNumericParameter,
                );
                if (!parameter)
                  throw new Error('This node has no Compositing or Deformation parameter.');
                return { ...rest, kind, parameter, space: 'local' };
              })
            }
          />
          {segment.kind === 'parameter' && (
            <Choice
              label="Stage parameter"
              value={segment.parameter ?? ''}
              options={[
                ...new Set([
                  ...targetParameters(nodes, displayTarget ?? segment.target).filter(
                    isNumericParameter,
                  ),
                  ...(segment.parameter ? [segment.parameter] : []),
                ]),
              ]}
              disabled={disabled}
              onValue={(parameter) => change((old) => ({ ...old, parameter }))}
            />
          )}
          {(['amplitude', 'periodMs', 'phaseOffsetMs'] as const).map((field) => (
            <Field
              key={field}
              label={field}
              value={segment[field] ?? 0}
              numeric
              disabled={disabled}
              onValue={(value) => change((old) => ({ ...old, [field]: parseNumber(value) }))}
            />
          ))}
          <Choice
            label="Space"
            value={segment.space ?? 'local'}
            options={['local', 'viewport']}
            disabled={disabled}
            onValue={(value) => change((old) => ({ ...old, space: value as 'local' | 'viewport' }))}
          />
          <Choice
            label="Oscillation clock"
            value={segment.clock ?? 'gameplay'}
            options={['gameplay', 'unscaled']}
            disabled={disabled}
            onValue={(value) =>
              change((old) => ({ ...old, clock: value as 'gameplay' | 'unscaled' }))
            }
          />
        </div>
      )}
      {segment.type === 'oscillate' && (
        <ScheduledLane segment={segment} target={displayTarget ?? segment.target} offset={offset} />
      )}
      {'children' in segment && (
        <>
          {segment.type === 'stagger' && (
            <div className="flex flex-wrap items-center gap-2">
              <Field
                label="Stagger step (ms)"
                value={segment.stepMs}
                numeric
                disabled={disabled}
                onValue={(value) => change((old) => ({ ...old, stepMs: parseNumber(value) }))}
              />
              <Field
                label="Ordered targets (JSON)"
                value={JSON.stringify(segment.targets ?? [])}
                disabled={disabled}
                onValue={(value) =>
                  change((old) => {
                    if (old.type !== 'stagger') return old;
                    const targets = JSON.parse(value) as Target[];
                    const { targets: _targets, ...rest } = old;
                    return targets.length ? { ...rest, targets } : rest;
                  })
                }
              />
            </div>
          )}
          {segment.children.map((child, i) => (
            <SegmentRows
              key={i}
              segment={child}
              path={[...path, i]}
              targets={targets}
              disabled={disabled}
              edit={edit}
              duration={duration}
              displayTarget={segment.type === 'stagger' ? segment.targets?.[0] : undefined}
              offset={
                offset +
                (segment.type === 'sequence'
                  ? segment.children.slice(0, i).reduce((sum, item) => sum + item.durationMs, 0)
                  : segment.type === 'stagger'
                    ? i * segment.stepMs
                    : 0)
              }
              remove={
                segment.children.length > 1
                  ? () =>
                      change((old) =>
                        'children' in old
                          ? { ...old, children: old.children.filter((_, index) => i !== index) }
                          : old,
                      )
                  : undefined
              }
            />
          ))}
          {segment.type === 'stagger' &&
            segment.targets &&
            segment.children.length === 1 &&
            'target' in segment.children[0]! &&
            segment.targets
              .slice(1)
              .map((target, i) => (
                <ScheduledLane
                  key={i}
                  segment={segment.children[0] as Extract<MotionSegmentData, { target: Target }>}
                  target={target}
                  offset={offset + (i + 1) * segment.stepMs}
                />
              ))}
          <button
            type="button"
            className={action}
            disabled={disabled || (segment.type === 'stagger' && !!segment.targets?.length)}
            onClick={() => change((old) => appendChild(old, targets))}
          >
            Add segment
          </button>
        </>
      )}
    </div>
  );
}

export function MotionTrackTimeline({
  owner,
  tracks,
  nodes = emptyNodes,
  inputs,
  edit,
  lease,
  generation,
  previewDurationMs,
  autoPlay,
  liveModelAudition = false,
  initialSampleTimeMs,
  holdReplay,
  onPlayingChange,
  onError,
}: {
  owner: TrackOwner;
  tracks: InlineTrack[];
  nodes?: StageNodeData[];
  inputs?: unknown;
  edit: boolean;
  lease?: PreviewHostLease | null;
  generation?: number;
  previewDurationMs?: number;
  autoPlay?: boolean;
  liveModelAudition?: boolean;
  initialSampleTimeMs?: number | null;
  holdReplay?: boolean;
  onPlayingChange?: (playing: boolean) => void;
  onError: (message: string | null) => void;
}) {
  const project = useProjectStore((state) => state.admittedProject);
  const openTab = useWorkbenchStore((state) => state.openTab);
  const [selected, setSelected] = useState<string | null>(null);
  const [selectedPreset, setSelectedPreset] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  const pending = useRef<Promise<void> | null>(null);
  const preset = owner.collection === 'motion-tracks';
  const targets: Target[] = preset ? ['self'] : nodeTargets(nodes);
  const presetIds = !preset && project ? referencedPresets(project, nodes, inputs) : [];
  const referenced =
    selectedPreset && presetIds.includes(selectedPreset)
      ? project?.['motion-tracks'][selectedPreset]
      : undefined;
  const current = referenced
    ? asInlineTrack(referenced.id, referenced.data)
    : (tracks.find((track) => track.id === selected) ?? tracks[0]);
  const duration = Math.max(
    1,
    ...tracks.map((track) => track.durationMs),
    ...presetIds.map((id) => project!['motion-tracks'][id]!.data.durationMs),
    tracks.length || presetIds.length ? 0 : 1000,
  );
  const [view, setView] = useState<TimelineView>({ start: 0, end: duration, sample: null });
  const disabled = !edit || busy || !!referenced;
  useEffect(() => {
    const unregister = registerSpeculativeQueue({
      saveUnitId:
        owner.collection === 'motion-tracks'
          ? recordSaveUnitId(owner.collection, owner.id)
          : spatialEditSaveUnit(owner.collection, owner.id),
      pending: () => !!pending.current,
      flush: async () => {
        await pending.current;
      },
      clear: () => {},
    });
    return () => {
      // Released edits remain flushable by Save/Undo even after the tab
      // unmounts. The native command owns their final acknowledgment.
      if (pending.current) void pending.current.then(unregister, unregister);
      else unregister();
    };
  }, [owner.collection, owner.id]);
  function commit(label: string, change: () => InlineTrack[]) {
    if (!edit || busy || pending.current) return;
    try {
      const next = change();
      setBusy(true);
      const request = commitMotionTracks(owner, tracks, next, label);
      pending.current = request
        .then(
          () => onError(null),
          (error: unknown) => onError(errorText(error)),
        )
        .finally(() => {
          pending.current = null;
          setBusy(false);
        });
    } catch (error) {
      onError(errorText(error));
    }
  }
  function update(label: string, change: (track: InlineTrack) => InlineTrack) {
    if (current && !referenced)
      commit(label, () => tracks.map((track) => (track.id === current.id ? change(track) : track)));
  }
  const [markerName, setMarkerName] = useState<string | null>(null);
  const markerIndex = current?.markers?.findIndex((item) => item.name === markerName) ?? -1;
  const marker = current?.markers?.[markerIndex];
  const editMarker = (index: number | null, next: Marker | null) => {
    update('Edit motion marker', (track) => updateMarker(track, index, next));
    setMarkerName(next?.name ?? null);
  };
  const moveTrack = (delta: number) =>
    commit('Reorder Motion Tracks', () => {
      const next = [...tracks];
      const index = next.findIndex((track) => track.id === current?.id);
      const other = index + delta;
      if (index >= 0 && other >= 0 && other < next.length)
        [next[index], next[other]] = [next[other]!, next[index]!];
      return next;
    });
  let details: ReactNode = null;
  if (current)
    details = (
      <div className="min-w-0 flex-1 space-y-2 p-2">
        <div className="flex flex-wrap items-center gap-2">
          {!preset && !referenced && (
            <>
              <Field
                label="Track ID"
                value={current.id}
                disabled={disabled}
                onValue={(id) => {
                  update('Rename Motion Track', (track) => ({ ...track, id }));
                  setSelected(id);
                }}
              />
              <button
                type="button"
                className={action}
                disabled={disabled || tracks[0] === current}
                onClick={() => moveTrack(-1)}
              >
                Move up
              </button>
              <button
                type="button"
                className={action}
                disabled={disabled || tracks.at(-1) === current}
                onClick={() => moveTrack(1)}
              >
                Move down
              </button>
              <button
                type="button"
                className={action}
                disabled={disabled}
                onClick={() =>
                  commit('Delete Motion Track', () =>
                    tracks.filter((track) => track.id !== current.id),
                  )
                }
              >
                Delete track
              </button>
            </>
          )}
          <Choice
            label="Loop policy"
            value={current.loop ?? 'once'}
            options={['once', 'loop', 'ping-pong']}
            disabled={disabled}
            onValue={(value) =>
              update('Set motion loop', (track) => ({
                ...track,
                loop: value as InlineTrack['loop'],
              }))
            }
          />
          <Choice
            label="Blend"
            value={current.blend ?? 'replace'}
            options={requiresReplace(current.root) ? ['replace'] : ['replace', 'additive']}
            disabled={disabled || requiresReplace(current.root)}
            onValue={(value) =>
              update('Set motion blend', (track) => ({
                ...track,
                blend: value as InlineTrack['blend'],
              }))
            }
          />
          <Choice
            label="Clock"
            value={current.clock ?? 'gameplay'}
            options={['gameplay', 'unscaled']}
            disabled={disabled}
            onValue={(value) =>
              update('Set motion clock', (track) => ({
                ...track,
                clock: value as InlineTrack['clock'],
              }))
            }
          />
          <Field
            label="Playback rate"
            value={current.playbackRate ?? 1}
            numeric
            disabled={disabled}
            onValue={(value) =>
              update('Set motion rate', (track) => ({ ...track, playbackRate: parseNumber(value) }))
            }
          />
        </div>
        <SegmentRows
          key={current.id}
          segment={current.root}
          path={[]}
          targets={targets}
          disabled={disabled}
          duration={Math.max(duration, current.durationMs)}
          edit={(path, change) =>
            update('Edit Motion Track', (track) => ({
              ...track,
              root: editSegment(track.root, path, change),
            }))
          }
        />
        <div className="grid grid-cols-[minmax(100px,1fr)_3fr] items-center gap-3">
          <span>Markers</span>
          <Lane>
            {current.markers?.map((item, i) => (
              <FrameDot
                key={item.name}
                time={item.timeMs}
                duration={duration}
                label={`Marker ${item.name}`}
                disabled={disabled}
                onSelect={() => setMarkerName(item.name)}
                onMove={(timeMs) => editMarker(i, { ...item, timeMs })}
              />
            ))}
          </Lane>
        </div>
        <div className="flex flex-wrap items-center gap-2">
          <button
            type="button"
            className={action}
            disabled={disabled || (current.markers?.length ?? 0) >= 32}
            onClick={() =>
              editMarker(null, {
                name: uniqueSpatialId('marker', current.markers?.map((item) => item.name) ?? []),
                timeMs: 0,
              })
            }
          >
            Add marker
          </button>
          {marker && markerIndex >= 0 && (
            <>
              <Field
                label="Marker name"
                value={marker.name}
                disabled={disabled}
                onValue={(name) => editMarker(markerIndex, { ...marker, name })}
              />
              <Field
                label="Marker time (ms)"
                value={marker.timeMs}
                numeric
                disabled={disabled}
                onValue={(value) =>
                  editMarker(markerIndex, { ...marker, timeMs: parseNumber(value) })
                }
              />
              <Field
                label="Marker payload (JSON)"
                value={JSON.stringify(marker.payload) ?? ''}
                disabled={disabled}
                onValue={(value) =>
                  editMarker(markerIndex, {
                    ...marker,
                    payload: value.trim() ? JSON.parse(value) : undefined,
                  })
                }
              />
              <Field
                label="Signal (JSON)"
                value={JSON.stringify(marker.signal) ?? ''}
                disabled={disabled}
                onValue={(value) =>
                  editMarker(markerIndex, {
                    ...marker,
                    signal: value.trim() ? JSON.parse(value) : undefined,
                  })
                }
              />
              <button
                type="button"
                className={action}
                disabled={disabled}
                onClick={() => {
                  editMarker(markerIndex, null);
                  setMarkerName(null);
                }}
              >
                Delete marker
              </button>
            </>
          )}
        </div>
      </div>
    );
  return (
    <TimelineError.Provider value={onError}>
      <TimelineNodes.Provider value={nodes ?? noNodes}>
        <TimelineRange.Provider value={preset ? { start: 0, end: duration, sample: null } : view}>
          <section
            aria-label="Motion Track timeline"
            className={`${preset ? 'min-h-0 flex-1' : 'h-full min-h-0'} overflow-auto border-t text-xs`}
          >
            {!preset && (
              <FocusedPreviewPlayhead
                lease={lease ?? null}
                generation={generation}
                durationMs={previewDurationMs ?? (duration || 1000)}
                autoPlay={autoPlay}
                neutralLabel={!liveModelAudition && nodes.some((node) => !!node.model)}
                initialSampleTimeMs={initialSampleTimeMs}
                holdReplay={holdReplay}
                onError={onError}
                onViewChange={setView}
                onPlayingChange={onPlayingChange}
              />
            )}
            <div className="flex min-h-12">
              <aside className="w-40 shrink-0 space-y-1 border-r p-2">
                <h2 className="font-medium">Motion Tracks</h2>
                {!preset && (
                  <button
                    type="button"
                    className={action}
                    disabled={!edit || busy || !targets.length}
                    onClick={() => {
                      setSelectedPreset(null);
                      const id = uniqueSpatialId(
                        'motion',
                        tracks.map((track) => track.id),
                      );
                      commit('Create Motion Track', () => [
                        ...tracks,
                        createInlineTrack(id, targets[0]!),
                      ]);
                      setSelected(id);
                    }}
                  >
                    Add track
                  </button>
                )}
                {tracks.map((track) => (
                  <button
                    type="button"
                    key={track.id}
                    aria-pressed={!referenced && current?.id === track.id}
                    className="block w-full truncate rounded px-2 py-1 text-left aria-pressed:bg-accent"
                    onClick={() => {
                      setSelected(track.id);
                      setSelectedPreset(null);
                      setMarkerName(null);
                    }}
                  >
                    {track.id}
                  </button>
                ))}
                {!preset &&
                  project &&
                  presetIds.map((id) => {
                    const record = project['motion-tracks'][id]!;
                    return (
                      <div key={id} className="space-y-1 border-t pt-1">
                        <button
                          type="button"
                          className="block w-full truncate text-left aria-pressed:bg-accent"
                          aria-pressed={selectedPreset === id}
                          onClick={() => {
                            setSelectedPreset(id);
                            setMarkerName(null);
                          }}
                        >
                          {record.label} · read-only
                        </button>
                        <div className="text-muted-foreground">
                          {record.data.durationMs} ms · {record.data.root.type}
                        </div>
                        <button
                          type="button"
                          className={action}
                          onClick={() => openTab(buildMotionTrackDetailTab(id, record.label))}
                        >
                          Open preset
                        </button>
                      </div>
                    );
                  })}
              </aside>
              {details}
            </div>
          </section>
        </TimelineRange.Provider>
      </TimelineNodes.Provider>
    </TimelineError.Provider>
  );
}

export function MotionTrackPresetEditor({ tab }: WorkbenchEditorProps) {
  const id = tab.resource?.entityId ?? '';
  const record = useProjectStore((state) => state.admittedProject?.['motion-tracks'][id]);
  const [error, setError] = useState<string | null>(null);
  if (!record) return null;
  return (
    <div className="flex h-full flex-col">
      <h2 className="p-3 text-sm font-medium">{record.label}</h2>
      {error && (
        <p role="alert" className="px-3 text-destructive">
          {error}
        </p>
      )}
      <MotionTrackTimeline
        owner={{ collection: 'motion-tracks', id }}
        tracks={record ? [asInlineTrack(id, record.data)] : emptyTracks}
        edit
        onError={setError}
      />
    </div>
  );
}
