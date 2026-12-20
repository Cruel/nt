import { z } from 'zod';
import {
  backgroundProcessingPreferencesSchema,
  normalizeBackgroundProcessingPreferences,
} from './background-processing';
import { normalizeCameraPreview } from './camera-preview-preferences';
import { normalizeEditorHotkeyOverrides } from './editor-hotkeys';
import { normalizeWorldViewportStyle } from './preview-protocol';
import { normalizeVideoCachePreferences } from './video-cache-preferences';
import {
  comfyUiSharedUserConfigSchema,
  defaultComfyUiSharedUserConfig,
  type ComfyUiSharedUserConfig,
} from './comfyui';
import {
  defaultUserExportConfig,
  userExportConfigSchema,
  type UserExportConfig,
} from './project-schema/platform-export-contracts';

export const NOVELTEA_USER_CONFIG_FORMAT = 'noveltea.user-config' as const;
export const NOVELTEA_USER_CONFIG_FORMAT_VERSION = 1 as const;

export const novelTeaUserPreferencesSchema = z
  .record(z.string(), z.unknown())
  .refine(
    (value) =>
      !('videoCache' in value) ||
      z
        .object({
          workingHeight: z.literal([480, 720, 1080, 1440, 2160]),
          maxBytes: z.number().int().nonnegative(),
        })
        .strict()
        .safeParse(value.videoCache).success,
    { message: 'Invalid video preferences.' },
  )
  .refine(
    (value) =>
      !('backgroundProcessing' in value) ||
      backgroundProcessingPreferencesSchema.safeParse(value.backgroundProcessing).success,
    { message: 'Invalid background processing preferences.' },
  )
  .transform((value) => {
    const next = { ...value };
    if ('worldViewportStyle' in next || 'canvasViewportStyle' in next) {
      next.worldViewportStyle = normalizeWorldViewportStyle(next.worldViewportStyle);
      next.canvasViewportStyle = normalizeWorldViewportStyle(
        next.canvasViewportStyle ?? next.worldViewportStyle,
      );
    }
    if ('cameraPreview' in next) {
      next.cameraPreview = normalizeCameraPreview(next.cameraPreview);
    }
    if ('hotkeys' in next) {
      next.hotkeys = normalizeEditorHotkeyOverrides(next.hotkeys);
    }
    if ('videoCache' in next) {
      next.videoCache = normalizeVideoCachePreferences(next.videoCache);
    }
    if ('backgroundProcessing' in next) {
      next.backgroundProcessing = normalizeBackgroundProcessingPreferences(
        next.backgroundProcessing,
      );
    }
    return next;
  });
const defaultComfyUiSection = () =>
  comfyUiSharedUserConfigSchema.parse(defaultComfyUiSharedUserConfig());

export const novelTeaUserConfigSchema = z
  .object({
    format: z.literal(NOVELTEA_USER_CONFIG_FORMAT),
    formatVersion: z.literal(NOVELTEA_USER_CONFIG_FORMAT_VERSION),
    preferences: novelTeaUserPreferencesSchema.default({}),
    comfyui: comfyUiSharedUserConfigSchema.default(defaultComfyUiSection),
    export: userExportConfigSchema.default(defaultUserExportConfig),
  })
  .strict();

export type NovelTeaUserPreferences = z.infer<typeof novelTeaUserPreferencesSchema>;
export interface NovelTeaUserConfig {
  format: typeof NOVELTEA_USER_CONFIG_FORMAT;
  formatVersion: typeof NOVELTEA_USER_CONFIG_FORMAT_VERSION;
  preferences: NovelTeaUserPreferences;
  comfyui: ComfyUiSharedUserConfig;
  export: UserExportConfig;
}

export function defaultNovelTeaUserConfig(): NovelTeaUserConfig {
  return {
    format: NOVELTEA_USER_CONFIG_FORMAT,
    formatVersion: NOVELTEA_USER_CONFIG_FORMAT_VERSION,
    preferences: {},
    comfyui: defaultComfyUiSharedUserConfig(),
    export: defaultUserExportConfig(),
  };
}
