export type CameraPreviewEdge = 'top' | 'bottom' | 'left' | 'right';
export type CameraPreviewSpace = 'canvas-2d' | 'world-3d';
export function cameraPreviewVisibilityKey(
  space?: CameraPreviewSpace,
): 'canvasEnabled' | 'worldEnabled' {
  return space === 'canvas-2d' ? 'canvasEnabled' : 'worldEnabled';
}
export interface CameraPreviewPreferences {
  canvasEnabled: boolean;
  worldEnabled: boolean;
  size: number;
  edge: CameraPreviewEdge;
  offset: number;
  shortcut: string;
}
export const CAMERA_PREVIEW_KEYS = [
  'p',
  'c',
  'h',
  'i',
  'j',
  'k',
  'l',
  'm',
  'n',
  'o',
  'u',
  'x',
  'z',
  'b',
  'g',
] as const;
export const CAMERA_PREVIEW_SIZE_RANGE = { min: 15, max: 50 } as const;
export const DEFAULT_CAMERA_PREVIEW: CameraPreviewPreferences = {
  canvasEnabled: false,
  worldEnabled: false,
  size: 30,
  edge: 'bottom',
  offset: 1,
  shortcut: 'p',
};
export function normalizeCameraPreview(value: unknown): CameraPreviewPreferences {
  const v = (
    value && typeof value === 'object' ? value : {}
  ) as Partial<CameraPreviewPreferences> & { enabled?: unknown };
  return {
    // Preserve the previous shared visibility on first load of older preferences.
    canvasEnabled: typeof v.canvasEnabled === 'boolean' ? v.canvasEnabled : v.enabled === true,
    worldEnabled: typeof v.worldEnabled === 'boolean' ? v.worldEnabled : v.enabled === true,
    size:
      typeof v.size === 'number' && Number.isFinite(v.size)
        ? Math.max(CAMERA_PREVIEW_SIZE_RANGE.min, Math.min(CAMERA_PREVIEW_SIZE_RANGE.max, v.size))
        : 30,
    edge: v.edge && ['top', 'bottom', 'left', 'right'].includes(v.edge) ? v.edge : 'bottom',
    offset:
      typeof v.offset === 'number' && Number.isFinite(v.offset)
        ? Math.max(0, Math.min(1, v.offset))
        : 1,
    shortcut: CAMERA_PREVIEW_KEYS.some((key) => key === v.shortcut) ? v.shortcut! : 'p',
  };
}

export type CameraPreviewPlacement = Pick<CameraPreviewPreferences, 'size' | 'edge' | 'offset'>;
export function isCameraPreviewPlacement(value: unknown): value is CameraPreviewPlacement {
  if (!value || typeof value !== 'object') return false;
  const p = value as Partial<CameraPreviewPlacement>;
  return (
    typeof p.size === 'number' &&
    p.size >= CAMERA_PREVIEW_SIZE_RANGE.min &&
    p.size <= CAMERA_PREVIEW_SIZE_RANGE.max &&
    (p.edge === 'top' || p.edge === 'bottom' || p.edge === 'left' || p.edge === 'right') &&
    typeof p.offset === 'number' &&
    p.offset >= 0 &&
    p.offset <= 1
  );
}
