import {
  resolveStageParameterPath,
  stageNodeParameterPaths,
  stageParameterPaths,
} from '../../../shared/project-schema/stage-node-attachments';
import {
  createContext,
  useContext,
  useEffect,
  useId,
  useRef,
  useState,
  type ReactNode,
} from 'react';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { Circle } from 'lucide-react';
import { useTranslation } from 'react-i18next';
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
import {
  motionOwnerKey,
  motionTimeline,
  useMotionRecordStore,
  type MotionTimelineState,
} from './motion-record-store';
import { FocusedPreviewPlayhead, type TimelineView } from './FocusedPreviewPlayhead';
import { uniqueSpatialId } from './spatial-record-editing';
import {
  addKeyframeAtTime,
  applyMultiKeyMove,
  asInlineTrack,
  commitMotionTracks,
  computeGridStep,
  copyKeysFromTrack,
  createInlineTrack,
  deleteSelectedKeys,
  editFrame,
  editSegment,
  easingPresets,
  extractTrackLanes,
  initialFrameValue,
  inputKindDefault,
  keyRefId,
  minTrackDuration,
  mountInputs,
  normalizeTrack,
  nodeTargets,
  pasteKeys,
  properties,
  requiresReplace,
  resizeTrackDuration,
  setKeyEasing,
  snapTime,
  updateMarker,
  type AnimatableInputKind,
  type CopiedKey,
  type InlineTrack,
  type KeyframeSegment,
  type KeyRef,
  type Frame,
  type Marker,
  type MotionLane,
  type MountInput,
  type Target,
  type TrackOwner,
} from './motion-track-editing';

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
function requireInput(inputs: MountInput[] | null): MountInput {
  if (!inputs) return { name: 'value', kind: 'number', value: 0 };
  if (!inputs[0]) throw new Error('This node has no animatable Composition input.');
  return inputs[0];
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
const TimelineRange = createContext<TimelineView>({
  start: 0,
  end: 1000,
  sample: null,
  position: 0,
});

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
      : segment.type === 'modelClip'
        ? `${targetName(target)} · ${segment.clip ?? segment.clipAsset.$ref.id}`
        : `${targetName(target)} · ${segment.property}${[
            segment.expression,
            segment.modelMorph ?? segment.modelNode,
            segment.parameter,
          ]
            .filter(Boolean)
            .map((part) => ` / ${part}`)
            .join('')}`;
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
      <Input
        key={value}
        aria-label={label}
        className="h-6 w-24"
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
  options: readonly (string | { value: string; label: string; disabled?: boolean })[];
  disabled: boolean;
  onValue: (value: string) => void;
}) {
  const items = options.map((option) =>
    typeof option === 'string' ? { value: option, label: option } : option,
  );
  return (
    <div className="flex items-center gap-1 text-xs">
      <span>{label}</span>
      <Select
        items={items}
        value={value}
        disabled={disabled}
        onValueChange={(next) => {
          if (next !== null) onValue(next);
        }}
      >
        <SelectTrigger aria-label={label} size="sm">
          <SelectValue />
        </SelectTrigger>
        <SelectContent>
          {items.map((item) => (
            <SelectItem key={item.value} value={item.value} disabled={item.disabled}>
              {item.label}
            </SelectItem>
          ))}
        </SelectContent>
      </Select>
    </div>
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
      (item) =>
        item !== 'materialParameter' && item !== 'stageParameter' && item !== 'compositionInput',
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
  focusedPath,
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
  focusedPath?: readonly number[] | null;
}) {
  const { t } = useTranslation('workspace');
  const isFocused =
    focusedPath != null &&
    focusedPath.length === path.length &&
    focusedPath.every((value, index) => value === path[index]);
  const [selectedTime, setSelectedTime] = useState<number | null>(null);
  const { sample } = useContext(TimelineRange);
  const nodes = useContext(TimelineNodes);
  const project = useProjectStore((state) => state.admittedProject);
  const selected =
    segment.type === 'keyframes'
      ? segment.frames.findIndex((frame) => frame.timeMs === selectedTime)
      : -1;
  const change = (fn: (segment: MotionSegmentData) => MotionSegmentData) => edit(path, fn);
  const target = 'target' in segment ? segment.target : (targets[0] ?? 'self');
  const inputs = mountInputs(project, nodes, displayTarget ?? target);
  const changeKind = (kind: string) =>
    change((old) => {
      if (kind === old.type) return old;
      if (kind === 'wait') return { type: 'wait', durationMs: old.durationMs };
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
    <div
      className={`space-y-1${isFocused ? ' rounded ring-2 ring-primary' : ''}`}
      data-focused-segment={isFocused ? 'true' : undefined}
      style={{ paddingLeft: path.length ? 12 : 0 }}
    >
      <div className="flex flex-wrap items-center gap-2">
        <Choice
          label="Segment"
          value={segment.type}
          options={[
            'keyframes',
            'oscillate',
            'sequence',
            'parallel',
            'stagger',
            'wait',
            ...(segment.type === 'modelClip' ? ['modelClip'] : []),
          ]}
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
          <Button variant="ghost" size="sm" type="button" disabled={disabled} onClick={remove}>
            Remove segment
          </Button>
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
            {!['model-morph-weight', 'characterExpression', 'gazeEyeOffset'].includes(
              segment.property,
            ) && (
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
            {segment.property !== 'characterExpression' && segment.property !== 'gazeEyeOffset' && (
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
                    const {
                      modelNode: _node,
                      parameter: _parameter,
                      expression: _expression,
                      ...rest
                    } = old;
                    return {
                      ...rest,
                      property: 'model-morph-weight',
                      modelMorph,
                      frames: old.frames.map((item) => ({ ...item, value: 0 })),
                    };
                  })
                }
              />
            )}
            <Choice
              label="Property"
              value={segment.property}
              options={
                segment.modelNode
                  ? ['position', 'rotationDeg', 'scale']
                  : segment.property === 'model-morph-weight'
                    ? [...properties, 'model-morph-weight']
                    : segment.property === 'characterExpression' ||
                        segment.property === 'gazeEyeOffset'
                      ? [...properties, segment.property]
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
                  const input =
                    property === 'compositionInput'
                      ? requireInput(mountInputs(project, nodes, displayTarget ?? old.target))
                      : undefined;
                  const {
                    parameter: _parameter,
                    modelMorph: _morph,
                    expression: _expression,
                    ...rest
                  } = old;
                  return {
                    ...rest,
                    property,
                    ...(property === 'model-morph-weight' ? { modelMorph: old.modelMorph } : {}),
                    ...(property === 'characterExpression' ? { expression: old.expression } : {}),
                    ...(property === 'materialParameter' ? { parameter: 'value' } : {}),
                    ...(stageParameter ? { parameter: stageParameter } : {}),
                    ...(input ? { parameter: input.name } : {}),
                    frames: old.frames.map((item) => ({
                      ...item,
                      value: input
                        ? input.value
                        : stageParameter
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
            {segment.property === 'compositionInput' && inputs && (
              <Choice
                label={t('motionTimeline.input')}
                value={segment.parameter ?? ''}
                options={[
                  ...new Set([
                    ...inputs.map((input) => input.name),
                    ...(segment.parameter ? [segment.parameter] : []),
                  ]),
                ]}
                disabled={disabled}
                onValue={(parameter) =>
                  change((old) => {
                    const input = inputs.find((item) => item.name === parameter);
                    return old.type === 'keyframes' && input
                      ? {
                          ...old,
                          parameter,
                          frames: old.frames.map((item) => ({ ...item, value: input.value })),
                        }
                      : old;
                  })
                }
              />
            )}
            {segment.property === 'compositionInput' && !inputs && (
              <>
                <Field
                  label={t('motionTimeline.input')}
                  value={segment.parameter ?? ''}
                  disabled={disabled}
                  onValue={(value) => change((old) => ({ ...old, parameter: value }))}
                />
                <Choice
                  label={t('motionTimeline.inputType')}
                  value={parameterValueKind(segment.frames[0]!.value)}
                  options={['number', 'vec2', 'vec3', 'color']}
                  disabled={disabled}
                  onValue={(value) =>
                    change((old) =>
                      old.type === 'keyframes'
                        ? {
                            ...old,
                            frames: old.frames.map((item) => ({
                              ...item,
                              value: inputKindDefault(value as AnimatableInputKind),
                            })),
                          }
                        : old,
                    )
                  }
                />
              </>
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
              {segment.expression || segment.modelMorph || segment.modelNode
                ? ' / ' + (segment.expression ?? segment.modelMorph ?? segment.modelNode)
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
            <Button
              variant="ghost"
              size="sm"
              type="button"
              disabled={disabled || segment.frames.length >= 256}
              onClick={() => {
                let timeMs = Math.max(0, Math.min(segment.durationMs, (sample ?? offset) - offset));
                while (segment.frames.some((item) => item.timeMs === timeMs)) timeMs += 1;
                setFrame(null, { timeMs, value: segment.frames[0]!.value });
              }}
            >
              {t('motionTimeline.addFrame')}
            </Button>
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
                <Button
                  variant="ghost"
                  size="sm"
                  type="button"
                  disabled={disabled || segment.frames.length === 1}
                  onClick={() => {
                    setFrame(selected, null);
                    setSelectedTime(null);
                  }}
                >
                  Delete keyframe
                </Button>
              </>
            )}
          </div>
        </>
      )}
      {segment.type === 'modelClip' && (
        <ScheduledLane segment={segment} target={displayTarget ?? segment.target} offset={offset} />
      )}
      {segment.type === 'oscillate' && (
        <div className="flex flex-wrap items-center gap-2">
          <Choice
            label="Oscillation"
            value={segment.kind}
            options={['horizontal', 'vertical', 'scale', 'parameter', 'compositionInput']}
            disabled={disabled}
            onValue={(value) =>
              change((old) => {
                if (old.type !== 'oscillate') return old;
                const { parameter: _parameter, ...rest } = old;
                const kind = value as typeof segment.kind;
                if (kind === 'compositionInput') {
                  const numbers = mountInputs(project, nodes, displayTarget ?? old.target)?.filter(
                    (input) => input.kind === 'number',
                  );
                  return {
                    ...rest,
                    kind,
                    parameter: requireInput(numbers ?? null).name,
                    space: 'local',
                  };
                }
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
          {segment.kind === 'compositionInput' &&
            (inputs ? (
              <Choice
                label={t('motionTimeline.input')}
                value={segment.parameter ?? ''}
                options={[
                  ...new Set([
                    ...inputs.filter((input) => input.kind === 'number').map((input) => input.name),
                    ...(segment.parameter ? [segment.parameter] : []),
                  ]),
                ]}
                disabled={disabled}
                onValue={(parameter) => change((old) => ({ ...old, parameter }))}
              />
            ) : (
              <Field
                label={t('motionTimeline.input')}
                value={segment.parameter ?? ''}
                disabled={disabled}
                onValue={(parameter) => change((old) => ({ ...old, parameter }))}
              />
            ))}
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
              focusedPath={focusedPath}
              offset={
                offset +
                (segment.type === 'sequence'
                  ? segment.children.slice(0, i).reduce((sum, item) => sum + item.durationMs, 0)
                  : segment.type === 'stagger'
                    ? i * segment.stepMs
                    : 0)
              }
              remove={
                segment.children.length > 1 || (!path.length && segment.type !== 'stagger')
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
          <Button
            variant="ghost"
            size="sm"
            type="button"
            disabled={disabled || (segment.type === 'stagger' && !!segment.targets?.length)}
            onClick={() => change((old) => appendChild(old, targets))}
          >
            Add segment
          </Button>
        </>
      )}
    </div>
  );
}

const clipboardRef: { keys: CopiedKey[] } = { keys: [] };

function FlatLanesView({
  track,
  nodes,
  disabled,
  duration,
  onUpdate,
  onOpenSegmentTree,
  reveal,
  onRevealed,
}: {
  track: InlineTrack;
  nodes: readonly StageNodeData[];
  disabled: boolean;
  duration: number;
  onUpdate: (label: string, change: (track: InlineTrack) => InlineTrack) => void;
  onOpenSegmentTree: (path: number[]) => void;
  reveal?: TimelineReveal | null;
  onRevealed?: () => void;
}) {
  const { t } = useTranslation('workspace');
  const { start, end, sample } = useContext(TimelineRange);
  const onError = useContext(TimelineError);
  const axisEnd = Math.max(1, end, track.durationMs, duration);
  const span = Math.max(1, axisEnd - start);
  const stepMs = computeGridStep(span);
  const thresholdMs = Math.max(1, Math.round(span * 0.02));
  const lanes = extractTrackLanes(track.root, nodes);
  const minDuration = minTrackDuration(track);

  const [selected, setSelected] = useState<KeyRef[]>([]);
  const root = useRef<HTMLDivElement>(null);
  useEffect(() => {
    if (!reveal) return;
    const at = JSON.stringify(reveal.path);
    setSelected([{ path: reveal.path, timeMs: 0 }]);
    const lane = [...(root.current?.querySelectorAll<HTMLElement>('[data-lane-path]') ?? [])].find(
      (item) => item.dataset.lanePath === at,
    );
    lane?.scrollIntoView?.({ block: 'nearest' });
    onRevealed?.();
  }, [reveal, onRevealed]);
  const [snapEnabled, setSnapEnabled] = useState(true);
  const [clipboardCount, setClipboardCount] = useState(clipboardRef.keys.length);
  const [dragDelta, setDragDelta] = useState<number | null>(null);
  const [durationDraft, setDurationDraft] = useState<number | null>(null);
  const [durationInput, setDurationInput] = useState(String(track.durationMs));
  useEffect(() => {
    setDurationInput(String(track.durationMs));
  }, [track.durationMs]);

  const moveGesture = useRef<{
    release: () => void;
    pointerId: number;
    startX: number;
    width: number;
    anchorTime: number;
    anchorOffset: number;
    keys: KeyRef[];
    candidates: number[];
    span: number;
    stepMs: number;
    thresholdMs: number;
    snapEnabled: boolean;
  } | null>(null);
  const durationGesture = useRef<{
    release: () => void;
    pointerId: number;
    startX: number;
    width: number;
    initialDuration: number;
    minDuration: number;
    span: number;
    stepMs: number;
    thresholdMs: number;
    snapEnabled: boolean;
  } | null>(null);
  const suppressClick = useRef(false);

  const cancelMove = () => {
    moveGesture.current?.release();
    moveGesture.current = null;
    setDragDelta(null);
  };
  const cancelDuration = () => {
    durationGesture.current?.release();
    durationGesture.current = null;
    setDurationDraft(null);
  };
  useEffect(() => {
    return () => {
      moveGesture.current?.release();
      durationGesture.current?.release();
    };
  }, []);
  useEffect(() => {
    if (disabled) {
      moveGesture.current?.release();
      moveGesture.current = null;
      setDragDelta(null);
      durationGesture.current?.release();
      durationGesture.current = null;
      setDurationDraft(null);
    }
  }, [disabled]);

  const validSelected = selected.filter((ref) =>
    lanes.some(
      (lane) =>
        lane.editable &&
        lane.segment.type === 'keyframes' &&
        JSON.stringify(lane.path) === JSON.stringify(ref.path) &&
        lane.segment.frames.some((frame) => frame.timeMs === ref.timeMs),
    ),
  );
  const selectedIds = new Set(validSelected.map(keyRefId));
  const singleKey = validSelected.length === 1 ? validSelected[0]! : null;
  const singleLane = singleKey
    ? lanes.find((lane) => JSON.stringify(lane.path) === JSON.stringify(singleKey.path))
    : undefined;
  const singleFrame =
    singleKey && singleLane?.segment.type === 'keyframes'
      ? singleLane.segment.frames.find((frame) => frame.timeMs === singleKey.timeMs)
      : undefined;

  const pct = (time: number) => `${((time - start) / span) * 100}%`;
  const gridTicks: number[] = [];
  for (let t = Math.ceil(start / stepMs) * stepMs; t <= axisEnd; t += stepMs) {
    gridTicks.push(t);
  }

  const collectCandidates = (exclude: Set<string>, includePlayhead = true) => {
    const out: number[] = [];
    for (const lane of lanes) {
      if (lane.segment.type !== 'keyframes') continue;
      for (const frame of lane.segment.frames) {
        if (exclude.has(keyRefId({ path: lane.path, timeMs: frame.timeMs }))) continue;
        out.push(lane.startOffsetMs + frame.timeMs);
      }
    }
    if (includePlayhead && sample !== null) out.push(sample);
    return out;
  };

  const commitDelete = () => {
    if (disabled || !validSelected.length) return;
    const toDelete = validSelected;
    try {
      onUpdate(t('motionTimeline.deleteFrames'), (prev) => deleteSelectedKeys(prev, toDelete));
      setSelected([]);
    } catch (error) {
      onError(error instanceof Error ? error.message : String(error));
    }
  };

  const commitCopy = () => {
    if (!validSelected.length) return;
    clipboardRef.keys = copyKeysFromTrack(track, validSelected);
    setClipboardCount(clipboardRef.keys.length);
  };

  const commitPaste = () => {
    if (disabled || !clipboardRef.keys.length) return;
    const targetTime = sample !== null ? sample : 0;
    try {
      let nextSelected: KeyRef[] = [];
      onUpdate(t('motionTimeline.pasteFrames'), (prev) => {
        const result = pasteKeys(prev, clipboardRef.keys, targetTime);
        nextSelected = result.pasted;
        return result.track;
      });
      if (nextSelected.length) setSelected(nextSelected);
    } catch (error) {
      onError(error instanceof Error ? error.message : String(error));
    }
  };

  const commitNudge = (delta: number) => {
    if (disabled || !validSelected.length || delta === 0) return;
    const moving = validSelected;
    try {
      onUpdate(t('motionTimeline.moveFrames'), (prev) => applyMultiKeyMove(prev, moving, delta));
      setSelected(moving.map((ref) => ({ path: ref.path, timeMs: ref.timeMs + delta })));
    } catch (error) {
      onError(error instanceof Error ? error.message : String(error));
    }
  };

  const handleContainerKeyDown = (event: React.KeyboardEvent<HTMLDivElement>) => {
    const tag = (event.target as HTMLElement | null)?.tagName;
    if ((event.target as HTMLElement).closest('[role="combobox"],[role="listbox"]')) return;
    if (tag === 'INPUT' || tag === 'SELECT' || tag === 'TEXTAREA') return;
    if (event.key === 'Escape') {
      if (moveGesture.current || durationGesture.current) {
        cancelMove();
        cancelDuration();
      } else {
        setSelected([]);
      }
      event.stopPropagation();
      return;
    }
    if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === 'c') {
      if (validSelected.length) {
        event.preventDefault();
        commitCopy();
      }
      return;
    }
    if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === 'v') {
      if (clipboardRef.keys.length) {
        event.preventDefault();
        commitPaste();
      }
      return;
    }
    if (event.key === 'Delete' || event.key === 'Backspace') {
      if (validSelected.length) {
        event.preventDefault();
        commitDelete();
      }
      return;
    }
    if (event.key === 'ArrowLeft' || event.key === 'ArrowRight') {
      if (validSelected.length) {
        event.preventDefault();
        const magnitude = event.altKey ? 1 : event.shiftKey ? Math.max(1, stepMs * 2) : stepMs;
        commitNudge(event.key === 'ArrowLeft' ? -magnitude : magnitude);
      }
    }
  };

  const shownDuration = durationDraft ?? track.durationMs;
  const easingValue =
    typeof singleFrame?.easing === 'object' ? 'cubic-bezier' : (singleFrame?.easing ?? 'linear');

  return (
    <div
      ref={root}
      className="space-y-2 focus:outline-none"
      tabIndex={-1}
      aria-label={t('motionTimeline.flat')}
      onKeyDown={handleContainerKeyDown}
    >
      <div className="flex flex-wrap items-center gap-2">
        <Button
          variant="ghost"
          size="sm"
          type="button"
          className="aria-pressed:bg-accent"
          aria-label={t('motionTimeline.snapKeys')}
          aria-pressed={snapEnabled}
          onClick={() => setSnapEnabled((prev) => !prev)}
        >
          {t('motionTimeline.snap')}
        </Button>
        <label className="inline-flex items-center gap-1">
          <span>{t('motionTimeline.duration')}</span>
          <Input
            aria-label={t('motionTimeline.duration')}
            type="number"
            min={minDuration}
            max={86_400_000}
            step={1}
            disabled={disabled}
            value={durationInput}
            className="h-6 w-20 tabular-nums"
            onChange={(event) => setDurationInput(event.currentTarget.value)}
            onBlur={() => {
              const parsed = Number(durationInput);
              if (parsed === track.durationMs) return;
              try {
                onUpdate(t('motionTimeline.resize'), (prev) => resizeTrackDuration(prev, parsed));
              } catch (error) {
                setDurationInput(String(track.durationMs));
                onError(error instanceof Error ? error.message : String(error));
              }
            }}
            onKeyDown={(event) => {
              if (event.key === 'Enter') event.currentTarget.blur();
            }}
          />
        </label>
        <Button
          variant="ghost"
          size="sm"
          type="button"
          aria-label={t('motionTimeline.copyKeys')}
          disabled={!validSelected.length}
          onClick={commitCopy}
        >
          {t('motionTimeline.copy')}
        </Button>
        <Button
          variant="ghost"
          size="sm"
          type="button"
          aria-label={t('motionTimeline.pasteKeys')}
          disabled={disabled || clipboardCount === 0}
          onClick={commitPaste}
        >
          {t('motionTimeline.paste')}
        </Button>
        <Button
          variant="ghost"
          size="sm"
          type="button"
          aria-label={t('motionTimeline.deleteKeys')}
          disabled={disabled || !validSelected.length}
          onClick={commitDelete}
        >
          {t('motionTimeline.delete')}
        </Button>
        {singleFrame && singleKey && (
          <Choice
            label={t('motionTimeline.easing')}
            disabled={disabled}
            value={easingValue}
            options={
              easingValue === 'cubic-bezier'
                ? [
                    ...easingPresets,
                    { value: 'cubic-bezier', label: t('motionTimeline.bezier'), disabled: true },
                  ]
                : easingPresets
            }
            onValue={(value) =>
              onUpdate(t('motionTimeline.setEasing'), (prev) =>
                setKeyEasing(prev, singleKey.path, singleKey.timeMs, value as Frame['easing']),
              )
            }
          />
        )}
        {validSelected.length > 0 && (
          <span className="text-muted-foreground tabular-nums">
            {validSelected.length === 1
              ? t('motionTimeline.time', {
                  time: singleLane!.startOffsetMs + validSelected[0]!.timeMs,
                })
              : t('motionTimeline.selected', { count: validSelected.length })}
          </span>
        )}
      </div>

      {/* Ruler & track length handle */}
      <div className="grid grid-cols-[minmax(140px,1fr)_3fr] items-center gap-3">
        <span className="text-muted-foreground">{t('motionTimeline.step', { time: stepMs })}</span>
        <div className="relative mx-2 h-5 border-b border-border" aria-hidden="false">
          {gridTicks.map((tick) => (
            <span
              key={tick}
              className="pointer-events-none absolute bottom-0 -translate-x-1/2 border-l border-border/80 pl-1 text-[10px] leading-none text-muted-foreground tabular-nums"
              style={{ left: pct(tick) }}
            >
              {tick}
            </span>
          ))}
          <div
            className="pointer-events-none absolute inset-y-0 left-0 bg-primary/10"
            style={{
              width: `${Math.max(0, Math.min(100, ((shownDuration - start) / span) * 100))}%`,
            }}
          />
          <button
            type="button"
            aria-label={t('motionTimeline.handle')}
            title={t('motionTimeline.length', { time: shownDuration })}
            disabled={disabled}
            className="absolute inset-y-0 w-2 -translate-x-1/2 cursor-ew-resize rounded-sm bg-primary/70 hover:bg-primary disabled:cursor-not-allowed disabled:opacity-40"
            style={{ left: pct(shownDuration) }}
            onPointerDown={(event) => {
              if (disabled || event.button !== 0) return;
              const release = beginTimelineGesture(cancelDuration);
              if (!release) return;
              durationGesture.current = {
                release,
                pointerId: event.pointerId,
                startX: event.clientX,
                width: event.currentTarget.parentElement?.getBoundingClientRect().width ?? 0,
                initialDuration: track.durationMs,
                minDuration,
                span,
                stepMs,
                thresholdMs,
                snapEnabled,
              };
              event.currentTarget.setPointerCapture?.(event.pointerId);
            }}
            onPointerMove={(event) => {
              const active = durationGesture.current;
              if (!active || event.pointerId !== active.pointerId || active.width <= 0) return;
              if (Math.abs(event.clientX - active.startX) < 3) {
                setDurationDraft(null);
                return;
              }
              const raw =
                active.initialDuration +
                ((event.clientX - active.startX) * active.span) / active.width;
              const snapped = snapTime(raw, {
                stepMs: active.stepMs,
                candidates: sample !== null ? [sample] : [],
                thresholdMs: active.thresholdMs,
                bypass: !active.snapEnabled || event.altKey,
              });
              setDurationDraft(Math.max(active.minDuration, snapped));
            }}
            onPointerUp={(event) => {
              const active = durationGesture.current;
              if (!active || event.pointerId !== active.pointerId || event.button !== 0) return;
              if (active.width <= 0 || Math.abs(event.clientX - active.startX) < 3) {
                cancelDuration();
                return;
              }
              const raw =
                active.initialDuration +
                ((event.clientX - active.startX) * active.span) / active.width;
              const snapped = snapTime(raw, {
                stepMs: active.stepMs,
                candidates: sample !== null ? [sample] : [],
                thresholdMs: active.thresholdMs,
                bypass: !active.snapEnabled || event.altKey,
              });
              const nextDuration = Math.max(active.minDuration, snapped);
              cancelDuration();
              if (!disabled && nextDuration !== active.initialDuration) {
                onUpdate(t('motionTimeline.resize'), (prev) =>
                  resizeTrackDuration(prev, nextDuration),
                );
              }
            }}
            onPointerCancel={(event) => {
              if (event.pointerId === durationGesture.current?.pointerId) cancelDuration();
            }}
            onLostPointerCapture={(event) => {
              if (event.pointerId === durationGesture.current?.pointerId) cancelDuration();
            }}
            onKeyDown={(event) => {
              if (event.key === 'Escape') {
                cancelDuration();
                event.stopPropagation();
              }
            }}
          />
        </div>
      </div>

      {/* Flat lanes */}
      {lanes.map((lane: MotionLane) => {
        if (!lane.editable || lane.segment.type !== 'keyframes') {
          const reason = t(`motionTimeline.${lane.readOnlyReason ?? 'readOnly'}`);
          return (
            <div
              key={lane.id}
              className="grid grid-cols-[minmax(140px,1fr)_3fr] items-center gap-3"
              title={`${lane.label} (${reason})`}
            >
              <div className="flex min-w-0 items-center gap-1">
                <span className="truncate text-xs text-muted-foreground">{lane.label}</span>
              </div>
              <div className="relative mx-2 flex h-6 items-center gap-2 overflow-hidden rounded bg-muted/40 px-2">
                <div
                  className="pointer-events-none absolute inset-y-1 rounded bg-primary/20"
                  style={{
                    left: pct(lane.startOffsetMs),
                    width: `${(lane.segment.durationMs / span) * 100}%`,
                  }}
                />
                <span className="relative z-10 text-[11px] text-muted-foreground">{reason}</span>
                <Button
                  variant="ghost"
                  size="sm"
                  type="button"
                  className={`relative z-10 py-0 text-[11px] underline`}
                  onClick={() => onOpenSegmentTree(lane.treePath)}
                >
                  {t('motionTimeline.openTree')}
                </Button>
              </div>
            </div>
          );
        }
        const segment: KeyframeSegment = lane.segment;
        return (
          <div
            key={lane.id}
            className="grid grid-cols-[minmax(140px,1fr)_3fr] items-center gap-3"
            data-lane-label={lane.label}
            data-lane-path={JSON.stringify(lane.path)}
          >
            <span className="truncate text-xs" title={lane.label}>
              {lane.label}
            </span>
            <div
              role="group"
              aria-label={t('motionTimeline.lane', { lane: lane.label })}
              className="relative mx-2 h-6 overflow-hidden rounded bg-muted/50"
              onDoubleClick={(event) => {
                if (disabled) return;
                const rect = event.currentTarget.getBoundingClientRect();
                if (rect.width <= 0) return;
                const rawTrackTime = start + ((event.clientX - rect.left) / rect.width) * span;
                const snappedTrackTime = snapTime(rawTrackTime, {
                  stepMs,
                  candidates: sample !== null ? [sample] : [],
                  thresholdMs,
                  bypass: !snapEnabled || event.altKey,
                });
                const localTimeMs = Math.max(0, snappedTrackTime - lane.startOffsetMs);
                try {
                  onUpdate(t('motionTimeline.addFrame'), (prev) =>
                    addKeyframeAtTime(prev, lane.path, localTimeMs),
                  );
                  setSelected([{ path: lane.path, timeMs: localTimeMs }]);
                } catch (error) {
                  onError(error instanceof Error ? error.message : String(error));
                }
              }}
            >
              {gridTicks.map((tick) => (
                <div
                  key={tick}
                  aria-hidden="true"
                  className="pointer-events-none absolute inset-y-0 w-px bg-border/40"
                  style={{ left: pct(tick) }}
                />
              ))}
              {sample !== null && sample >= start && sample <= axisEnd && (
                <div
                  aria-hidden="true"
                  className="pointer-events-none absolute inset-y-0 z-10 w-px bg-foreground"
                  style={{ left: pct(sample) }}
                />
              )}
              {segment.frames.map((frame) => {
                const ref: KeyRef = { path: lane.path, timeMs: frame.timeMs };
                const id = keyRefId(ref);
                const isSelected = selectedIds.has(id);
                const displayLocal =
                  isSelected && dragDelta !== null ? frame.timeMs + dragDelta : frame.timeMs;
                const displayTrack = lane.startOffsetMs + displayLocal;
                return (
                  <button
                    key={frame.timeMs}
                    type="button"
                    aria-label={t('motionTimeline.key', {
                      lane: lane.label,
                      time: lane.startOffsetMs + frame.timeMs,
                    })}
                    aria-pressed={isSelected}
                    title={`${lane.label} · ${lane.startOffsetMs + frame.timeMs} ms (${typeof frame.easing === 'object' ? 'cubic-bezier' : (frame.easing ?? 'linear')})`}
                    className={`absolute top-1/2 z-20 size-3 -translate-x-1/2 -translate-y-1/2 rotate-45 border focus-visible:ring-2 ${
                      isSelected
                        ? 'border-foreground bg-accent-foreground ring-1 ring-primary'
                        : 'border-background bg-primary'
                    }`}
                    style={{ left: pct(displayTrack) }}
                    onClick={(event) => {
                      if (suppressClick.current && event.detail !== 0) {
                        suppressClick.current = false;
                        return;
                      }
                      suppressClick.current = false;
                      if (event.shiftKey || event.ctrlKey || event.metaKey) {
                        setSelected((prev) => {
                          const exists = prev.some((item) => keyRefId(item) === id);
                          return exists
                            ? prev.filter((item) => keyRefId(item) !== id)
                            : [...prev, ref];
                        });
                      } else {
                        setSelected([ref]);
                      }
                    }}
                    onPointerDown={(event) => {
                      suppressClick.current = false;
                      if (disabled || event.button !== 0) return;
                      const multi = event.shiftKey || event.ctrlKey || event.metaKey;
                      const nextKeys = multi
                        ? selectedIds.has(id)
                          ? validSelected
                          : [...validSelected, ref]
                        : selectedIds.has(id)
                          ? validSelected
                          : [ref];
                      const release = beginTimelineGesture(cancelMove);
                      if (!release) return;
                      const nextIds = new Set(nextKeys.map(keyRefId));
                      moveGesture.current = {
                        release,
                        pointerId: event.pointerId,
                        startX: event.clientX,
                        width:
                          event.currentTarget.parentElement?.getBoundingClientRect().width ?? 0,
                        anchorTime: frame.timeMs,
                        anchorOffset: lane.startOffsetMs,
                        keys: nextKeys,
                        candidates: collectCandidates(nextIds),
                        span,
                        stepMs,
                        thresholdMs,
                        snapEnabled,
                      };
                      event.currentTarget.setPointerCapture?.(event.pointerId);
                    }}
                    onPointerMove={(event) => {
                      const active = moveGesture.current;
                      if (!active || event.pointerId !== active.pointerId || active.width <= 0)
                        return;
                      if (Math.abs(event.clientX - active.startX) < 3) {
                        setDragDelta(null);
                        return;
                      }
                      setSelected(active.keys);
                      const rawDelta =
                        ((event.clientX - active.startX) * active.span) / active.width;
                      const rawTrackTarget = active.anchorOffset + active.anchorTime + rawDelta;
                      const snappedTrackTarget = snapTime(rawTrackTarget, {
                        stepMs: active.stepMs,
                        candidates: active.candidates,
                        thresholdMs: active.thresholdMs,
                        bypass: !active.snapEnabled || event.altKey,
                      });
                      const delta = snappedTrackTarget - (active.anchorOffset + active.anchorTime);
                      setDragDelta(delta);
                    }}
                    onPointerUp={(event) => {
                      const active = moveGesture.current;
                      if (!active || event.pointerId !== active.pointerId || event.button !== 0)
                        return;
                      if (active.width <= 0 || Math.abs(event.clientX - active.startX) < 3) {
                        cancelMove();
                        return;
                      }
                      const rawDelta =
                        ((event.clientX - active.startX) * active.span) / active.width;
                      const rawTrackTarget = active.anchorOffset + active.anchorTime + rawDelta;
                      const snappedTrackTarget = snapTime(rawTrackTarget, {
                        stepMs: active.stepMs,
                        candidates: active.candidates,
                        thresholdMs: active.thresholdMs,
                        bypass: !active.snapEnabled || event.altKey,
                      });
                      const delta = snappedTrackTarget - (active.anchorOffset + active.anchorTime);
                      cancelMove();
                      if (!disabled && delta !== 0) {
                        suppressClick.current = true;
                        try {
                          onUpdate(t('motionTimeline.moveFrames'), (prev) =>
                            applyMultiKeyMove(prev, active.keys, delta),
                          );
                          setSelected(
                            active.keys.map((item) => ({
                              path: item.path,
                              timeMs: item.timeMs + delta,
                            })),
                          );
                        } catch (error) {
                          onError(error instanceof Error ? error.message : String(error));
                        }
                      }
                    }}
                    onPointerCancel={(event) => {
                      if (event.pointerId === moveGesture.current?.pointerId) cancelMove();
                    }}
                    onLostPointerCapture={(event) => {
                      if (event.pointerId === moveGesture.current?.pointerId) cancelMove();
                    }}
                    onKeyDown={(event) => {
                      if (event.key === 'Escape') {
                        cancelMove();
                        event.stopPropagation();
                      }
                    }}
                  />
                );
              })}
            </div>
          </div>
        );
      })}
    </div>
  );
}

/** A lane to select, for example after Animate created it. */
export interface TimelineReveal {
  track: string;
  path: number[];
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
  reveal,
  onRevealed,
  testInputs,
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
  reveal?: TimelineReveal | null;
  onRevealed?: () => void;
  testInputs?: MotionTimelineState['testInputs'];
}) {
  const { t } = useTranslation('workspace');
  const recordHintId = useId();
  const project = useProjectStore((state) => state.admittedProject);
  const openTab = useWorkbenchStore((state) => state.openTab);
  const [selected, setSelected] = useState<string | null>(null);
  const [selectedPreset, setSelectedPreset] = useState<string | null>(null);
  const [viewMode, setViewMode] = useState<'lanes' | 'tree'>('lanes');
  const [focusedSegmentPath, setFocusedSegmentPath] = useState<number[] | null>(null);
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
  const [view, setView] = useState<TimelineView>({
    start: 0,
    end: duration,
    sample: null,
    position: 0,
  });
  const disabled = !edit || busy || !!referenced;
  const recordKey =
    owner.collection === 'motion-tracks' ? null : motionOwnerKey(owner.collection, owner.id);
  const recordTrack = !preset && !referenced && current ? current.id : null;
  const recordProblem = !recordTrack
    ? 'noTrack'
    : current!.blend === 'additive'
      ? 'additive'
      : !edit || !lease
        ? 'noPreview'
        : null;
  const recording = useMotionRecordStore(
    (state) => !!recordKey && !!state.timelines[recordKey]?.recording,
  );
  const hold = useMotionRecordStore(
    (state) => (recordKey && state.timelines[recordKey]?.hold) || 0,
  );
  const setRecording = (next: boolean) => {
    if (!recordKey) return;
    const { update: change } = useMotionRecordStore.getState();
    change(recordKey, {
      recording: next,
      unrecorded: null,
      ...(next ? { hold: motionTimeline(recordKey).hold + 1 } : {}),
    });
  };
  useEffect(() => {
    if (recordKey)
      useMotionRecordStore.getState().update(recordKey, {
        track: recordTrack,
        timeMs: view.position,
        testInputs,
        ...(recordProblem ? { recording: false } : {}),
      });
  }, [recordKey, recordTrack, recordProblem, view.position, testInputs]);
  useEffect(() => {
    if (!recordKey) return;
    return () => useMotionRecordStore.getState().remove(recordKey);
  }, [recordKey]);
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
  const [liveRequest, setLiveRequest] = useState(0);
  const revealable = reveal && tracks.some((track) => track.id === reveal.track) ? reveal : null;
  useEffect(() => {
    if (!revealable) return;
    setSelected(revealable.track);
    setSelectedPreset(null);
    setMarkerName(null);
    setViewMode('lanes');
    setFocusedSegmentPath(null);
    setLiveRequest((request) => request + 1);
  }, [revealable]);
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
                label={t('motionTimeline.trackId')}
                value={current.id}
                disabled={disabled}
                onValue={(id) => {
                  update('Rename Motion Track', (track) => ({ ...track, id }));
                  setSelected(id);
                }}
              />
              <Button
                variant="ghost"
                size="sm"
                type="button"
                disabled={disabled || tracks[0] === current}
                onClick={() => moveTrack(-1)}
              >
                {t('motionTimeline.up')}
              </Button>
              <Button
                variant="ghost"
                size="sm"
                type="button"
                disabled={disabled || tracks.at(-1) === current}
                onClick={() => moveTrack(1)}
              >
                {t('motionTimeline.down')}
              </Button>
              <Button
                variant="ghost"
                size="sm"
                type="button"
                disabled={disabled}
                onClick={() =>
                  commit('Delete Motion Track', () =>
                    tracks.filter((track) => track.id !== current.id),
                  )
                }
              >
                {t('motionTimeline.remove')}
              </Button>
            </>
          )}
          <Choice
            label={t('motionTimeline.loop')}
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
            label={t('motionTimeline.blend')}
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
            label={t('motionTimeline.clock')}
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
            label={t('motionTimeline.rate')}
            value={current.playbackRate ?? 1}
            numeric
            disabled={disabled}
            onValue={(value) =>
              update('Set motion rate', (track) => ({ ...track, playbackRate: parseNumber(value) }))
            }
          />
          <div
            className="ml-auto inline-flex items-center gap-1"
            role="group"
            aria-label={t('motionTimeline.view')}
          >
            <Button
              variant="ghost"
              size="sm"
              type="button"
              className="aria-pressed:bg-accent"
              aria-pressed={viewMode === 'lanes'}
              onClick={() => {
                setViewMode('lanes');
                setFocusedSegmentPath(null);
              }}
            >
              {t('motionTimeline.lanes')}
            </Button>
            <Button
              variant="ghost"
              size="sm"
              type="button"
              className="aria-pressed:bg-accent"
              aria-pressed={viewMode === 'tree'}
              onClick={() => setViewMode('tree')}
            >
              {t('motionTimeline.tree')}
            </Button>
          </div>
        </div>
        {viewMode === 'lanes' ? (
          <FlatLanesView
            key={current.id}
            track={current}
            nodes={nodes}
            disabled={disabled}
            duration={Math.max(duration, current.durationMs)}
            onUpdate={update}
            reveal={!referenced && revealable?.track === current.id ? revealable : null}
            onRevealed={onRevealed}
            onOpenSegmentTree={(path) => {
              setFocusedSegmentPath(path);
              setViewMode('tree');
            }}
          />
        ) : (
          <SegmentRows
            key={current.id}
            segment={current.root}
            path={[]}
            targets={targets}
            disabled={disabled}
            duration={Math.max(duration, current.durationMs)}
            focusedPath={focusedSegmentPath}
            edit={(path, change) =>
              update('Edit Motion Track', (track) => ({
                ...track,
                root: editSegment(track.root, path, change),
              }))
            }
          />
        )}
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
          <Button
            variant="ghost"
            size="sm"
            type="button"
            disabled={disabled || (current.markers?.length ?? 0) >= 32}
            onClick={() =>
              editMarker(null, {
                name: uniqueSpatialId('marker', current.markers?.map((item) => item.name) ?? []),
                timeMs: 0,
              })
            }
          >
            Add marker
          </Button>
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
              <Button
                variant="ghost"
                size="sm"
                type="button"
                disabled={disabled}
                onClick={() => {
                  editMarker(markerIndex, null);
                  setMarkerName(null);
                }}
              >
                Delete marker
              </Button>
            </>
          )}
        </div>
      </div>
    );
  return (
    <TimelineError.Provider value={onError}>
      <TimelineNodes.Provider value={nodes ?? noNodes}>
        <TimelineRange.Provider
          value={preset ? { start: 0, end: duration, sample: null, position: 0 } : view}
        >
          <section
            aria-label={t('motionTimeline.timeline')}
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
                liveRequest={liveRequest}
                onError={onError}
                onViewChange={setView}
                onPlayingChange={onPlayingChange}
                holdRequest={hold}
                onRelease={() => setRecording(false)}
              >
                <Button
                  variant="ghost"
                  size="sm"
                  type="button"
                  disabled={!!recordProblem}
                  aria-pressed={recording}
                  aria-describedby={recordProblem ? recordHintId : undefined}
                  className="inline-flex items-center gap-1 rounded px-2 py-1 aria-pressed:bg-destructive aria-pressed:text-white disabled:opacity-50"
                  onClick={() => setRecording(!recording)}
                >
                  <Circle className="size-2.5 fill-current" aria-hidden="true" />
                  {t('motionRecord.record')}
                </Button>
                {recordProblem && recordProblem !== 'noPreview' && (
                  <span id={recordHintId} className="text-muted-foreground">
                    {t(`motionRecord.${recordProblem}`)}
                  </span>
                )}
              </FocusedPreviewPlayhead>
            )}
            <div className="flex min-h-12">
              <aside className="w-40 shrink-0 space-y-1 border-r p-2">
                <h2 className="font-medium">{t('motionTimeline.tracks')}</h2>
                {!preset && (
                  <Button
                    variant="ghost"
                    size="sm"
                    type="button"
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
                    {t('motionTimeline.create')}
                  </Button>
                )}
                {tracks.map((track) => (
                  <Button
                    variant="ghost"
                    size="sm"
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
                  </Button>
                ))}
                {!preset &&
                  project &&
                  presetIds.map((id) => {
                    const record = project['motion-tracks'][id]!;
                    return (
                      <div key={id} className="space-y-1 border-t pt-1">
                        <Button
                          variant="ghost"
                          size="sm"
                          type="button"
                          className="block w-full truncate text-left aria-pressed:bg-accent"
                          aria-pressed={selectedPreset === id}
                          onClick={() => {
                            setSelectedPreset(id);
                            setMarkerName(null);
                          }}
                        >
                          {record.label} · read-only
                        </Button>
                        <div className="text-muted-foreground">
                          {record.data.durationMs} ms · {record.data.root.type}
                        </div>
                        <Button
                          variant="ghost"
                          size="sm"
                          type="button"
                          onClick={() => openTab(buildMotionTrackDetailTab(id, record.label))}
                        >
                          {t('motionTimeline.openPreset')}
                        </Button>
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
