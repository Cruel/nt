import { spawn } from 'node:child_process';
import { createHash } from 'node:crypto';
import { promises as fs } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import {
  invokeNovelTeaNativeOperation,
  resolveNovelTeaCliPath,
} from '../../shared/noveltea-cli-subprocess';
import {
  AUDIO_PCM_BUDGET_BYTES,
  estimateAudioPcmBytes,
  type AudioDecodeMetadata,
  type AudioWaveformInspection,
} from '../../shared/audio-waveform';
import {
  projectOriginalAssetBoundaryCode,
  projectOriginalAssetUrl,
  type ProjectOriginalAssetFailureCode,
} from '../../shared/project-original-asset';
import type { ActiveProjectSessionService } from './active-project-session-service';
import {
  resolveContainedOriginalAsset,
  type ResolvedOriginalAsset,
} from './project-original-asset-service';
import { installedMediaTool } from './media-preparation-service';
import { runMediaImportProbe } from './media-import-validation-service';
import { inspectMpegDecodeExtent } from './audio-metadata-inspection';

import {
  speechSidecarSchema,
  type SpeechSidecar,
} from '../../shared/project-schema/authoring-speech';

const unknownMetadata: AudioDecodeMetadata = { durationSeconds: null, channels: null };
const demuxers: Record<string, string> = {
  'audio/wav': 'wav',
  'audio/flac': 'flac',
  'audio/mpeg': 'mp3',
  'audio/ogg': 'ogg',
  'audio/mp4': 'mov',
  'audio/webm': 'matroska',
};

export function parseAudioProbeMetadata(stderr: string): AudioDecodeMetadata {
  const input = stderr.split('Stream mapping:')[0]!;
  if (/estimating duration|duration.*estimated/i.test(input)) return unknownMetadata;
  const duration = /Duration: (\d+):(\d+):(\d+(?:\.\d+)?)/.exec(input);
  const streams = input.match(/^\s*Stream #.*: Audio:.*$/gm);
  if (!duration || streams?.length !== 1) return unknownMetadata;
  const layout = /\b\d+ Hz, ([^,]+)/.exec(streams[0]!)?.[1]?.trim();
  const surround = /^(\d+)\.(\d+)(?:\.(\d+))?(?:\([^)]*\))?$/.exec(layout ?? '');
  const channels =
    layout === 'mono'
      ? 1
      : layout === 'stereo'
        ? 2
        : layout === 'quad'
          ? 4
          : /^(\d+) channels$/.test(layout ?? '')
            ? Number(layout!.split(' ')[0])
            : surround
              ? Number(surround[1]) + Number(surround[2]) + Number(surround[3] ?? 0)
              : null;
  // FFmpeg's container duration display is rounded to centiseconds; round upwards.
  const durationSeconds =
    Number(duration[1]) * 3600 + Number(duration[2]) * 60 + Number(duration[3]) + 0.01;
  return { durationSeconds, channels };
}

async function readVerifiedBytes(resolved: ResolvedOriginalAsset): Promise<Buffer | null> {
  const bytes = Buffer.alloc(resolved.size);
  let offset = 0;
  while (offset < bytes.length) {
    const result = await resolved.handle.read(bytes, offset, bytes.length - offset, offset);
    if (!result.bytesRead) return null;
    offset += result.bytesRead;
  }
  return `sha256:${createHash('sha256').update(bytes).digest('hex')}` === resolved.contentHash
    ? bytes
    : null;
}

async function probeAudio(bytes: Buffer, mimeType: string): Promise<AudioDecodeMetadata> {
  const demuxer = demuxers[mimeType];
  if (!demuxer) return unknownMetadata;
  if (mimeType === 'audio/mpeg') return inspectMpegDecodeExtent(bytes) ?? unknownMetadata;
  // FLAC STREAMINFO can explicitly omit its total sample count. Do not let a
  // demuxer's bitrate-based guess turn an unknown extent into decode admission.
  if (mimeType === 'audio/flac') {
    if (
      bytes.length < 42 ||
      bytes.toString('ascii', 0, 4) !== 'fLaC' ||
      (bytes[4]! & 0x7f) !== 0 ||
      bytes.readUIntBE(5, 3) !== 34
    )
      return unknownMetadata;
    const extent = bytes.readBigUInt64BE(18);
    const sampleCount = Number(extent & 0xfffffffffn);
    if (!sampleCount) return unknownMetadata;
    const sampleRate = Number(extent >> 44n);
    const channels = Number((extent >> 41n) & 7n) + 1;
    if (!sampleRate) return unknownMetadata;
    return { durationSeconds: sampleCount / sampleRate, channels };
  }
  const root = await fs.mkdtemp(path.join(tmpdir(), 'noveltea-waveform-'));
  try {
    const file = path.join(root, 'audio');
    await fs.writeFile(file, bytes, { mode: 0o600 });
    const tool = installedMediaTool(resolveNovelTeaCliPath());
    const { stderr } = await runMediaImportProbe(tool.executable, [
      '-nostdin',
      '-hide_banner',
      '-protocol_whitelist',
      'file,pipe',
      '-f',
      demuxer,
      '-i',
      file,
      '-map',
      '0:a:0',
      '-t',
      '0',
      '-f',
      'null',
      '-',
    ]);
    return parseAudioProbeMetadata(stderr);
  } catch {
    return unknownMetadata;
  } finally {
    await fs.rm(root, { recursive: true, force: true });
  }
}

// Container duration is only an admission hint. A decoder can ignore an
// understated duration (e.g. FLAC STREAMINFO) and allocate beyond that hint.
// Stream the actual PCM through a hard byte ceiling, then hand Web Audio a
// canonical, exact-length PCM WAV at its own sample rate, not the untrusted
// encoded container. No partial or truncated waveform is ever admitted.
async function prepareBoundedWaveform(
  bytes: Buffer,
  mimeType: string,
  sampleRate: number,
  channels: number,
  maxBytes: number,
): Promise<Buffer | null> {
  const demuxer = demuxers[mimeType];
  if (!demuxer || !Number.isInteger(sampleRate) || channels > 32) return null;
  const root = await fs.mkdtemp(path.join(tmpdir(), 'noveltea-waveform-pcm-'));
  try {
    const file = path.join(root, 'audio');
    await fs.writeFile(file, bytes, { mode: 0o600 });
    const tool = installedMediaTool(resolveNovelTeaCliPath());
    return await new Promise<Buffer | null>((resolve) => {
      const child = spawn(
        tool.executable,
        [
          '-nostdin',
          '-hide_banner',
          '-loglevel',
          'error',
          '-xerror',
          '-protocol_whitelist',
          'file,pipe',
          '-f',
          demuxer,
          '-i',
          file,
          '-map',
          '0:a:0',
          '-vn',
          '-sn',
          '-dn',
          '-ar',
          String(sampleRate),
          '-ac',
          String(channels),
          '-c:a',
          'pcm_f32le',
          '-f',
          'f32le',
          'pipe:1',
        ],
        { stdio: ['ignore', 'pipe', 'ignore'], windowsHide: true },
      );
      const chunks: Buffer[] = [];
      let size = 0;
      let failed = false;
      const fail = () => {
        failed = true;
        chunks.length = 0;
        child.kill('SIGKILL');
      };
      const timer = setTimeout(fail, 20_000);
      child.stdout.on('data', (chunk: Buffer) => {
        if (failed) return;
        if (chunk.length > maxBytes - size) {
          fail();
          return;
        }
        chunks.push(chunk);
        size += chunk.length;
      });
      child.on('error', fail);
      child.on('close', (code) => {
        clearTimeout(timer);
        if (failed || code !== 0 || size === 0 || size % (channels * 4) !== 0) {
          resolve(null);
          return;
        }
        const header = Buffer.alloc(44);
        header.write('RIFF', 0);
        header.writeUInt32LE(size + 36, 4);
        header.write('WAVEfmt ', 8);
        header.writeUInt32LE(16, 16);
        header.writeUInt16LE(3, 20); // IEEE Float32 PCM.
        header.writeUInt16LE(channels, 22);
        header.writeUInt32LE(sampleRate, 24);
        header.writeUInt32LE(sampleRate * channels * 4, 28);
        header.writeUInt16LE(channels * 4, 32);
        header.writeUInt16LE(32, 34);
        header.write('data', 36);
        header.writeUInt32LE(size, 40);
        resolve(Buffer.concat([header, ...chunks], size + header.length));
      });
    });
  } catch {
    return null;
  } finally {
    await fs.rm(root, { recursive: true, force: true });
  }
}

function failure(code: ProjectOriginalAssetFailureCode): AudioWaveformInspection {
  return { ok: false, code, boundaryCode: projectOriginalAssetBoundaryCode(code) };
}

// Cache metadata only; every byte delivery reopens and verifies the authorized revision.
const metadataCache = new Map<string, AudioDecodeMetadata & { recordingFingerprint?: string }>();
let preparingWaveform = false;

function metadataKey(resolved: ResolvedOriginalAsset): string {
  return `${resolved.mimeType}:${resolved.contentHash}`;
}

export async function inspectProjectAudioWaveform(
  sessions: ActiveProjectSessionService,
  sessionId: string,
  assetId: string,
): Promise<AudioWaveformInspection> {
  const resolved = await resolveContainedOriginalAsset(sessions, sessionId, assetId, {
    requireKind: 'audio',
    allowDerivedMetadata: true,
  });
  if (typeof resolved === 'string') return failure(resolved);
  try {
    const key = metadataKey(resolved);
    let metadata = metadataCache.get(key);
    if (!metadata) {
      const bytes = await readVerifiedBytes(resolved);
      if (!bytes) return failure('revision-mismatch');
      metadata = {
        ...(await probeAudio(bytes, resolved.mimeType)),
        recordingFingerprint: sessions.recordingFingerprint(bytes),
      };
      metadataCache.set(key, metadata);
      if (metadataCache.size > 64) metadataCache.delete(metadataCache.keys().next().value!);
    }
    if (!sessions.isCurrent(sessionId)) return failure('stale-or-unknown');
    return {
      ok: true,
      url: projectOriginalAssetUrl(sessionId, assetId),
      contentHash: resolved.contentHash as `sha256:${string}`,
      byteSize: resolved.size,
      ...metadata,
    };
  } finally {
    await resolved.handle.close().catch(() => undefined);
  }
}

export async function readProjectAudioWaveformBytes(
  sessions: ActiveProjectSessionService,
  sessionId: string,
  assetId: string,
  contentHash: string,
  sampleRate: number,
): Promise<Uint8Array | null> {
  const resolved = await resolveContainedOriginalAsset(sessions, sessionId, assetId, {
    requireKind: 'audio',
    allowDerivedMetadata: true,
  });
  if (typeof resolved === 'string') return null;
  try {
    if (resolved.contentHash !== contentHash) return null;
    const metadata = metadataCache.get(metadataKey(resolved));
    const estimated = metadata && estimateAudioPcmBytes(metadata, sampleRate);
    if (
      !estimated ||
      estimated > AUDIO_PCM_BUDGET_BYTES ||
      !metadata?.channels ||
      preparingWaveform
    )
      return null;
    preparingWaveform = true;
    try {
      const bytes = await readVerifiedBytes(resolved);
      if (!bytes || !sessions.isCurrent(sessionId)) return null;
      const waveform = await prepareBoundedWaveform(
        bytes,
        resolved.mimeType,
        sampleRate,
        metadata.channels,
        estimated,
      );
      return waveform && sessions.isCurrent(sessionId) ? new Uint8Array(waveform) : null;
    } finally {
      preparingWaveform = false;
    }
  } finally {
    await resolved.handle.close().catch(() => undefined);
  }
}

let generatingVisemes = false;

export async function generateProjectAudioVisemes(
  sessions: ActiveProjectSessionService,
  sessionId: string,
  assetId: string,
  contentHash: string,
  workingSidecar: SpeechSidecar | null,
): Promise<SpeechSidecar | null> {
  if (generatingVisemes) return null;
  generatingVisemes = true;
  try {
    const resolved = await resolveContainedOriginalAsset(sessions, sessionId, assetId, {
      requireKind: 'audio',
      allowDerivedMetadata: true,
    });
    if (typeof resolved === 'string') return null;
    let bytes: Buffer | null;
    try {
      if (resolved.contentHash !== contentHash) return null;
      bytes = await readVerifiedBytes(resolved);
    } finally {
      await resolved.handle.close().catch(() => undefined);
    }
    if (!bytes || !sessions.isCurrent(sessionId)) return null;
    const format = demuxers[resolved.mimeType];
    if (!format) return null;
    const root = await fs.mkdtemp(path.join(tmpdir(), 'noveltea-visemes-'));
    try {
      const recordingPath = path.join(root, 'recording');
      await fs.writeFile(recordingPath, bytes, { mode: 0o600 });
      const result = speechSidecarSchema.parse(
        await invokeNovelTeaNativeOperation('generate-editor-visemes', {
          recordingPath,
          format,
          workingSidecar,
        }),
      );
      return sessions.isCurrent(sessionId) ? result : null;
    } finally {
      await fs.rm(root, { recursive: true, force: true });
    }
  } finally {
    generatingVisemes = false;
  }
}
