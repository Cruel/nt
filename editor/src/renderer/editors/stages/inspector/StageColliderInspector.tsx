import { useState } from 'react';
import { Plus, Trash2 } from 'lucide-react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Switch } from '@/components/ui/switch';
import {
  canvasColliderKinds,
  colliderRoles,
  colliderViolations,
  MAX_COLLIDER_COORDINATE,
  MAX_COLLIDER_LAYERS,
  MAX_COLLIDER_POLYGON_POINTS,
  MAX_STAGE_NODE_COLLIDERS,
  worldColliderKinds,
  type ColliderData,
  type ColliderKind,
  type ColliderShapeData,
} from '../../../../shared/project-schema/stage-colliders';
import { entityIdSchema } from '../../../../shared/project-schema/authoring-common';
import { uniqueSpatialId } from '../spatial-record-editing';
import { ScrubNumberField } from './ScrubNumberField';
import { VecField } from './VecField';

const MIN_EXTENT = 0.001;
type PolygonShape = Extract<ColliderShapeData, { kind: 'polygon' }>;

/** A new shape sized for Canvas pixels or World meters. */
export function defaultColliderShape(kind: ColliderKind, world: boolean): ColliderShapeData {
  const unit = world ? 1 : 100;
  const half = unit / 2;
  switch (kind) {
    case 'rectangle':
      return { kind, size: [unit, unit] };
    case 'box':
      return { kind, size: [unit, unit, unit] };
    case 'circle':
    case 'sphere':
      return { kind, radius: half };
    case 'capsule':
    case 'cylinder':
      return { kind, radius: half, height: unit * 2 };
    case 'polygon':
      return {
        kind,
        points: [
          [-half, -half],
          [half, -half],
          [half, half],
          [-half, half],
        ],
      };
  }
}

export interface StageColliderInspectorProps {
  colliders: readonly ColliderData[];
  /** Absent in a Composition, whose Stage decides it. */
  space: string | undefined;
  disabled: boolean;
  onCommit: (next: ColliderData[] | undefined) => Promise<boolean>;
}

export function StageColliderInspector({
  colliders,
  space,
  disabled,
  onCommit,
}: StageColliderInspectorProps) {
  const { t } = useTranslation('workspace');
  const [problem, setProblem] = useState<string | null>(null);
  const world = space !== 'canvas-2d';
  const kinds: readonly ColliderKind[] =
    space === 'canvas-2d'
      ? canvasColliderKinds
      : space === 'world-3d'
        ? worldColliderKinds
        : [...new Set<ColliderKind>([...canvasColliderKinds, ...worldColliderKinds])];

  const commit = async (next: ColliderData[]) => {
    // Ancestor tilt needs the whole tree, so saving the Project reports it instead.
    const [violation] = colliderViolations(next, space, false);
    setProblem(violation?.message ?? null);
    return violation ? false : onCommit(next.length ? next : undefined);
  };
  const replace = (index: number, next: ColliderData) =>
    commit(colliders.map((item, at) => (at === index ? next : item)));

  const choice = <T extends string>(
    label: string,
    value: T,
    options: readonly T[],
    text: (value: T) => string,
    apply: (next: T) => void,
  ) => (
    <label className="flex items-center justify-between gap-2">
      <span className="text-[11px] text-muted-foreground">{label}</span>
      <select
        aria-label={label}
        value={value}
        disabled={disabled}
        onChange={(event) => {
          const next = options.find((option) => option === event.currentTarget.value);
          if (next) apply(next);
        }}
        className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
      >
        {options.map((option) => (
          <option key={option} value={option}>
            {text(option)}
          </option>
        ))}
      </select>
    </label>
  );

  const extent = (label: string, value: number, apply: (next: number) => void) => (
    <ScrubNumberField
      label={label}
      ariaLabel={label}
      value={value}
      min={MIN_EXTENT}
      max={MAX_COLLIDER_COORDINATE}
      step={world ? 0.1 : 1}
      disabled={disabled}
      onCommit={apply}
    />
  );

  const shapeFields = (shape: ColliderShapeData, apply: (next: ColliderShapeData) => void) => {
    const step = world ? 0.1 : 1;
    if (shape.kind === 'polygon')
      return <PolygonFields {...{ shape, world, disabled, step }} onChange={apply} />;
    const center = shape.center ?? [0, 0, 0];
    const planar = shape.kind === 'rectangle' || shape.kind === 'circle';
    return (
      <>
        <VecField
          label={t('stageInspector.colliders.center')}
          value={[center[0], center[1], center[2] ?? 0]}
          dimensions={planar || !world ? 2 : 3}
          step={step}
          disabled={disabled}
          onCommit={([x, y, z]) =>
            apply(
              shape.kind === 'rectangle' || shape.kind === 'circle'
                ? { ...shape, center: [x, y] }
                : { ...shape, center: [x, y, z] },
            )
          }
        />
        {shape.kind === 'rectangle' || shape.kind === 'box' ? (
          <VecField
            label={t('stageInspector.colliders.size')}
            value={[shape.size[0], shape.size[1], shape.size[2] ?? 0]}
            dimensions={shape.kind === 'box' ? 3 : 2}
            min={MIN_EXTENT}
            max={MAX_COLLIDER_COORDINATE}
            step={step}
            disabled={disabled}
            onCommit={([x, y, z]) =>
              apply(
                shape.kind === 'box' ? { ...shape, size: [x, y, z] } : { ...shape, size: [x, y] },
              )
            }
          />
        ) : (
          <div className="grid grid-cols-2 gap-1">
            {extent(t('stageInspector.colliders.radius'), shape.radius, (radius) =>
              apply({ ...shape, radius }),
            )}
            {'height' in shape
              ? extent(t('stageInspector.colliders.height'), shape.height, (height) =>
                  apply({ ...shape, height }),
                )
              : null}
          </div>
        )}
      </>
    );
  };

  return (
    <fieldset className="min-w-0 space-y-3" disabled={disabled}>
      {colliders.map((collider, index) => {
        const role = collider.role ?? 'solid';
        const name = collider.id;
        return (
          <div
            key={name}
            role="group"
            aria-label={t('stageInspector.colliders.item', { id: name })}
            className="space-y-1.5 rounded border border-border/60 p-2"
          >
            <div className="flex items-center gap-1.5">
              <Input
                aria-label={t('stageInspector.colliders.id')}
                defaultValue={name}
                disabled={disabled}
                className="h-6 text-xs"
                onBlur={(event) => {
                  const input = event.currentTarget;
                  const id = entityIdSchema.safeParse(input.value.trim());
                  if (!id.success) {
                    setProblem(t('stageInspector.colliders.invalidId'));
                    input.value = name;
                  } else if (id.data !== name)
                    void replace(index, { ...collider, id: id.data }).then((ok) => {
                      if (!ok) input.value = name;
                    });
                }}
              />
              <Switch
                aria-label={t('stageInspector.colliders.enabled')}
                checked={collider.enabled ?? true}
                disabled={disabled}
                onCheckedChange={(enabled) => void replace(index, { ...collider, enabled })}
              />
              <Button
                type="button"
                size="icon-xs"
                variant="ghost"
                aria-label={t('stageInspector.colliders.remove', { id: name })}
                disabled={disabled}
                onClick={() => void commit(colliders.filter((_, at) => at !== index))}
              >
                <Trash2 className="size-3" aria-hidden="true" />
              </Button>
            </div>
            {choice(
              t('stageInspector.colliders.role'),
              role,
              colliderRoles,
              (value) => t(`stageInspector.colliders.roles.${value}`),
              (next) =>
                void replace(index, {
                  ...collider,
                  role: next,
                  // Only a polygon can contain.
                  shape:
                    next === 'containment' && collider.shape.kind !== 'polygon'
                      ? defaultColliderShape('polygon', world)
                      : collider.shape,
                }),
            )}
            {choice(
              t('stageInspector.colliders.shape'),
              collider.shape.kind,
              role === 'containment' ? (['polygon'] as const) : kinds,
              (value) => t(`stageInspector.colliders.shapes.${value}`),
              (kind) =>
                void replace(index, { ...collider, shape: defaultColliderShape(kind, world) }),
            )}
            {shapeFields(collider.shape, (shape) => void replace(index, { ...collider, shape }))}
            <ScrubNumberField
              label={t('stageInspector.colliders.layers')}
              ariaLabel={t('stageInspector.colliders.layers')}
              value={collider.layers ?? 1}
              min={1}
              max={MAX_COLLIDER_LAYERS}
              step={1}
              precision={0}
              disabled={disabled}
              onCommit={(layers) =>
                void replace(index, { ...collider, layers: Math.round(layers) })
              }
            />
            <label className="flex items-center justify-between gap-2">
              <span className="text-[11px] text-muted-foreground">
                {t('stageInspector.colliders.tag')}
              </span>
              <Input
                key={collider.tag ?? ''}
                aria-label={t('stageInspector.colliders.tag')}
                defaultValue={collider.tag ?? ''}
                maxLength={128}
                disabled={disabled}
                className="h-6 w-36 text-xs"
                onBlur={(event) => {
                  const tag = event.currentTarget.value.trim();
                  if (tag === (collider.tag ?? '')) return;
                  const { tag: _removed, ...rest } = collider;
                  void replace(index, tag ? { ...rest, tag } : rest);
                }}
              />
            </label>
          </div>
        );
      })}
      {problem ? (
        <p role="alert" className="text-xs text-destructive">
          {problem}
        </p>
      ) : null}
      <Button
        type="button"
        size="xs"
        variant="outline"
        disabled={disabled || colliders.length >= MAX_STAGE_NODE_COLLIDERS}
        onClick={() =>
          void commit([
            ...colliders,
            {
              id: uniqueSpatialId(
                'collider',
                colliders.map((item) => item.id),
              ),
              shape: defaultColliderShape(kinds[0]!, world),
            },
          ])
        }
      >
        <Plus className="size-3" aria-hidden="true" />
        {t('stageInspector.colliders.add')}
      </Button>
    </fieldset>
  );
}

function PolygonFields({
  shape,
  world,
  disabled,
  step,
  onChange,
}: {
  shape: PolygonShape;
  world: boolean;
  disabled: boolean;
  step: number;
  onChange: (next: PolygonShape) => void;
}) {
  const { t } = useTranslation('workspace');
  const { points } = shape;
  const bounded = shape.yMin !== undefined && shape.yMax !== undefined;
  const axes = world ? (['x', 'z'] as const) : (['x', 'y'] as const);
  return (
    <div className="space-y-1">
      <div className="text-[11px] text-muted-foreground">
        {t('stageInspector.colliders.points')}
      </div>
      {points.map((point, index) => (
        <div key={index} className="flex items-center gap-1">
          {axes.map((axis, component) => (
            <ScrubNumberField
              key={axis}
              axis={axis}
              ariaLabel={t('stageInspector.colliders.pointAxis', {
                index: index + 1,
                axis: axis.toUpperCase(),
              })}
              value={point[component]!}
              min={-MAX_COLLIDER_COORDINATE}
              max={MAX_COLLIDER_COORDINATE}
              step={step}
              disabled={disabled}
              onCommit={(next) =>
                onChange({
                  ...shape,
                  points: points.map((item, at): [number, number] =>
                    at !== index ? item : component === 0 ? [next, item[1]] : [item[0], next],
                  ),
                })
              }
            />
          ))}
          <Button
            type="button"
            size="icon-xs"
            variant="ghost"
            aria-label={t('stageInspector.colliders.insertPoint', { index: index + 1 })}
            disabled={disabled || points.length >= MAX_COLLIDER_POLYGON_POINTS}
            onClick={() => {
              const after = points[(index + 1) % points.length]!;
              const middle: [number, number] = [
                (point[0] + after[0]) / 2,
                (point[1] + after[1]) / 2,
              ];
              onChange({
                ...shape,
                points: [...points.slice(0, index + 1), middle, ...points.slice(index + 1)],
              });
            }}
          >
            <Plus className="size-3" aria-hidden="true" />
          </Button>
          <Button
            type="button"
            size="icon-xs"
            variant="ghost"
            aria-label={t('stageInspector.colliders.removePoint', { index: index + 1 })}
            disabled={disabled || points.length <= 3}
            onClick={() => onChange({ ...shape, points: points.filter((_, at) => at !== index) })}
          >
            <Trash2 className="size-3" aria-hidden="true" />
          </Button>
        </div>
      ))}
      {world ? (
        <>
          <label className="flex h-6 items-center gap-2 text-xs">
            <Switch
              checked={bounded}
              disabled={disabled}
              onCheckedChange={(next) => {
                const { yMin: _min, yMax: _max, ...open } = shape;
                onChange(next ? { ...open, yMin: 0, yMax: 2 } : open);
              }}
            />
            {t('stageInspector.colliders.bounded')}
          </label>
          {bounded ? (
            <div className="grid grid-cols-2 gap-1">
              {(['yMin', 'yMax'] as const).map((key) => (
                <ScrubNumberField
                  key={key}
                  label={t(`stageInspector.colliders.${key}`)}
                  ariaLabel={t(`stageInspector.colliders.${key}`)}
                  value={shape[key]!}
                  min={-MAX_COLLIDER_COORDINATE}
                  max={MAX_COLLIDER_COORDINATE}
                  step={step}
                  disabled={disabled}
                  onCommit={(next) => onChange({ ...shape, [key]: next })}
                />
              ))}
            </div>
          ) : null}
        </>
      ) : null}
    </div>
  );
}
