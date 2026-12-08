import type { ImageNormalizedRect } from '../../../shared/project-schema/authoring-hotspots';
import type { HotspotStageItem } from '@/components/image-stage/HotspotImageStage';
import type { EditableHotspot } from './hotspot-types';
import type { StageVisualFocusBaseline, StageVisualRegion } from './stage-visual-focus-session';

export function stageFocusItem(
  region: StageVisualRegion,
  bounds: StageVisualFocusBaseline['bounds'],
): EditableHotspot {
  let rect: ImageNormalizedRect | undefined;
  if (region.shape === 'bounds') rect = { x: 0, y: 0, width: 1, height: 1 };
  if (region.shape === 'normalized-rect') rect = region.rect;
  if (region.shape === 'rect' && region.rect) {
    rect = {
      x: (region.rect.x - bounds.x) / bounds.width,
      y: (region.rect.y - bounds.y) / bounds.height,
      width: region.rect.width / bounds.width,
      height: region.rect.height / bounds.height,
    };
  }
  return {
    id: region.id,
    label: region.id,
    condition: { kind: 'always' },
    inputOrder: region.inputOrder ?? 0,
    highlight: region.highlight ?? { kind: 'default' },
    target: { kind: 'none' },
    ...(rect ? { shape: { kind: 'rect' as const, bounds: rect } } : {}),
    stageRegion: region,
  };
}

export function stageFocusGeometry(
  item: EditableHotspot,
  bounds: StageVisualFocusBaseline['bounds'],
): HotspotStageItem {
  const tolerance = item.stageRegion?.hitTolerance ?? 0;
  const base = {
    id: item.id,
    label: item.label,
    inputOrder: item.inputOrder,
    masked: !!(item.stageRegion?.alphaMask || item.stageRegion?.sampleVisualAlpha),
    ...(tolerance > 0 && bounds.width > 0 && bounds.height > 0
      ? { hitTolerance: { x: tolerance / bounds.width, y: tolerance / bounds.height } }
      : {}),
  };
  if (item.stageRegion?.shape === 'polygon' && item.stageRegion.polygon)
    return {
      ...base,
      geometry: {
        kind: 'polygon',
        vertices: item.stageRegion.polygon.map(([x, y]) => ({ x, y })),
      },
    };
  return item.shape ? { ...base, bounds: item.shape.bounds } : base;
}

export function stageFocusRect(
  region: StageVisualRegion,
  bounds: ImageNormalizedRect,
): StageVisualRegion {
  const { polygon: _polygon, minimum: _minimum, maximum: _maximum, ...rest } = region;
  return { ...rest, shape: 'normalized-rect', rect: bounds };
}
