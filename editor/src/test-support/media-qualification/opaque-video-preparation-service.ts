import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { rmSync } from 'node:fs';
import { mkdir, readFile, realpath, stat, unlink, writeFile } from 'node:fs/promises';
import { isAbsolute, join, relative, resolve } from 'node:path';
import pin from '../../shared/media-tool-pin.json';
import {
  NATIVE_VIDEO_MAX_DIMENSION,
  NATIVE_VIDEO_MAX_SOURCE_BYTES,
} from '../../shared/native-video-playback-limits';
import {
  type OpaqueVideoPreparationRequest,
  type OpaqueVideoPreparationResult,
  type VideoFrameSampling,
} from '../../shared/prepared-media-contracts';
import {
  installedMediaTool,
  runMediaPreparation,
  type MediaTool,
  type MediaToolRunner,
} from '../../main/services/media-preparation-service';

import {
  frameDurations,
  readContainedVideoSource,
  readSampleTimes,
  sourceTimeline,
  seconds,
} from '../../main/services/video-source-timing-service';
export {
  frameDurations,
  readContainedVideoSource,
  readSampleTimes,
  sourceTimeline,
  probeOpaqueVideoTimeline,
} from '../../main/services/video-source-timing-service';

// showinfo output grows with source frame count. Keep the enlarged capture
// in the Node-only video service; ScriptC cannot lower spawnSync.maxBuffer.
export const runVideoMediaToolProcess: MediaToolRunner = (executable, args) => {
  const result = spawnSync(executable, [...args], {
    encoding: 'utf8',
    stdio: 'pipe',
    maxBuffer: 64 * 1024 * 1024,
    windowsHide: true,
  });
  if (result.error)
    throw new Error(`Cannot execute media tool '${executable}': ${result.error.message}`);
  if (result.status !== 0)
    throw new Error(
      `Media tool '${executable}' failed (${String(result.status)}): ${result.stderr || result.stdout || 'no diagnostics'}`,
    );
  return { stdout: result.stdout ?? '', stderr: result.stderr ?? '' };
};

function encodedFrameCount(progress: string): number {
  const reports = [...progress.matchAll(/^frame=(\d+)\r?$/gmu)];
  if (!/^progress=end\r?$/mu.test(progress) || reports.length === 0)
    throw new Error('Video preparation did not report a completed frame count.');
  const count = Number(reports.at(-1)![1]);
  if (!Number.isSafeInteger(count) || count <= 0 || count > 65_536)
    throw new Error('Video preparation produced an invalid number of frames.');
  return count;
}

function retainFilter(sourceFrames: number, percent: number): string | null {
  const kept = Math.min(sourceFrames, Math.max(1, Math.round((sourceFrames * percent) / 100)));
  if (kept >= sourceFrames) return null;
  // A one-sample representation holds the first sample until the original endpoint.
  // Insisting on both boundary frames would violate the requested retention percentage.
  if (kept === 1) return "select='eq(n\\,0)'";
  // Quantile mapping samples from the source presentation order and always retains
  // both endpoints. select does not reset PTS, so dropped frames do not speed playback.
  const last = sourceFrames - 1;
  const intervals = kept - 1;
  return `select='eq(n\\,0)+eq(n\\,${last})+gt(floor(n*${intervals}/${last})\\,floor((n-1)*${intervals}/${last}))'`;
}

export function samplingFilter(mode: VideoFrameSampling, sourceFrames: number): string | null {
  if (mode.mode === 'source') return null;
  if (mode.mode === 'retain-percent') return retainFilter(sourceFrames, mode.percent);
  return `fps=fps=${mode.fps.numerator}/${mode.fps.denominator}:round=near`;
}

function sourceColorConversion(log: string): { filters: string[]; reducedPrecision: boolean } {
  // Frame tags take precedence, but several decoders expose color metadata
  // only on the video stream. Fall back to the input stream's matrix/primaries/
  // transfer triplet rather than treating tagged HDR frames as ordinary SDR.
  const metadata = /color_space:(\S+)\s+color_primaries:(\S+)\s+color_trc:(\S+)/u.exec(log);
  const videoHeader = log.split(/\r?\n/u).find((line) => /Stream #\d+:\d+.*: Video:/u.test(line));
  const streamMetadata = /\b(?:tv|pc),\s*([^/,\s]+)\/([^/,\s]+)\/([^,\s)]+)/u.exec(
    videoHeader ?? '',
  );
  const colorTag = (index: number) => {
    const value = metadata?.[index];
    return value && value !== 'unknown' && value !== 'unspecified'
      ? value
      : streamMetadata?.[index];
  };
  const matrix = colorTag(1);
  const primaries = colorTag(2);
  const transfer = colorTag(3);
  const fmt = /\bfmt:(\S+)/u.exec(log)?.[1] ?? '';
  const hdr = transfer === 'smpte2084' || transfer === 'arib-std-b67';
  const reducedPrecision =
    hdr ||
    /(?:p0?1[026]|p1[026]|p0?9|p0?1[24]|10le|12le|16le)/iu.test(fmt) ||
    /(?:smpte2084|arib-std-b67|p010le|p016le|yuv\w*p1[02-6]le)/iu.test(log);
  // Tone mapping must operate in linear-light float RGB before conversion to
  // display-referred BT.709. Refuse incomplete HDR tags rather than silently
  // interpreting BT.2020/PQ/HLG pixels as ordinary SDR.
  if (hdr) {
    if (matrix !== 'bt2020nc' || primaries !== 'bt2020')
      throw new Error(
        'HDR video requires BT.2020 primaries and a BT.2020 non-constant-luminance matrix.',
      );
    return {
      filters: [
        'zscale=t=linear:m=gbr:npl=100',
        'format=gbrpf32le',
        'tonemap=tonemap=hable:desat=0',
        'zscale=p=bt709:t=bt709:m=bt709:r=tv',
        'format=yuv420p',
      ],
      reducedPrecision: true,
    };
  }
  // Standard-definition matrix/gamut changes require both chroma-matrix and
  // primaries/transfer conversion, not just an out_color_matrix scaler flag.
  const input =
    !hdr && matrix === 'smpte170m'
      ? 'smpte170m'
      : !hdr && matrix === 'bt470bg'
        ? 'bt470bg'
        : !hdr && matrix === 'smpte240m'
          ? 'smpte240m'
          : !hdr && matrix === 'bt2020nc' && transfer === 'bt2020-10'
            ? 'bt2020'
            : null;
  return {
    filters: input ? [`colorspace=iall=${input}:all=bt709:format=yuv420p:dither=fsb`] : [],
    reducedPrecision,
  };
}

const pendingVideoPreparations = new Map<string, Promise<OpaqueVideoPreparationResult>>();

/** Independent VP9 media qualification fixture; not a production preparation owner. */
export async function prepareOpaqueVideoMotion(
  projectRoot: string,
  request: OpaqueVideoPreparationRequest,
  tool: MediaTool = installedMediaTool(),
  run: MediaToolRunner = runVideoMediaToolProcess,
  admittedSourceBytes?: Uint8Array,
): Promise<OpaqueVideoPreparationResult> {
  if (
    request.canvas.width > NATIVE_VIDEO_MAX_DIMENSION ||
    request.canvas.height > NATIVE_VIDEO_MAX_DIMENSION
  )
    throw new Error(
      `Native video canvas cannot exceed ${NATIVE_VIDEO_MAX_DIMENSION} pixels per axis.`,
    );
  const sourceBytes =
    admittedSourceBytes ?? (await readContainedVideoSource(projectRoot, request.sourcePath));
  const sampling = request.frameSampling ?? { mode: 'source' };
  const key = createHash('sha256')
    .update(sourceBytes)
    .update('\0')
    .update(
      JSON.stringify({
        canvas: request.canvas,
        sourceRange: request.sourceRange ?? null,
        sampling,
        representationVersion: 5,
        toolRelease: pin.release,
      }),
    )
    .digest('hex');
  const jobKey = `${resolve(projectRoot)}\0${key}`;
  const pending = pendingVideoPreparations.get(jobKey);
  if (pending) return pending;
  const job = (async () => {
    const parent = join(projectRoot, '.noveltea', 'build', 'prepared-media');
    await mkdir(parent, { recursive: true });
    const parentRelative = relative(await realpath(projectRoot), await realpath(parent));
    if (parentRelative.startsWith('..') || isAbsolute(parentRelative))
      throw new Error('Prepared video output must be contained in the Project.');
    const directory = join(parent, key);
    const videoPath = join(directory, 'opaque.webm');
    rmSync(directory, { recursive: true, force: true });
    await mkdir(directory, { recursive: true });
    const source = join(directory, 'source.snapshot');
    await writeFile(source, sourceBytes);
    try {
      const probe = runMediaPreparation(
        tool,
        [
          '-i',
          source,
          '-map',
          '0:v:0',
          '-an',
          '-sn',
          '-dn',
          '-vf',
          'setpts=PTS-STARTPTS,showinfo',
          '-fps_mode',
          'passthrough',
          '-f',
          'null',
          '-',
        ],
        run,
      );
      const timeline = sourceTimeline(request, readSampleTimes(probe.stderr), probe.stderr);
      const sourceSamples = timeline.samples;
      const endpointMs = timeline.endpointMs;
      const filter = samplingFilter(sampling, sourceSamples.length);
      const color = sourceColorConversion(probe.stderr);
      const { width, height } = request.canvas;
      const filters = [
        timeline.filter,
        ...(filter ? [filter] : []),
        // FFmpeg fps can repeat its last selected frame until the original
        // stream EOF, which may outlive a clipped source range. Enforce the
        // authored motion endpoint after CFR mapping, without altering VFR
        // Source/Retain sample timestamps or their terminal hold.
        ...(sampling.mode === 'target-fps' ? [`trim=end=${seconds(endpointMs)}`] : []),
        ...color.filters,
        `scale=${width}:${height}:force_original_aspect_ratio=decrease:out_color_matrix=bt709`,
        `pad=${width}:${height}:(ow-iw)/2:(oh-ih)/2:color=black`,
        'format=yuv420p',
        'showinfo',
      ];
      const result = runMediaPreparation(
        tool,
        [
          '-y',
          '-i',
          source,
          '-map',
          '0:v:0',
          '-an',
          '-sn',
          '-dn',
          '-vf',
          filters.join(','),
          '-map_metadata',
          '-1',
          '-c:v',
          'libvpx-vp9',
          '-pix_fmt',
          'yuv420p',
          '-color_primaries',
          'bt709',
          '-color_trc',
          'bt709',
          '-colorspace',
          'bt709',
          '-color_range',
          'tv',
          '-lossless',
          '1',
          '-threads',
          '1',
          '-row-mt',
          '0',
          '-lag-in-frames',
          '0',
          '-auto-alt-ref',
          '0',
          '-g',
          '30',
          '-fps_mode',
          'vfr',
          '-enc_time_base',
          'filter',
          '-flags:v',
          '+bitexact',
          '-fflags',
          '+bitexact',
          '-progress',
          'pipe:1',
          videoPath,
        ],
        run,
      );
      if ((await stat(videoPath)).size > NATIVE_VIDEO_MAX_SOURCE_BYTES)
        throw new Error('Prepared video exceeds the native decoder 128 MiB source limit.');
      // Filtering precedes encoder reordering and muxing. Verify the decoded packets
      // in the actual packaged WebM; encoder progress and filter PTS are not sufficient
      // evidence of what native libwebm and the browser will later present.
      const encodedCount = encodedFrameCount(result.stdout);
      const verified = runMediaPreparation(
        tool,
        [
          '-i',
          videoPath,
          '-map',
          '0:v:0',
          '-an',
          '-sn',
          '-dn',
          '-vf',
          'showinfo',
          '-fps_mode',
          'passthrough',
          '-f',
          'null',
          '-',
        ],
        run,
      );
      const samples = readSampleTimes(verified.stderr);
      if (samples.length !== encodedCount || samples[0]!.timeMs !== 0)
        throw new Error('Packaged video does not expose the encoded samples starting at PTS zero.');
      if (sampling.mode === 'source' && samples.length !== sourceSamples.length)
        throw new Error(
          `Source sampling lost samples: source ${sourceSamples.map((s) => s.timeMs).join(',')}, output ${samples.map((s) => s.timeMs).join(',')} (endpoint ${endpointMs}).`,
        );
      const durations = frameDurations(samples, endpointMs);
      const browserBytes = await readFile(videoPath);
      if (browserBytes.length === 0)
        throw new Error('Browser video preparation produced no media.');
      const sourceLog = probe.stderr;
      return {
        contentHash: key,
        browserVideo: {
          sourcePath: videoPath,
          projectRelativePath: `.noveltea/build/prepared-media/${key}/opaque.webm`,
          contentHash: createHash('sha256').update(browserBytes).digest('hex'),
          byteSize: browserBytes.length,
          width,
          height,
        },
        hadAudio: /Stream #\d+:\d+(?:\[[^\]]*\])?(?:\([^)]*\))?: Audio:/u.test(sourceLog),
        reducedColorPrecision: color.reducedPrecision,
        frameDurationsMs: durations,
      };
    } finally {
      await unlink(source);
    }
  })();
  pendingVideoPreparations.set(jobKey, job);
  try {
    return await job;
  } finally {
    pendingVideoPreparations.delete(jobKey);
  }
}
