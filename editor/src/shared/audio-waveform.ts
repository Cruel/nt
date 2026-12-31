import type { ProjectOriginalAssetUrlResponse } from './project-original-asset';

export const AUDIO_PCM_BUDGET_BYTES = 128 * 1024 * 1024;
export const AUDIO_PEAK_BUCKETS = 512;
export const AUDIO_PEAK_CACHE_LIMIT = 64;

export interface AudioDecodeMetadata {
  durationSeconds: number | null;
  channels: number | null;
}

export type AudioWaveformInspection =
  | (Extract<ProjectOriginalAssetUrlResponse, { ok: true }> &
      AudioDecodeMetadata & {
        recordingFingerprint?: string;
      })
  | Extract<ProjectOriginalAssetUrlResponse, { ok: false }>;

export function estimateAudioPcmBytes(
  metadata: AudioDecodeMetadata,
  sampleRate: number,
): number | null {
  const { durationSeconds, channels } = metadata;
  if (
    durationSeconds === null ||
    !Number.isFinite(durationSeconds) ||
    durationSeconds <= 0 ||
    channels === null ||
    !Number.isSafeInteger(channels) ||
    channels <= 0 ||
    !Number.isFinite(sampleRate) ||
    sampleRate <= 0
  )
    return null;
  // Round whole PCM frames up before multiplying by the channel count.
  const bytes = Math.ceil(durationSeconds * sampleRate) * channels * 4;
  return Number.isSafeInteger(bytes) ? bytes : null;
}

export function audioLoopPreviewOffset(endMs: number): number {
  return Math.max(0, endMs - 3000) / 1000;
}
