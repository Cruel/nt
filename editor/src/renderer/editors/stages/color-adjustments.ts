import { identityColorMatrix } from '../../../shared/project-schema/stage-node-attachments';

/** Convenience controls. Only the matrix they produce is stored. */
export interface ColorAdjustments {
  /** Multiplies RGB. */
  brightness: number;
  /** Scales RGB around middle gray. */
  contrast: number;
  saturation: number;
  hueDeg: number;
  tint: string;
}

export const neutralColorAdjustments: ColorAdjustments = {
  brightness: 1,
  contrast: 1,
  saturation: 1,
  hueDeg: 0,
  tint: '#ffffff',
};

const LUMA = [0.2126, 0.7152, 0.0722] as const;
type Rgb3x3 = readonly [
  readonly [number, number, number],
  readonly [number, number, number],
  readonly [number, number, number],
];

function rgbMatrix(rows: Rgb3x3, offset = 0): number[] {
  return [...rows.flatMap((row) => [...row, 0, offset]), 0, 0, 0, 1, 0];
}

function scaleRgb(r: number, g: number, b: number, offset = 0): number[] {
  return rgbMatrix(
    [
      [r, 0, 0],
      [0, g, 0],
      [0, 0, b],
    ],
    offset,
  );
}

/** The matrix that applies `first`, then `second`, without clamping in between. */
export function composeColorMatrices(first: readonly number[], second: readonly number[]) {
  return Array.from({ length: 20 }, (_, index) => {
    const row = Math.floor(index / 5) * 5;
    const column = index % 5;
    let sum = column === 4 ? second[row + 4]! : 0;
    for (let i = 0; i < 4; i += 1) sum += second[row + i]! * first[i * 5 + column]!;
    return sum;
  });
}

function saturation(amount: number): number[] {
  const row = (index: number) =>
    LUMA.map((luma, column) => luma * (1 - amount) + (column === index ? amount : 0)) as [
      number,
      number,
      number,
    ];
  return rgbMatrix([row(0), row(1), row(2)]);
}

/** Rotates around the gray axis, so neutral colors keep their value. */
function hue(degrees: number): number[] {
  const angle = (degrees * Math.PI) / 180;
  const cos = Math.cos(angle);
  const sin = Math.sin(angle) / Math.sqrt(3);
  const even = (1 - cos) / 3;
  return rgbMatrix([
    [cos + even, even - sin, even + sin],
    [even + sin, cos + even, even - sin],
    [even - sin, even + sin, cos + even],
  ]);
}

function tint(color: string): number[] {
  const channel = (index: number) => Number.parseInt(color.slice(1 + index * 2, 3 + index * 2), 16);
  const [r, g, b] = [channel(0), channel(1), channel(2)].map((value) =>
    Number.isFinite(value) ? value / 255 : 1,
  );
  return scaleRgb(r!, g!, b!);
}

/** Bakes the adjustments on top of `base`. */
export function bakeColorAdjustments(base: readonly number[], value: ColorAdjustments): number[] {
  return [
    scaleRgb(value.brightness, value.brightness, value.brightness),
    scaleRgb(value.contrast, value.contrast, value.contrast, (1 - value.contrast) / 2),
    saturation(value.saturation),
    hue(value.hueDeg),
    tint(value.tint),
  ]
    .reduce<number[]>(composeColorMatrices, [...(base.length === 20 ? base : identityColorMatrix)])
    .map((entry) => {
      const rounded = Number(entry.toFixed(6));
      return Object.is(rounded, -0) ? 0 : rounded;
    });
}
