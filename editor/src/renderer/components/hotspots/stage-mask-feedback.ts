import type { StageVisualRegion } from './stage-visual-focus-session';
import type { StageRect, StageSize } from '@/components/image-stage/image-stage-transforms';

type Point = readonly [number, number];
type Polygon = readonly Point[];

const cross = (a: Point, b: Point, c: Point) =>
  (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);

// Triangulate before clipping: clipping a concave polygon directly against a
// texel run can introduce spurious connecting edges in disconnected pieces.
function triangles(vertices: Polygon): Polygon[] | null {
  const area = vertices.reduce((sum, a, i) => {
    const b = vertices[(i + 1) % vertices.length]!;
    return sum + a[0] * b[1] - a[1] * b[0];
  }, 0);
  if (area === 0) return null;
  const points = area > 0 ? [...vertices] : [...vertices].reverse();
  const result: Polygon[] = [];
  while (points.length > 3) {
    const index = points.findIndex((b, i) => {
      const a = points[(i + points.length - 1) % points.length]!;
      const c = points[(i + 1) % points.length]!;
      return (
        cross(a, b, c) > 0 &&
        !points.some(
          (p) =>
            p !== a &&
            p !== b &&
            p !== c &&
            cross(a, b, p) >= 0 &&
            cross(b, c, p) >= 0 &&
            cross(c, a, p) >= 0,
        )
      );
    });
    if (index < 0) return null;
    result.push([
      points[(index + points.length - 1) % points.length]!,
      points[index]!,
      points[(index + 1) % points.length]!,
    ]);
    points.splice(index, 1);
  }
  if (points.length === 3 && cross(points[0]!, points[1]!, points[2]!) > 0) result.push(points);
  return result;
}

function clip(points: Polygon, axis: 0 | 1, limit: number, sign: number): Point[] {
  const result: Point[] = [];
  for (let i = 0; i < points.length; i++) {
    const a = points[i]!,
      b = points[(i + 1) % points.length]!;
    const da = (a[axis] - limit) * sign,
      db = (b[axis] - limit) * sign;
    if (da >= 0) result.push(a);
    if ((da < 0 && db > 0) || (da > 0 && db < 0)) {
      const t = da / (da - db);
      result.push([a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t]);
    }
  }
  return result;
}

export function stageMaskFeedbackPath(
  region: StageVisualRegion,
  raster: Pick<ImageData, 'width' | 'height' | 'data'>,
  visual: StageRect,
): string | null {
  const { width, height, data } = raster;
  if (!width || !height || data.length !== width * height * 4 || width * height > 16_777_216)
    return null;
  const explicitRect = region.shape === 'rect' ? region.rect : undefined;
  const envelope = explicitRect
    ? {
        x: explicitRect.x - visual.x,
        y: explicitRect.y - visual.y,
        width: explicitRect.width,
        height: explicitRect.height,
      }
    : { x: 0, y: 0, width: visual.width, height: visual.height };
  const r = region.shape === 'normalized-rect' ? region.rect : undefined;
  const polygon: Polygon | undefined =
    region.shape === 'polygon'
      ? region.polygon
      : r
        ? [
            [r.x, r.y],
            [r.x + r.width, r.y],
            [r.x + r.width, r.y + r.height],
            [r.x, r.y + r.height],
          ]
        : undefined;
  const parts = polygon ? triangles(polygon) : null;
  if (polygon && !parts) return null;
  const opaque =
    region.maskMode === 'alpha-or-luminance' &&
    !data.some((value, i) => i % 4 === 3 && value !== 255);
  const covered = (x: number, y: number) => {
    const i = (y * width + x) * 4;
    const a = data[i + 3]!;
    if (region.maskMode === 'indexed') return a !== 0 && data[i] === region.maskIndex;
    const value = opaque ? (54 * data[i]! + 183 * data[i + 1]! + 19 * data[i + 2]! + 128) >> 8 : a;
    return (
      (region.maskMode !== 'alpha-or-luminance' || value !== 0) &&
      value / 255 >= (region.alphaThreshold ?? 0.5)
    );
  };
  const paths: string[] = [];
  const append = (poly: Polygon) => {
    if (
      poly.length < 3 ||
      !poly.some((p, i) => cross(poly[0]!, p, poly[(i + 1) % poly.length]!) > 0)
    )
      return;
    paths.push(
      poly
        .map(
          ([x, y], i) =>
            `${i ? 'L' : 'M'}${envelope.x + x * envelope.width},${envelope.y + y * envelope.height}`,
        )
        .join('') + 'Z',
    );
  };
  // Merge identical runs between consecutive rows before generating vector
  // coverage. Bound pathological checkerboards rather than freezing the UI.
  let active = new Map<string, { x0: number; x1: number; y0: number }>();
  let clippingWork = 0;
  const emit = (run: { x0: number; x1: number; y0: number }, y1: number) => {
    clippingWork += parts?.length ?? 1;
    if (clippingWork > 500_000) return;
    const x0 = run.x0 / width,
      x1 = run.x1 / width,
      y0 = run.y0 / height,
      bottom = y1 / height;
    if (!parts)
      append([
        [x0, y0],
        [x1, y0],
        [x1, bottom],
        [x0, bottom],
      ]);
    else
      for (const triangle of parts)
        append(clip(clip(clip(clip(triangle, 0, x0, 1), 0, x1, -1), 1, y0, 1), 1, bottom, -1));
  };
  for (let y = 0; y < height; y++) {
    const next = new Map<string, { x0: number; x1: number; y0: number }>();
    for (let x = 0; x < width;) {
      if (!covered(x, y)) {
        x++;
        continue;
      }
      const x0 = x++;
      while (x < width && covered(x, y)) x++;
      const key = `${x0}:${x}`;
      next.set(key, active.get(key) ?? { x0, x1: x, y0: y });
      active.delete(key);
    }
    for (const run of active.values()) emit(run, y);
    if (paths.length > 50_000 || clippingWork > 500_000) return null;
    active = next;
  }
  for (const run of active.values()) emit(run, height);
  return paths.length > 50_000 || clippingWork > 500_000 ? null : paths.join('');
}

export interface StageMaskFeedback {
  regionId: string;
  path: string;
  logicalSize: StageSize;
  tolerance: number;
}
