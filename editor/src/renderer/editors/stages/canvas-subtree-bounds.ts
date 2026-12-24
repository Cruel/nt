import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { maximumLocalEdge } from '../../../shared/project-schema/stage-node-attachments';

type Rect = NonNullable<StageNodeData['bounds']>;
type Point = readonly [number, number, number];

/** T(position) · Ry · Rx · Rz · S · T(-pivot), as in the runtime. */
function toParent(transform: StageNodeData['transform'], point: Point): Point {
  const scale = transform?.scale ?? [1, 1, 1];
  const pivot = transform?.pivot ?? [0, 0, 0];
  const position = transform?.position ?? [0, 0, 0];
  const [rx, ry, rz] = (transform?.rotationDeg ?? [0, 0, 0]).map(
    (degrees) => (degrees * Math.PI) / 180,
  ) as [number, number, number];
  let [x, y, z] = point.map((value, axis) => (value - pivot[axis]!) * scale[axis]!) as [
    number,
    number,
    number,
  ];
  [x, y] = [x * Math.cos(rz) - y * Math.sin(rz), x * Math.sin(rz) + y * Math.cos(rz)];
  [y, z] = [y * Math.cos(rx) - z * Math.sin(rx), y * Math.sin(rx) + z * Math.cos(rx)];
  [x, z] = [x * Math.cos(ry) + z * Math.sin(ry), z * Math.cos(ry) - x * Math.sin(ry)];
  return [x + position[0], y + position[1], z + position[2]];
}

/**
 * The authored extent of a Canvas group in its own coordinates, or null when nothing below it has
 * bounds. A one-time starting value: nothing keeps it in step with later edits.
 */
export function canvasSubtreeBounds(
  root: StageNodeData,
  project: AuthoringProject | null | undefined,
): Rect | null {
  let [left, top, right, bottom] = [Infinity, Infinity, -Infinity, -Infinity];
  const visit = (
    node: StageNodeData,
    toRoot: (point: Point) => Point,
    compositions: readonly string[],
  ) => {
    if (node.bounds) {
      const { x, y, width, height } = node.bounds;
      for (const corner of [
        [x, y, 0],
        [x + width, y, 0],
        [x, y + height, 0],
        [x + width, y + height, 0],
      ] as const) {
        const [px, py] = toRoot(corner);
        left = Math.min(left, px);
        top = Math.min(top, py);
        right = Math.max(right, px);
        bottom = Math.max(bottom, py);
      }
    }
    const mounted = node.composition?.$ref.id;
    const instance =
      mounted && !compositions.includes(mounted)
        ? (project?.compositions?.[mounted]?.data.nodes ?? [])
        : [];
    const path = mounted ? [...compositions, mounted] : compositions;
    for (const child of [...(node.children ?? []), ...instance])
      visit(child, (point) => toRoot(toParent(child.transform, point)), path);
  };
  visit(root, (point) => point, []);
  if (!Number.isFinite(left + top + right + bottom)) return null;
  const edge = (value: number) =>
    Math.min(maximumLocalEdge, Math.max(-maximumLocalEdge, Number(value.toFixed(3)) + 0));
  const [x, y] = [edge(left), edge(top)];
  const [width, height] = [edge(right) - x, edge(bottom) - y].map((size) =>
    Number(size.toFixed(3)),
  ) as [number, number];
  return width > 0 && height > 0 ? { x, y, width, height } : null;
}
