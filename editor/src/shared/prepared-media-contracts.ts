import type { z } from 'zod';
import type { videoFrameSamplingSchema } from './project-schema/authoring-animations';

export type VideoFrameSampling = z.infer<typeof videoFrameSamplingSchema>;

export interface VideoSourceTimingRequest {
  assetId: string;
  sourcePath: string;
  sourceRange?: { startMs: number; endMs: number };
}

export interface VideoSourceTimingResult {
  sampleTimesMs: number[];
  endpointMs: number;
}

export interface OpaqueVideoPreparationRequest {
  animationId: string;
  motionId: string;
  assetId: string;
  sourcePath: string;
  canvas: { width: number; height: number };
  sourceRange?: { startMs: number; endMs: number };
  frameSampling?: VideoFrameSampling;
}

export interface OpaqueVideoPreparationResult {
  contentHash: string;
  hadAudio: boolean;
  reducedColorPrecision: boolean;
  browserVideo: {
    sourcePath: string;
    projectRelativePath: string;
    contentHash: string;
    byteSize: number;
    width: number;
    height: number;
  };
  frameDurationsMs: number[];
  alphaWebp?: {
    sourcePath: string;
    projectRelativePath: string;
    contentHash: string;
    byteSize: number;
    width: number;
    height: number;
  };
}

import type { MediaFailureKind, VideoPreparationPhase } from './background-processing';

export interface VideoPreparationStatus {
  state: 'idle' | 'queued' | 'preparing' | 'ready' | 'cancelled' | 'failed';
  phase?: VideoPreparationPhase;
  progress?: number | null;
  elapsedMs?: number;
  failureKind?: MediaFailureKind;
  message?: string;
  thumbnail?: string;
  width?: number;
  height?: number;
  endpointMs?: number;
  consumerCount?: number;
}
