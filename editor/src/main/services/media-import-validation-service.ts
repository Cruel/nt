import sharp from 'sharp';
import { spawn } from 'node:child_process';
import { resolveNovelTeaCliPath } from '../../shared/noveltea-cli-subprocess';
import { installedMediaTool, type MediaTool } from './media-preparation-service';

const PROBE_TIMEOUT_MS = 20_000;
interface Preview {
  width: number;
  height: number;
  thumbnail: string;
  endpointMs?: number;
}
const previews = new Map<string, Preview>();
export function rememberVideoPreview(hash: string, preview: Preview | void) {
  if (!preview) return;
  previews.set(hash, preview);
  if (previews.size > 256) previews.delete(previews.keys().next().value!);
}
export function videoPreviewFor(hash: string) {
  return previews.get(hash);
}
const MAX_DIAGNOSTIC_BYTES = 32 * 1024;

type ProbeOutput = { stdout: string; stderr: string };
export type MediaImportProbeRunner = (
  executable: string,
  args: readonly string[],
) => Promise<ProbeOutput>;

/** One bounded decode, not a full-file transcode. Never use the shell with authored paths. */
export const runMediaImportProbe: MediaImportProbeRunner = (executable, args) =>
  new Promise((resolve, reject) => {
    const child = spawn(executable, [...args], {
      stdio: ['ignore', 'pipe', 'pipe'],
      windowsHide: true,
    });
    let stdout = '';
    let stderr = '';
    let failure: Error | null = null;
    const fail = (error: Error) => {
      failure ??= error;
      child.kill();
    };
    const timer = setTimeout(() => {
      fail(new Error('Media import validation timed out.'));
    }, PROBE_TIMEOUT_MS);
    child.stdout.on('data', (chunk: Buffer) => {
      stdout += chunk.toString('latin1');
      if (stdout.length > 160 * 90 * 3)
        fail(new Error('Media import probe produced too much output.'));
    });
    child.stderr.on('data', (chunk: Buffer) => {
      stderr += chunk.toString('utf8');
      if (Buffer.byteLength(stderr) > MAX_DIAGNOSTIC_BYTES)
        fail(new Error('Media import probe produced too much diagnostic output.'));
    });
    child.on('error', (error) => {
      failure ??= error;
    });
    child.on('close', (code) => {
      clearTimeout(timer);
      if (failure) reject(failure);
      else if (code !== 0)
        reject(new Error(stderr.trim() || `FFmpeg exited with code ${String(code)}.`));
      else resolve({ stdout, stderr });
    });
  });

/**
 * Decode the first audio sample block / video frame using the same private FFmpeg tool
 * as media preparation. A raw frame or audio framehash proves that a decoder actually produced
 * media; successful container probing alone is insufficient.
 *
 * This is intentionally NOT exhaustive corruption detection or export transcoding.
 */
export async function validateImportedAudioVideo(
  absolutePath: string,
  kind: 'audio' | 'video',
  options: { tool?: MediaTool; run?: MediaImportProbeRunner } = {},
): Promise<Preview | void> {
  const tool = options.tool ?? installedMediaTool(resolveNovelTeaCliPath());
  const stream = kind === 'audio' ? 'a' : 'v';
  const args = [
    '-nostdin',
    '-hide_banner',
    '-loglevel',
    kind === 'video' ? 'info' : 'error',
    '-xerror',
    '-i',
    absolutePath,
    '-map',
    `0:${stream}:0`,
    `-frames:${stream}`,
    '1',
    ...(kind === 'video'
      ? [
          '-vf',
          'showinfo,scale=160:90:force_original_aspect_ratio=decrease,pad=160:90:(ow-iw)/2:(oh-ih)/2',
          '-pix_fmt',
          'rgb24',
          '-threads',
          '1',
          '-f',
          'rawvideo',
        ]
      : ['-f', 'framehash']),
    'pipe:1',
  ];
  let result: ProbeOutput;
  try {
    result = await (options.run ?? runMediaImportProbe)(tool.executable, args);
  } catch (error) {
    throw new Error(
      `Cannot import ${kind}: FFmpeg could not decode the first ${kind === 'audio' ? 'audio block' : 'video frame'} (${error instanceof Error ? error.message : String(error)}).`,
    );
  }
  if (kind === 'video') {
    const dims = /Parsed_showinfo_.*?\bs:(\d+)x(\d+)/u.exec(result.stderr);
    if (!dims || result.stdout.length !== 160 * 90 * 3)
      throw new Error('Cannot import video: FFmpeg produced no decoded video frames.');
    // showinfo sees the auto-rotated frame and its corresponding pixel aspect.
    const sar = /\bsar:(\d+)\/(\d+)/u.exec(dims[0]);
    const pixelAspect =
      sar && Number(sar[1]) && Number(sar[2]) ? Number(sar[1]) / Number(sar[2]) : 1;
    const duration = /Duration:\s*(\d+):(\d+):([\d.]+)/u.exec(result.stderr);
    const thumbnail = await sharp(Buffer.from(result.stdout, 'latin1'), {
      raw: { width: 160, height: 90, channels: 3 },
    })
      .jpeg({ quality: 75 })
      .toBuffer();
    return {
      width: Math.max(1, Math.round(Number(dims[1]) * pixelAspect)),
      height: Number(dims[2]),
      thumbnail: 'data:image/jpeg;base64,' + thumbnail.toString('base64'),
      ...(duration
        ? {
            endpointMs: Math.round(
              (Number(duration[1]) * 3600 + Number(duration[2]) * 60 + Number(duration[3])) * 1000,
            ),
          }
        : {}),
    };
  }
  if (!/^\s*0\s*,/mu.test(result.stdout))
    throw new Error(
      `Cannot import ${kind}: FFmpeg produced no decoded ${kind === 'audio' ? 'audio samples' : 'video frames'}.`,
    );
}
