import { describe, expect, it } from 'vite-plus/test';
import {
  DEFAULT_CAMERA_PREVIEW,
  normalizeCameraPreview,
  isCameraPreviewPlacement,
} from '../../shared/camera-preview-preferences';

describe('camera preview preference boundary', () => {
  it('normalizes invalid preferences and discards retired legacy shortcut fields', () => {
    const normalized = normalizeCameraPreview({
      size: 99,
      edge: 'no',
      offset: -1,
      shortcut: 'w',
    });
    expect(normalized).toEqual({
      ...DEFAULT_CAMERA_PREVIEW,
      size: 50,
      offset: 0,
    });
    expect(normalized).not.toHaveProperty('shortcut');
  });

  it('accepts only bounded persistent settings, not geometry', () => {
    expect(isCameraPreviewPlacement({ size: 30, edge: 'bottom', offset: 0.4 })).toBe(true);
    for (const invalid of [
      { x: 0, y: 0, width: 0.3, height: 0.3 },
      { size: 51, edge: 'left', offset: 0.4 },
      { size: 30, edge: 'no', offset: 0.4 },
      { size: 30, edge: 'left', offset: NaN },
    ])
      expect(isCameraPreviewPlacement(invalid)).toBe(false);
  });
});
