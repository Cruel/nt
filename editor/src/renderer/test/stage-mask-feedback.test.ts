import { describe, expect, it } from 'vite-plus/test';
import { stageMaskFeedbackPath } from '@/components/hotspots/stage-mask-feedback';
import type { StageVisualRegion } from '@/components/hotspots/stage-visual-focus-session';

const bounds = { x: 20, y: 30, width: 100, height: 40 };
const region: StageVisualRegion = {
  id: 'mask',
  shape: 'bounds',
  maskMode: 'indexed',
  maskIndex: 7,
};
const raster = (width: number, height: number, pixels: number[][]) => ({
  width,
  height,
  data: new Uint8ClampedArray(pixels.flat()),
});

describe('Stage mask feedback coverage', () => {
  it('uses the red index, excludes transparent pixels, and merges identical adjacent runs', () => {
    const source = raster(3, 2, [
      [7, 0, 0, 255],
      [7, 0, 0, 0],
      [8, 0, 0, 255],
      [7, 0, 0, 255],
      [8, 0, 0, 255],
      [0, 7, 0, 255],
    ]);
    expect(stageMaskFeedbackPath(region, source, bounds)).toBe(
      'M0,0L33.33333333333333,0L33.33333333333333,40L0,40Z',
    );
    expect(stageMaskFeedbackPath({ ...region, maskIndex: 99 }, source, bounds)).toBe('');
  });

  it('matches alpha-or-luminance selection and the native alpha threshold rules', () => {
    const source = raster(2, 1, [
      [255, 255, 255, 255],
      [0, 0, 0, 255],
    ]);
    expect(
      stageMaskFeedbackPath(
        { ...region, maskMode: 'alpha-or-luminance', alphaThreshold: 0 },
        source,
        bounds,
      ),
    ).toBe('M0,0L50,0L50,40L0,40Z');
    expect(
      stageMaskFeedbackPath({ ...region, maskMode: 'alpha', alphaThreshold: 0.5 }, source, bounds),
    ).toBe('M0,0L100,0L100,40L0,40Z');
    const transparent = raster(2, 1, [
      [255, 255, 255, 0],
      [0, 0, 0, 255],
    ]);
    expect(
      stageMaskFeedbackPath({ ...region, maskMode: 'alpha-or-luminance' }, transparent, bounds),
    ).toBe('M50,0L100,0L100,40L50,40Z');
  });

  it('clips covered texels against concave geometry without bridging disconnected pieces', () => {
    const concave: StageVisualRegion = {
      ...region,
      shape: 'polygon',
      polygon: [
        [0, 0],
        [1, 0],
        [1, 1],
        [0.75, 1],
        [0.75, 0.25],
        [0.25, 0.25],
        [0.25, 1],
        [0, 1],
      ],
    };
    const source = raster(1, 2, [
      [0, 0, 0, 255],
      [7, 0, 0, 255],
    ]);
    const path = stageMaskFeedbackPath(concave, source, bounds)!;
    expect(path).not.toBe('');
    for (const piece of path.split('Z').filter(Boolean)) {
      const xs = [...piece.matchAll(/[ML]([^,]+),/g)].map((match) => Number(match[1]));
      expect(xs.every((x) => x <= 25 + 1e-8) || xs.every((x) => x >= 75 - 1e-8)).toBe(true);
    }
  });

  it('maps local rectangle masks into the authored rectangle, not the full Visual', () => {
    const source = raster(1, 1, [[7, 0, 0, 255]]);
    expect(
      stageMaskFeedbackPath(
        { ...region, shape: 'rect', rect: { x: 30, y: 35, width: 40, height: 10 } },
        source,
        bounds,
      ),
    ).toBe('M10,5L50,5L50,15L10,15Z');
  });
});
