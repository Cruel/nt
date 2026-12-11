import { describe, expect, it } from 'vite-plus/test';
import {
  DEFAULT_CAMERA_PREVIEW,
  normalizeCameraPreview,
  isCameraPreviewPlacement,
} from '../../shared/camera-preview-preferences';

describe('camera preview preference boundary', () => {
  it('normalizes invalid or conflicting preferences', () => {
    expect(normalizeCameraPreview({ size: 99, edge: 'no', offset: -1, shortcut: 'w' })).toEqual({
      ...DEFAULT_CAMERA_PREVIEW,
      size: 50,
      offset: 0,
    });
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
