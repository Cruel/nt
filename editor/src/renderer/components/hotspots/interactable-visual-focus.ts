import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  interactableInputRegionSchema,
  parseInteractableData,
  type InteractableInputRegion,
} from '../../../shared/project-schema/authoring-interactables';
import { resolveGameplayInstanceRecord } from '../../../shared/project-schema/authoring-archetypes';
import { jsonValuesEqual, toJsonValue } from '@/project/json-value';
import { projectEdits } from '@/commands/project-editing';
import { useProjectStore } from '@/project/project-store';
import type { EditableHotspot } from './hotspot-types';
import type { ImageNormalizedRect } from '../../../shared/project-schema/authoring-hotspots';
import {
  imageIdentity,
  visualSource,
  stageVisualMaskIssue,
  type StageVisualFocusBaseline,
  type StageVisualMaskSources,
  type StageVisualRegion,
} from './stage-visual-focus-session';

export interface InteractableVisualFocusBaseline {
  ownerId: string;
  source: StageVisualFocusBaseline['source'];
  visual: StageVisualFocusBaseline['visual'];
  bounds: StageVisualFocusBaseline['bounds'];
  regions: InteractableInputRegion[];
}

const equal = (a: unknown, b: unknown) =>
  jsonValuesEqual(
    toJsonValue(JSON.parse(JSON.stringify(a))),
    toJsonValue(JSON.parse(JSON.stringify(b))),
  );

function effective(project: AuthoringProject, id: string) {
  const record = project.interactables[id];
  return record
    ? parseInteractableData(resolveGameplayInstanceRecord(project, 'interactable', record)?.data)
    : null;
}

export function captureInteractableVisualFocus(
  project: AuthoringProject,
  ownerId: string,
): InteractableVisualFocusBaseline | null {
  const data = effective(project, ownerId);
  const visual = data?.presentation.visual;
  if (!data || !visual || data.presentation.mesh) return null;
  const size =
    visual.kind === 'image'
      ? project.assets[visual.image.$ref.id]?.data.imageMetadata
      : project.animations[visual.animation.$ref.id]?.data.canvas;
  if (!size || !size.width || !size.height) return null;
  const bounds = { x: 0, y: 0, width: size.width, height: size.height };
  const source = visualSource(project, { id: ownerId, visual, bounds });
  if (!source) return null;
  return { ownerId, visual, bounds, source, regions: data.presentation.inputRegions ?? [] };
}

/** Geometry adapter only. Semantic fields stay on the Interactable item. */
export function interactableRegionGeometry(
  region: InteractableInputRegion,
  sampledBounds?: ImageNormalizedRect,
): StageVisualRegion {
  const {
    id,
    shape,
    polygon,
    highlight,
    inputOrder,
    alphaMask,
    alphaThreshold,
    sampleVisualAlpha,
    hitTolerance,
    maskMode,
    maskIndex,
  } = region;
  const shared = {
    id,
    highlight,
    inputOrder,
    alphaMask,
    alphaThreshold,
    sampleVisualAlpha,
    hitTolerance,
    maskMode,
    maskIndex,
  };
  if (shape.kind === 'box')
    return { ...shared, shape: 'box', minimum: shape.minimum, maximum: shape.maximum };
  const bounds = sampledBounds ?? shape.bounds;
  if (polygon)
    return {
      ...shared,
      shape: 'polygon',
      polygon: polygon.map(({ x, y }) => [
        bounds.x + x * bounds.width,
        bounds.y + y * bounds.height,
      ]),
    };
  return { ...shared, shape: 'normalized-rect', rect: bounds };
}

export function interactableFocusItem(region: InteractableInputRegion): EditableHotspot {
  const { shape, ...behavior } = region;
  return {
    ...behavior,
    ...(shape.kind === 'rect' ? { shape } : {}),
    stageRegion: interactableRegionGeometry(region),
    interactableRegion: region,
  };
}

export function updateInteractableFocusGeometry(
  item: EditableHotspot,
  geometry: StageVisualRegion,
): EditableHotspot {
  const previous = item.interactableRegion;
  const {
    id,
    rect,
    polygon,
    highlight,
    inputOrder,
    alphaMask,
    alphaThreshold,
    sampleVisualAlpha,
    hitTolerance,
    maskMode,
    maskIndex,
  } = geometry;
  const base = previous ?? {
    id,
    label: item.label,
    condition: item.condition,
    target: { kind: 'owner' as const },
    inputOrder: item.inputOrder,
    highlight: item.highlight,
    shape: { kind: 'rect' as const, bounds: { x: 0, y: 0, width: 1, height: 1 } },
  };
  const oldShape = base.shape.kind === 'rect' ? base.shape : undefined;
  const oldBounds = oldShape?.bounds ?? { x: 0, y: 0, width: 1, height: 1 };
  const oldPolygon = previous?.polygon;
  const samePolygon =
    !!oldPolygon &&
    geometry.shape === 'polygon' &&
    equal(interactableRegionGeometry(previous!).polygon, polygon);
  // The shared canvas edits full-image coordinates; the runtime contract
  // stores vertices relative to the animated rectangular envelope.
  const bounds =
    geometry.shape === 'polygon'
      ? (() => {
          if (!polygon || samePolygon) return oldBounds;
          const x = Math.min(oldBounds.x, ...polygon.map(([x]) => x));
          const y = Math.min(oldBounds.y, ...polygon.map(([, y]) => y));
          const right = Math.max(oldBounds.x + oldBounds.width, ...polygon.map(([x]) => x));
          const bottom = Math.max(oldBounds.y + oldBounds.height, ...polygon.map(([, y]) => y));
          return { x, y, width: right - x, height: bottom - y };
        })()
      : (rect ?? oldBounds);
  const shape = {
    kind: 'rect' as const,
    bounds,
    ...(oldShape?.motionTracks ? { motionTracks: oldShape.motionTracks } : {}),
  };
  const updated = interactableInputRegionSchema.parse(
    JSON.parse(
      JSON.stringify({
        ...base,
        id,
        shape,
        highlight: highlight ?? base.highlight,
        inputOrder: inputOrder ?? base.inputOrder,
        polygon:
          geometry.shape === 'polygon'
            ? samePolygon
              ? oldPolygon
              : polygon?.map(([x, y]) => ({
                  x: Math.max(0, Math.min(1, (x - bounds.x) / bounds.width)),
                  y: Math.max(0, Math.min(1, (y - bounds.y) / bounds.height)),
                }))
            : undefined,
        alphaMask,
        alphaThreshold,
        sampleVisualAlpha,
        hitTolerance,
        maskMode,
        maskIndex,
      }),
    ),
  );
  return interactableFocusItem(updated);
}

/** Strict compare-and-swap at the acknowledged command queue. World volumes
 * stay in their original positions and never enter the 2D Focus history. */
export function projectInteractableVisualFocus(
  project: AuthoringProject,
  baseline: InteractableVisualFocusBaseline,
  draft: readonly InteractableInputRegion[],
  maskSources: StageVisualMaskSources,
): InteractableInputRegion[] | null {
  const latest = captureInteractableVisualFocus(project, baseline.ownerId);
  if (!latest || !equal(latest.source, baseline.source) || !equal(latest.regions, baseline.regions))
    return null;
  const ids = new Set(draft.map((region) => region.id));
  if (
    ids.size !== draft.length ||
    draft.some((region) => {
      const geometry = interactableRegionGeometry(region);
      const id = region.alphaMask?.$ref.id;
      return (
        !interactableInputRegionSchema.safeParse(region).success ||
        region.shape.kind === 'box' ||
        !!stageVisualMaskIssue(project, geometry) ||
        (!!id &&
          (!Object.hasOwn(maskSources, id) || !equal(maskSources[id], imageIdentity(project, id))))
      );
    })
  )
    return null;
  const byId = new Map(draft.map((region) => [region.id, region]));
  const result = latest.regions.flatMap((region) => {
    if (region.shape.kind === 'box') return [region];
    const replacement = byId.get(region.id);
    byId.delete(region.id);
    return replacement ? [replacement] : [];
  });
  result.push(...byId.values());
  return result.length <= 128 && new Set(result.map((region) => region.id)).size === result.length
    ? result
    : null;
}

export function commitInteractableVisualFocus(
  baseline: InteractableVisualFocusBaseline,
  draft: readonly InteractableInputRegion[],
  masks: StageVisualMaskSources,
  label: string,
) {
  const instance = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(() => {
    const state = useProjectStore.getState();
    const project = state.admittedProject;
    if (!project || state.projectInstanceId !== instance) throw new Error('stale-source');
    const regions = projectInteractableVisualFocus(project, baseline, draft, masks);
    const data = effective(project, baseline.ownerId);
    if (!regions || !data) throw new Error('stale-source');
    const command = projectEdits.recordData({
      record: { collection: 'interactables', id: baseline.ownerId },
      before: data,
      after: { ...data, presentation: { ...data.presentation, inputRegions: regions } },
      label,
    });
    if (!command) throw new Error('unchanged-region');
    return command();
  });
}
