import {
  isUniformValueCompatible,
  type MaterialCurveStop,
  type MaterialGradientStop,
} from './project-schema/authoring-shaders';

export const MATERIAL_LUT_WIDTH = 128;

/** Mirrors `bake_material_lut` in engine/src/render/material_parameter_value.cpp. */
export interface BakedMaterialLut {
  rows: number;
  texels: Float32Array;
  /** Packed uniform per value: (row V, minimum, maximum, active). */
  parameters: [number, number, number, number][];
}

const srgbToLinear = (value: number) =>
  value <= 0.04045 ? value / 12.92 : ((value + 0.055) / 1.055) ** 2.4;
const linearToSrgb = (value: number) =>
  value <= 0.0031308 ? value * 12.92 : 1.055 * value ** (1 / 2.4) - 0.055;
const lerp = (from: number, to: number, progress: number) => from + (to - from) * progress;

function segment<T extends { t: number }>(stops: readonly T[], t: number) {
  // The last of several stops at one position wins, so equal positions step.
  const next = stops.findIndex((stop) => stop.t > t);
  if (next === 0) return { from: stops[0], to: stops[0], progress: 0 };
  const from = next < 0 ? stops[stops.length - 1] : stops[next - 1];
  if (next < 0) return { from, to: from, progress: 0 };
  return { from, to: stops[next], progress: (t - from.t) / (stops[next].t - from.t) };
}

export function sampleMaterialCurve(stops: readonly MaterialCurveStop[], t: number): number {
  const { from, to, progress } = segment(stops, t);
  const eased = from.mode === 'smooth' ? progress * progress * (3 - 2 * progress) : progress;
  return lerp(from.value, to.value, eased);
}

function sampleLinearGradient(stops: readonly MaterialGradientStop[], t: number): number[] {
  const { from, to, progress } = segment(stops, t);
  return from.rgba.map((channel, index) =>
    index < 3
      ? lerp(srgbToLinear(channel), srgbToLinear(to.rgba[index]), progress)
      : lerp(channel, to.rgba[index], progress),
  );
}

/** Straight-alpha sRGB color, for authoring controls. */
export function sampleMaterialGradient(
  stops: readonly MaterialGradientStop[],
  t: number,
): [number, number, number, number] {
  const [r, g, b, a] = sampleLinearGradient(stops, t);
  return [linearToSrgb(r), linearToSrgb(g), linearToSrgb(b), a];
}

export function bakeMaterialLut(
  values: readonly { type: 'curve' | 'gradient'; value: unknown }[],
): BakedMaterialLut {
  const rows = values.length;
  const texels = new Float32Array(rows * MATERIAL_LUT_WIDTH * 4);
  const parameters = values.map(({ type, value }, row): [number, number, number, number] => {
    const rowV = (row + 0.5) / rows;
    if (value == null || !isUniformValueCompatible(type, value)) return [rowV, 0, 0, 0];
    const offset = row * MATERIAL_LUT_WIDTH * 4;
    if (type === 'gradient') {
      const stops = value as MaterialGradientStop[];
      for (let column = 0; column < MATERIAL_LUT_WIDTH; column += 1)
        texels.set(
          sampleLinearGradient(stops, column / (MATERIAL_LUT_WIDTH - 1)),
          offset + column * 4,
        );
      return [rowV, 0, 1, 1];
    }
    const stops = value as MaterialCurveStop[];
    const low = Math.min(...stops.map((stop) => stop.value));
    const high = Math.max(...stops.map((stop) => stop.value));
    for (let column = 0; column < MATERIAL_LUT_WIDTH; column += 1) {
      const sampled = sampleMaterialCurve(stops, column / (MATERIAL_LUT_WIDTH - 1));
      texels.fill(
        high > low ? (sampled - low) / (high - low) : 0,
        offset + column * 4,
        offset + column * 4 + 4,
      );
    }
    return [rowV, low, high, 1];
  });
  return { rows, texels, parameters };
}
