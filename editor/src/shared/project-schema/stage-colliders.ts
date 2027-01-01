import { z } from 'zod';
import { entityIdSchema } from './authoring-common';

export const MAX_STAGE_NODE_COLLIDERS = 128;
export const MAX_COLLIDER_POLYGON_POINTS = 128;
export const MAX_COLLIDER_LAYERS = 0xffffffff;
export const MAX_COLLIDER_COORDINATE = 1048576;
export const colliderRoles = ['solid', 'trigger', 'containment'] as const;
export const canvasColliderKinds = ['rectangle', 'circle', 'capsule', 'polygon'] as const;
export const worldColliderKinds = ['box', 'sphere', 'capsule', 'cylinder', 'polygon'] as const;

const coordinate = z.number().finite().min(-MAX_COLLIDER_COORDINATE).max(MAX_COLLIDER_COORDINATE);
const size = z.number().finite().positive().max(MAX_COLLIDER_COORDINATE);
const vec2 = z.tuple([coordinate, coordinate]);
const vec3 = z.tuple([coordinate, coordinate, coordinate]);
const capsuleHeight = size.describe(
  'Total height along local Y, both caps included. At least twice the radius.',
);

export const colliderShapeSchema = z.discriminatedUnion('kind', [
  z
    .object({ kind: z.literal('rectangle'), center: vec2.optional(), size: z.tuple([size, size]) })
    .strict()
    .describe('Canvas only. Rotate the Node to rotate it.'),
  z
    .object({ kind: z.literal('circle'), center: vec2.optional(), radius: size })
    .strict()
    .describe('Canvas only.'),
  z
    .object({
      kind: z.literal('capsule'),
      center: vec3.optional().describe('Z must be 0 on a Canvas Stage.'),
      radius: size,
      height: capsuleHeight,
    })
    .strict()
    .describe('Canvas or World, along local Y.'),
  z
    .object({
      kind: z.literal('polygon'),
      points: z
        .array(vec2)
        .min(3)
        .max(MAX_COLLIDER_POLYGON_POINTS)
        .describe('Simple outline, concave or convex: [x, y] on Canvas, [x, z] in World.'),
      yMin: coordinate
        .optional()
        .describe('World only. Set both yMin and yMax, or neither for an unbounded extrusion.'),
      yMax: coordinate.optional(),
    })
    .strict()
    .describe('Canvas or World. The only shape that can define containment.'),
  z
    .object({
      kind: z.literal('box'),
      center: vec3.optional(),
      size: z.tuple([size, size, size]),
    })
    .strict()
    .describe('World only.'),
  z
    .object({ kind: z.literal('sphere'), center: vec3.optional(), radius: size })
    .strict()
    .describe('World only.'),
  z
    .object({ kind: z.literal('cylinder'), center: vec3.optional(), radius: size, height: size })
    .strict()
    .describe('World only, along local Y.'),
]);
export type ColliderShapeData = z.infer<typeof colliderShapeSchema>;
export type ColliderKind = ColliderShapeData['kind'];

export const colliderSchema = z
  .object({
    id: entityIdSchema,
    shape: colliderShapeSchema,
    role: z.enum(colliderRoles).optional().describe('Defaults to solid.'),
    layers: z
      .number()
      .int()
      .min(1)
      .max(MAX_COLLIDER_LAYERS)
      .optional()
      .describe('Bit mask. A query matches on any shared bit. Defaults to 1.'),
    enabled: z.boolean().optional().describe('Defaults to true. Independent of visibility.'),
    tag: z.string().min(1).max(128).optional().describe('Free label returned with every hit.'),
  })
  .strict();
export const collidersSchema = z.array(colliderSchema).min(1).max(MAX_STAGE_NODE_COLLIDERS);
export type ColliderData = z.infer<typeof colliderSchema>;

type Point = readonly [number, number];
const cross = (a: Point, b: Point, c: Point) =>
  (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
const within = (a: Point, b: Point, p: Point) =>
  p[0] >= Math.min(a[0], b[0]) &&
  p[0] <= Math.max(a[0], b[0]) &&
  p[1] >= Math.min(a[1], b[1]) &&
  p[1] <= Math.max(a[1], b[1]);

function segmentsTouch(a: Point, b: Point, c: Point, d: Point) {
  const abc = cross(a, b, c);
  const abd = cross(a, b, d);
  const cda = cross(c, d, a);
  const cdb = cross(c, d, b);
  return (
    (Math.sign(abc) * Math.sign(abd) < 0 && Math.sign(cda) * Math.sign(cdb) < 0) ||
    (abc === 0 && within(a, b, c)) ||
    (abd === 0 && within(a, b, d)) ||
    (cda === 0 && within(c, d, a)) ||
    (cdb === 0 && within(c, d, b))
  );
}

export function colliderPolygonProblem(authored: readonly Point[]): string | null {
  const n = authored.length;
  if (n < 3 || n > MAX_COLLIDER_POLYGON_POINTS) return 'A Collider polygon needs 3 to 128 points.';
  // The runtime stores single precision, where close points can coincide.
  const points = authored.map(([x, y]): Point => [Math.fround(x), Math.fround(y)]);
  const at = (index: number) => points[index % n]!;
  for (let i = 0; i < n; ++i)
    if (at(i)[0] === at(i + 1)[0] && at(i)[1] === at(i + 1)[1])
      return 'Collider polygon edges need two different points.';
  for (let i = 0; i < n; ++i) {
    const [a, b, c] = [at(i), at(i + 1), at(i + 2)];
    const turn = (b[0] - a[0]) * (c[0] - b[0]) + (b[1] - a[1]) * (c[1] - b[1]);
    if (cross(a, b, c) === 0 && turn < 0) return 'A Collider polygon must not intersect itself.';
    for (let j = i + 2; j < n; ++j)
      if ((j + 1) % n !== i && segmentsTouch(a, b, at(j), at(j + 1)))
        return 'A Collider polygon must not intersect itself.';
  }
  let area = 0;
  for (let i = 1; i + 1 < n; ++i) area += cross(at(0), at(i), at(i + 1));
  return area === 0 ? 'A Collider polygon needs a nonzero area.' : null;
}

/** Mirrors core::collider_problem. A Composition has no space until it is mounted. */
export function colliderProblem(collider: ColliderData, space?: string): string | null {
  const { shape, role } = collider;
  const canvas = space === 'canvas-2d';
  if (canvas && (shape.kind === 'box' || shape.kind === 'sphere' || shape.kind === 'cylinder'))
    return 'This Collider shape requires a 3D World Stage.';
  if (space === 'world-3d' && (shape.kind === 'rectangle' || shape.kind === 'circle'))
    return 'This Collider shape requires a Canvas Stage.';
  if (role === 'containment' && shape.kind !== 'polygon')
    return 'Only a polygon Collider can define containment.';
  if (shape.kind === 'capsule') {
    if (canvas && (shape.center?.[2] ?? 0) !== 0)
      return 'A Canvas Collider center must have z = 0.';
    if (Math.fround(shape.height) < 2 * Math.fround(shape.radius))
      return 'A capsule height includes both caps, so it must be at least twice the radius.';
  }
  if (shape.kind !== 'polygon') return null;
  const { yMin, yMax } = shape;
  if ((yMin === undefined) !== (yMax === undefined))
    return 'Set both yMin and yMax, or neither for an unbounded extrusion.';
  if (yMin !== undefined && yMax !== undefined) {
    if (canvas) return 'Only a World polygon Collider has yMin and yMax.';
    if (!(Math.fround(yMin) < Math.fround(yMax))) return 'yMin must be below yMax.';
  }
  return colliderPolygonProblem(shape.points);
}

/** True when a YXZ Euler rotation is not purely about Y. */
export function hasPitchOrRoll(rotationDeg: readonly number[] | undefined): boolean {
  if (!rotationDeg) return false;
  const [x = 0, y = 0, z = 0] = rotationDeg.map((degrees) => (degrees * Math.PI) / 360);
  const qx = Math.cos(y) * Math.sin(x) * Math.cos(z) + Math.sin(y) * Math.cos(x) * Math.sin(z);
  const qz = Math.cos(y) * Math.cos(x) * Math.sin(z) - Math.sin(y) * Math.sin(x) * Math.cos(z);
  return Math.abs(qx) > 1e-6 || Math.abs(qz) > 1e-6;
}

/** Problems of one Node's Colliders, each with the path below `colliders`. */
export function colliderViolations(
  colliders: readonly ColliderData[],
  space: string | undefined,
  tilted: boolean,
): { path: (string | number)[]; message: string }[] {
  const seen = new Set<string>();
  return colliders.flatMap((collider, index) => {
    const problems: { path: (string | number)[]; message: string }[] = [];
    if (seen.has(collider.id))
      problems.push({ path: [index, 'id'], message: `Duplicate Collider ID '${collider.id}'.` });
    seen.add(collider.id);
    const problem = colliderProblem(collider, space);
    if (problem) problems.push({ path: [index], message: problem });
    else if (space !== 'canvas-2d' && tilted && collider.role === 'containment')
      problems.push({
        path: [index, 'role'],
        message:
          'A containment Collider must stay upright. Remove pitch and roll from this Node and its parents.',
      });
    return problems;
  });
}
