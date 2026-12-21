import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import sharp from 'sharp';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { ActiveProjectSessionService } from '../../main/services/active-project-session-service';
import { admitNativeTestProject } from './native-admitted-project-fixture';
import {
  createProjectOriginalAssetProtocolHandler,
  projectPreparedVideoUrl,
  resolveContainedOriginalAsset,
  resolveProjectOriginalAssetUrl,
  readProjectMaskRaster,
} from '../../main/services/project-original-asset-service';
import { PROJECT_ORIGINAL_ASSET_MAX_BYTES } from '../../shared/project-original-asset';
import {
  inspectProjectAudioWaveform,
  parseAudioProbeMetadata,
  readProjectAudioWaveformBytes,
} from '../../main/services/project-audio-waveform-service';
import { AUDIO_PCM_BUDGET_BYTES, estimateAudioPcmBytes } from '../../shared/audio-waveform';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { installedMediaTool } from '../../main/services/media-preparation-service';
import { resolveNovelTeaCliPath } from '../../shared/noveltea-cli-subprocess';

const ffmpeg = (() => {
  try {
    const executable = installedMediaTool(resolveNovelTeaCliPath()).executable;
    return fs.existsSync(executable) ? executable : null;
  } catch {
    return null;
  }
})();

const roots: string[] = [];

function digest(bytes: Buffer) {
  return `sha256:${createHash('sha256').update(bytes).digest('hex')}`;
}

function zeroDigest(byteCount: number) {
  const hash = createHash('sha256');
  const chunk = Buffer.alloc(1024 * 1024);
  let remaining = byteCount;
  while (remaining > 0) {
    const size = Math.min(remaining, chunk.byteLength);
    hash.update(size === chunk.byteLength ? chunk : chunk.subarray(0, size));
    remaining -= size;
  }
  return `sha256:${hash.digest('hex')}`;
}

function tempProject(name = 'project') {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), `noveltea-original-${name}-`));
  roots.push(root);
  const projectFilePath = path.join(root, 'project.yaml');
  fs.writeFileSync(projectFilePath, '{}');
  fs.mkdirSync(path.join(root, 'assets', 'images'), { recursive: true });
  return { root, projectFilePath };
}

function projectWithAsset(
  assetId: string,
  sourcePath: string,
  bytes: Buffer,
  overrides: Record<string, unknown> = {},
) {
  const project = createAuthoringProject({ name: 'Original Asset' });
  project.assets[assetId] = {
    id: assetId,
    label: assetId,
    data: {
      kind: 'image',
      source: { type: 'project-file', path: sourcePath },
      aliases: [],
      byteSize: bytes.byteLength,
      contentHash: digest(bytes),
      imageMetadata: { width: 1, height: 1, hasAlpha: true, orientation: 1 },
      ...overrides,
    },
  };
  return project;
}

async function activate(projectFilePath: string, project: unknown) {
  const sessions = new ActiveProjectSessionService();
  const sessionId = await admitNativeTestProject(
    sessions,
    projectFilePath,
    project as ReturnType<typeof createAuthoringProject>,
  );
  return { sessions, sessionId };
}

afterEach(() => {
  for (const root of roots.splice(0)) fs.rmSync(root, { recursive: true, force: true });
});

function flacStreamInfo(samples: bigint) {
  const bytes = Buffer.alloc(42);
  bytes.write('fLaC');
  bytes[4] = 0x80;
  bytes.writeUIntBE(34, 5, 3);
  bytes.writeBigUInt64BE((48000n << 44n) | (1n << 41n) | (15n << 36n) | samples, 18);
  return bytes;
}

describe('authorized audio waveform inspection and byte delivery', () => {
  it('refuses unknown or excessive decoded extents even for tiny encoded sources', async () => {
    for (const samples of [0n, 48000n * 360n]) {
      const { root, projectFilePath } = tempProject('flac');
      const source = 'assets/images/audio.flac';
      const bytes = flacStreamInfo(samples);
      fs.writeFileSync(path.join(root, source), bytes);
      const { sessions, sessionId } = await activate(
        projectFilePath,
        projectWithAsset('audio', source, bytes, { kind: 'audio', imageMetadata: null }),
      );
      const inspection = await inspectProjectAudioWaveform(sessions, sessionId, 'audio');
      expect(inspection.ok).toBe(true);
      if (!inspection.ok) throw new Error('expected original Asset authority');
      expect(inspection.byteSize).toBe(42);
      const estimate = estimateAudioPcmBytes(inspection, 48000);
      if (samples === 0n) expect(estimate).toBeNull();
      else expect(estimate).toBeGreaterThan(AUDIO_PCM_BUDGET_BYTES);
      expect(
        await readProjectAudioWaveformBytes(
          sessions,
          sessionId,
          'audio',
          inspection.contentHash,
          48000,
        ),
      ).toBeNull();
    }
  });

  it.skipIf(!ffmpeg)(
    'delivers bounded PCM for a real MP3 only at the inspected revision',
    async () => {
      const { root, projectFilePath } = tempProject('mp3');
      const source = 'assets/images/audio.mp3';
      const bytes = fs.readFileSync(
        path.resolve('../tests/projects/feature-lab/assets/audio/notification.mp3'),
      );
      fs.writeFileSync(path.join(root, source), bytes);
      const { sessions, sessionId } = await activate(
        projectFilePath,
        projectWithAsset('audio', source, bytes, { kind: 'audio', imageMetadata: null }),
      );
      const inspection = await inspectProjectAudioWaveform(sessions, sessionId, 'audio');
      expect(inspection.ok).toBe(true);
      if (!inspection.ok) throw new Error('expected original Asset authority');
      expect(estimateAudioPcmBytes(inspection, 48000)).toBeGreaterThan(0);
      const waveform = Buffer.from(
        (await readProjectAudioWaveformBytes(
          sessions,
          sessionId,
          'audio',
          inspection.contentHash,
          48000,
        ))!,
      );
      expect(waveform.toString('ascii', 0, 4)).toBe('RIFF');
      expect(waveform.toString('ascii', 8, 16)).toBe('WAVEfmt ');
      expect(waveform.readUInt16LE(20)).toBe(3);
      expect(waveform.readUInt32LE(24)).toBe(48000);
      expect(waveform.readUInt32LE(40)).toBe(waveform.length - 44);
      expect(waveform.length - 44).toBeLessThanOrEqual(estimateAudioPcmBytes(inspection, 48000)!);
      expect(
        await readProjectAudioWaveformBytes(
          sessions,
          'stale',
          'audio',
          inspection.contentHash,
          48000,
        ),
      ).toBeNull();
      fs.writeFileSync(path.join(root, source), Buffer.concat([bytes, Buffer.from([0])]));
      expect(
        await readProjectAudioWaveformBytes(
          sessions,
          sessionId,
          'audio',
          inspection.contentHash,
          48000,
        ),
      ).toBeNull();
    },
  );

  it.skipIf(!ffmpeg)(
    'refuses understated FLAC before sending any waveform bytes, but admits a valid FLAC',
    async () => {
      for (const seconds of [1, 360]) {
        const { root, projectFilePath } = tempProject('flac-real');
        const wavPath = path.join(root, 'silence.wav');
        const dataSize = seconds * 48000 * 2 * 2;
        const header = Buffer.alloc(44);
        header.write('RIFF', 0);
        header.writeUInt32LE(dataSize + 36, 4);
        header.write('WAVEfmt ', 8);
        header.writeUInt32LE(16, 16);
        header.writeUInt16LE(1, 20);
        header.writeUInt16LE(2, 22);
        header.writeUInt32LE(48000, 24);
        header.writeUInt32LE(48000 * 4, 28);
        header.writeUInt16LE(4, 32);
        header.writeUInt16LE(16, 34);
        header.write('data', 36);
        header.writeUInt32LE(dataSize, 40);
        fs.writeFileSync(wavPath, header);
        fs.truncateSync(wavPath, dataSize + header.length);
        const bytes = execFileSync(ffmpeg!, [
          '-nostdin',
          '-hide_banner',
          '-loglevel',
          'error',
          '-f',
          'wav',
          '-i',
          wavPath,
          '-c:a',
          'flac',
          '-f',
          'flac',
          'pipe:1',
        ]);
        // Both containers declare one second. Chromium will decode the full
        // 360 seconds of the second file despite its understated STREAMINFO.
        const extent = bytes.readBigUInt64BE(18);
        bytes.writeBigUInt64BE((extent & ~0xfffffffffn) | 48000n, 18);
        const source = 'assets/images/audio.flac';
        fs.writeFileSync(path.join(root, source), bytes);
        const { sessions, sessionId } = await activate(
          projectFilePath,
          projectWithAsset('audio', source, bytes, { kind: 'audio', imageMetadata: null }),
        );
        const inspection = await inspectProjectAudioWaveform(sessions, sessionId, 'audio');
        if (!inspection.ok) throw new Error('expected authorized FLAC');
        expect(estimateAudioPcmBytes(inspection, 48000)).toBe(384000);
        const waveform = await readProjectAudioWaveformBytes(
          sessions,
          sessionId,
          'audio',
          inspection.contentHash,
          48000,
        );
        if (seconds === 360) {
          expect(bytes.length).toBeLessThan(128 * 1024);
          expect(seconds * 48000 * 2 * 4).toBeGreaterThan(AUDIO_PCM_BUDGET_BYTES);
          expect(waveform).toBeNull();
        } else {
          expect(waveform).not.toBeNull();
          expect(Buffer.from(waveform!).readUInt32LE(40)).toBe(384000);
          expect(waveform!.length).toBe(384044);
        }
      }
    },
    20000,
  );

  it('rejects sources beyond the original-asset transport ceiling and non-audio Assets', async () => {
    const { root, projectFilePath } = tempProject('large-audio');
    const source = 'assets/images/audio.flac';
    const bytes = flacStreamInfo(48000n);
    fs.writeFileSync(path.join(root, source), bytes);
    fs.truncateSync(path.join(root, source), PROJECT_ORIGINAL_ASSET_MAX_BYTES + 1);
    const { sessions, sessionId } = await activate(
      projectFilePath,
      projectWithAsset('audio', source, bytes, { kind: 'audio', imageMetadata: null }),
    );
    expect(await inspectProjectAudioWaveform(sessions, sessionId, 'audio')).toMatchObject({
      ok: false,
      code: 'too-large',
    });
    const imageProject = tempProject('image');
    const imageSource = 'assets/images/image.png';
    fs.writeFileSync(path.join(imageProject.root, imageSource), bytes);
    const image = await activate(
      imageProject.projectFilePath,
      projectWithAsset('image', imageSource, bytes),
    );
    expect(
      await inspectProjectAudioWaveform(image.sessions, image.sessionId, 'image'),
    ).toMatchObject({
      ok: false,
      code: 'unsupported-kind',
    });
  });

  it('rejects unknown and estimated FFmpeg durations and ambiguous audio streams', () => {
    const stream = '  Stream #0:0: Audio: pcm_s16le, 48000 Hz, stereo, s16';
    expect(parseAudioProbeMetadata(`Duration: 00:00:10.00, start: 0\n${stream}`)).toEqual({
      durationSeconds: 10.01,
      channels: 2,
    });
    for (const diagnostic of [
      `Duration: N/A\n${stream}`,
      `Estimating duration from bitrate, this may be inaccurate\nDuration: 00:00:10.00\n${stream}`,
      `Duration: 00:00:10.00\n${stream}\n${stream}`,
    ])
      expect(parseAudioProbeMetadata(diagnostic)).toEqual({
        durationSeconds: null,
        channels: null,
      });
  });
});

describe('session-scoped original Asset streaming', () => {
  it('decodes straight-alpha mask indices without premultiplication', async () => {
    const { root, projectFilePath } = tempProject('mask');
    const pixels = Buffer.from([137, 24, 7, 1]);
    const bytes = await sharp(pixels, { raw: { width: 1, height: 1, channels: 4 } })
      .png()
      .toBuffer();
    fs.writeFileSync(path.join(root, 'assets', 'images', 'mask.png'), bytes);
    const { sessions, sessionId } = await activate(
      projectFilePath,
      projectWithAsset('mask', 'assets/images/mask.png', bytes),
    );
    const raster = await readProjectMaskRaster(sessions, sessionId, 'mask');
    expect(raster?.width).toBe(1);
    expect(raster?.height).toBe(1);
    expect(Array.from(raster?.pixels ?? [])).toEqual(Array.from(pixels));
    expect(await readProjectMaskRaster(sessions, 'invalid-session', 'mask')).toBeNull();
  });
  it('returns only a protocol URL and streams an admitted image with authoritative headers', async () => {
    const { root, projectFilePath } = tempProject();
    const bytes = Buffer.from('png-bytes');
    fs.writeFileSync(path.join(root, 'assets', 'images', 'logo.png'), bytes);
    const { sessions, sessionId } = await activate(
      projectFilePath,
      projectWithAsset('logo', 'assets/images/logo.png', bytes),
    );

    const resolved = await resolveProjectOriginalAssetUrl(sessions, sessionId, 'logo');
    expect(resolved).toEqual({
      ok: true,
      url: `noveltea-asset://source/${sessionId}/logo`,
      contentHash: digest(bytes),
      byteSize: bytes.byteLength,
    });

    const handler = createProjectOriginalAssetProtocolHandler(sessions);
    const response = await handler(new Request(resolved.ok ? resolved.url : 'invalid:'));
    expect(response.status).toBe(200);
    expect(response.headers.get('content-type')).toBe('image/png');
    expect(response.headers.get('content-length')).toBe(String(bytes.byteLength));
    expect(response.headers.get('cache-control')).toBe('no-store');
    expect(response.headers.get('x-content-type-options')).toBe('nosniff');
    expect(Buffer.from(await response.arrayBuffer())).toEqual(bytes);
  });

  it('hashes an unchanged source once across URL admission and streaming, then detects replacement', async () => {
    const { root, projectFilePath } = tempProject('hash');
    const source = 'assets/images/clip.webm';
    const bytes = Buffer.from('original');
    const file = path.join(root, source);
    fs.writeFileSync(file, bytes);
    const { sessions, sessionId } = await activate(
      projectFilePath,
      projectWithAsset('clip', source, bytes, { kind: 'video', imageMetadata: null }),
    );
    const sample = await fs.promises.open(file, 'r');
    const proto = Object.getPrototypeOf(sample) as typeof sample;
    await sample.close();
    const streams = vi.spyOn(proto, 'createReadStream');
    try {
      const admitted = await resolveProjectOriginalAssetUrl(sessions, sessionId, 'clip');
      if (!admitted.ok) throw Error(admitted.code);
      const handler = createProjectOriginalAssetProtocolHandler(sessions);
      for (const range of ['bytes=0-2', 'bytes=4-']) {
        const response = await handler(new Request(admitted.url, { headers: { range } }));
        await response.arrayBuffer();
      }
      expect(streams.mock.calls.filter(([options]) => options?.autoClose === false)).toHaveLength(
        1,
      );
      const replacement = Buffer.from('replaced');
      fs.writeFileSync(file + '.tmp', replacement);
      fs.renameSync(file + '.tmp', file);
      expect(await resolveProjectOriginalAssetUrl(sessions, sessionId, 'clip')).toMatchObject({
        contentHash: digest(replacement),
      });
    } finally {
      streams.mockRestore();
    }
  });

  it('serves bounded byte ranges and rejects unsatisfiable ranges', async () => {
    const { root, projectFilePath } = tempProject('ranges');
    const bytes = Buffer.from('0123456789');
    fs.writeFileSync(path.join(root, 'assets', 'images', 'logo.png'), bytes);
    const { sessions, sessionId } = await activate(
      projectFilePath,
      projectWithAsset('logo', 'assets/images/logo.png', bytes),
    );
    const handler = createProjectOriginalAssetProtocolHandler(sessions);
    const url = `noveltea-asset://source/${sessionId}/logo`;
    const response = await handler(new Request(url, { headers: { Range: 'bytes=2-5' } }));
    expect(response.status).toBe(206);
    expect(response.headers.get('content-range')).toBe('bytes 2-5/10');
    expect(await response.text()).toBe('2345');
    const suffix = await handler(new Request(url, { headers: { Range: 'bytes=-3' } }));
    expect(await suffix.text()).toBe('789');
    const invalid = await handler(new Request(url, { headers: { Range: 'bytes=10-' } }));
    expect(invalid.status).toBe(416);
    expect(invalid.headers.get('content-range')).toBe('bytes */10');
  });

  it('never streams bytes beyond the admitted length if the file grows after protocol admission', async () => {
    const { root, projectFilePath } = tempProject('growth');
    const bytes = Buffer.from('png');
    const sourcePath = path.join(root, 'assets', 'images', 'logo.png');
    fs.writeFileSync(sourcePath, bytes);
    const { sessions, sessionId } = await activate(
      projectFilePath,
      projectWithAsset('logo', 'assets/images/logo.png', bytes),
    );
    const handler = createProjectOriginalAssetProtocolHandler(sessions);
    const response = await handler(new Request(`noveltea-asset://source/${sessionId}/logo`));

    fs.appendFileSync(sourcePath, Buffer.from('-unexpected-growth'));

    expect(response.headers.get('content-length')).toBe(String(bytes.byteLength));
    expect(Buffer.from(await response.arrayBuffer())).toEqual(bytes);
  });

  it('permits contained symlinks and rejects symlink escapes and alternate traversal spellings', async () => {
    const { root, projectFilePath } = tempProject();
    const bytes = Buffer.from('png');
    const target = path.join(root, 'assets', 'images', 'target.png');
    fs.writeFileSync(target, bytes);
    fs.symlinkSync('target.png', path.join(root, 'assets', 'images', 'inside.png'));
    const outside = path.join(root, '..', `${path.basename(root)}-outside.png`);
    fs.writeFileSync(outside, bytes);
    roots.push(outside);
    fs.symlinkSync(outside, path.join(root, 'assets', 'images', 'outside.png'));

    const project = createAuthoringProject();
    for (const [id, sourcePath] of [
      ['inside', 'assets/images/inside.png'],
      ['outside', 'assets/images/outside.png'],
      ['traversal', 'assets/images/../images/target.png'],
    ] as const) {
      project.assets[id] = projectWithAsset(id, sourcePath, bytes).assets[id]!;
    }
    const { sessions, sessionId } = await activate(projectFilePath, project);

    expect((await resolveProjectOriginalAssetUrl(sessions, sessionId, 'inside')).ok).toBe(true);
    expect(await resolveProjectOriginalAssetUrl(sessions, sessionId, 'outside')).toEqual({
      ok: false,
      code: 'symlink-escape',
      boundaryCode: 'symlink-escape',
    });
    expect(await resolveProjectOriginalAssetUrl(sessions, sessionId, 'traversal')).toEqual({
      ok: false,
      code: 'invalid-source',
      boundaryCode: 'unsafe-path',
    });
  });

  it('rejects a Project root replaced by a symlink after activation', async () => {
    const projectA = tempProject('root-a');
    const projectB = tempProject('root-b');
    const movedProjectA = `${projectA.root}-moved`;
    const bytes = Buffer.from('png');
    fs.writeFileSync(path.join(projectA.root, 'assets', 'images', 'logo.png'), bytes);
    fs.writeFileSync(path.join(projectB.root, 'assets', 'images', 'logo.png'), bytes);
    const { sessions, sessionId } = await activate(
      projectA.projectFilePath,
      projectWithAsset('logo', 'assets/images/logo.png', bytes),
    );

    fs.renameSync(projectA.root, movedProjectA);
    fs.symlinkSync(projectB.root, projectA.root, 'dir');
    try {
      expect(await resolveProjectOriginalAssetUrl(sessions, sessionId, 'logo')).toEqual({
        ok: false,
        code: 'symlink-escape',
        boundaryCode: 'symlink-escape',
      });
    } finally {
      fs.rmSync(projectA.root);
      fs.renameSync(movedProjectA, projectA.root);
    }
  });

  it('derives current size/revision regardless of authored metadata, while rejecting invalid files', async () => {
    const { root, projectFilePath } = tempProject();
    const sourcePath = path.join(root, 'assets', 'images', 'logo.png');
    const original = Buffer.from('original');
    fs.writeFileSync(sourcePath, original);

    const staleMetadataProject = projectWithAsset('logo', 'assets/images/logo.png', original, {
      byteSize: original.byteLength + 1,
      contentHash: `sha256:${'0'.repeat(64)}`,
    });
    let active = await activate(projectFilePath, staleMetadataProject);
    expect(await resolveContainedOriginalAsset(active.sessions, active.sessionId, 'logo')).toBe(
      'size-mismatch',
    );
    expect(await resolveProjectOriginalAssetUrl(active.sessions, active.sessionId, 'logo')).toEqual(
      {
        ok: true,
        url: `noveltea-asset://source/${active.sessionId}/logo`,
        contentHash: digest(original),
        byteSize: original.byteLength,
      },
    );

    const missingMetadataProject = projectWithAsset('logo', 'assets/images/logo.png', original, {
      byteSize: undefined,
      contentHash: undefined,
    });
    active = await activate(projectFilePath, missingMetadataProject);
    expect(await resolveContainedOriginalAsset(active.sessions, active.sessionId, 'logo')).toBe(
      'invalid-metadata',
    );
    expect(await resolveProjectOriginalAssetUrl(active.sessions, active.sessionId, 'logo')).toEqual(
      {
        ok: true,
        url: `noveltea-asset://source/${active.sessionId}/logo`,
        contentHash: digest(original),
        byteSize: original.byteLength,
      },
    );

    fs.rmSync(sourcePath);
    fs.mkdirSync(sourcePath);
    const directoryProject = projectWithAsset('logo', 'assets/images/logo.png', original);
    active = await activate(projectFilePath, directoryProject);
    expect(
      (await resolveProjectOriginalAssetUrl(active.sessions, active.sessionId, 'logo')).ok,
    ).toBe(false);

    fs.rmSync(sourcePath, { recursive: true, force: true });
    fs.writeFileSync(sourcePath, Buffer.alloc(0));
    fs.truncateSync(sourcePath, PROJECT_ORIGINAL_ASSET_MAX_BYTES + 1);
    const oversizedProject = projectWithAsset('logo', 'assets/images/logo.png', Buffer.alloc(0), {
      byteSize: PROJECT_ORIGINAL_ASSET_MAX_BYTES + 1,
    });
    active = await activate(projectFilePath, oversizedProject);
    expect(await resolveProjectOriginalAssetUrl(active.sessions, active.sessionId, 'logo')).toEqual(
      {
        ok: false,
        code: 'too-large',
        boundaryCode: 'source-too-large',
      },
    );
  });

  it('accepts exactly 128 MiB and rejects larger files', async () => {
    const { root, projectFilePath } = tempProject('limit');
    const sourcePath = path.join(root, 'assets', 'images', 'limit.png');
    fs.writeFileSync(sourcePath, Buffer.alloc(0));
    fs.truncateSync(sourcePath, PROJECT_ORIGINAL_ASSET_MAX_BYTES);
    const exactProject = projectWithAsset('limit', 'assets/images/limit.png', Buffer.alloc(0), {
      byteSize: PROJECT_ORIGINAL_ASSET_MAX_BYTES,
      contentHash: zeroDigest(PROJECT_ORIGINAL_ASSET_MAX_BYTES),
    });
    let active = await activate(projectFilePath, exactProject);
    const exact = await resolveProjectOriginalAssetUrl(active.sessions, active.sessionId, 'limit');
    expect(exact.ok).toBe(true);

    fs.truncateSync(sourcePath, PROJECT_ORIGINAL_ASSET_MAX_BYTES + 1);
    const overProject = projectWithAsset('limit', 'assets/images/limit.png', Buffer.alloc(0), {
      byteSize: PROJECT_ORIGINAL_ASSET_MAX_BYTES + 1,
      contentHash: zeroDigest(PROJECT_ORIGINAL_ASSET_MAX_BYTES + 1),
    });
    active = await activate(projectFilePath, overProject);
    expect(
      await resolveProjectOriginalAssetUrl(active.sessions, active.sessionId, 'limit'),
    ).toEqual({
      ok: false,
      code: 'too-large',
      boundaryCode: 'source-too-large',
    });
  });

  it('returns stable failures for unknown Assets and stale sessions while serving non-media Assets', async () => {
    const { root, projectFilePath } = tempProject('failures');
    const bytes = Buffer.from('text');
    fs.mkdirSync(path.join(root, 'assets', 'text'), { recursive: true });
    fs.writeFileSync(path.join(root, 'assets', 'text', 'note.txt'), bytes);
    const project = createAuthoringProject();
    project.assets.note = {
      id: 'note',
      label: 'Note',
      data: {
        kind: 'text',
        source: { type: 'project-file', path: 'assets/text/note.txt' },
        aliases: [],
        byteSize: bytes.byteLength,
        contentHash: digest(bytes),
        imageMetadata: null,
      },
    };
    const { sessions, sessionId } = await activate(projectFilePath, project);
    expect(await resolveProjectOriginalAssetUrl(sessions, sessionId, 'missing')).toEqual({
      ok: false,
      code: 'unknown-asset',
      boundaryCode: 'unauthorized-asset',
    });
    expect(await resolveProjectOriginalAssetUrl(sessions, sessionId, 'note')).toEqual({
      ok: true,
      url: `noveltea-asset://source/${sessionId}/note`,
      contentHash: digest(bytes),
      byteSize: bytes.byteLength,
    });
    sessions.closeActiveProject();
    expect(await resolveProjectOriginalAssetUrl(sessions, sessionId, 'note')).toEqual({
      ok: false,
      code: 'stale-or-unknown',
      boundaryCode: 'stale-project-session',
    });
  });

  it('invalidates Project A URLs after Project B becomes active', async () => {
    const a = tempProject('a');
    const b = tempProject('b');
    const bytes = Buffer.from('png');
    fs.writeFileSync(path.join(a.root, 'assets', 'images', 'logo.png'), bytes);
    fs.writeFileSync(path.join(b.root, 'assets', 'images', 'logo.png'), bytes);
    const sessions = new ActiveProjectSessionService();
    const sessionA = await admitNativeTestProject(
      sessions,
      a.projectFilePath,
      projectWithAsset('logo', 'assets/images/logo.png', bytes),
    );
    const urlA = await resolveProjectOriginalAssetUrl(sessions, sessionA, 'logo');
    expect(urlA.ok).toBe(true);

    await admitNativeTestProject(
      sessions,
      b.projectFilePath,
      projectWithAsset('logo', 'assets/images/logo.png', bytes),
    );
    const handler = createProjectOriginalAssetProtocolHandler(sessions);
    const response = await handler(new Request(urlA.ok ? urlA.url : 'invalid:'));
    expect(response.status).toBe(410);
  });

  it('streams verified prepared-video WebM files with Range support and rejects invalid or stale requests', async () => {
    const project = tempProject('prepared');
    const bytes = Buffer.from('png');
    fs.writeFileSync(path.join(project.root, 'assets', 'images', 'logo.png'), bytes);
    const contentHash = 'a'.repeat(64);
    const mediaDir = path.join(project.root, '.noveltea', 'build', 'prepared-media', contentHash);
    fs.mkdirSync(mediaDir, { recursive: true });
    const webmBytes = Buffer.from('0123456789abcdef');
    fs.writeFileSync(path.join(mediaDir, 'opaque.webm'), webmBytes);

    const sessions = new ActiveProjectSessionService();
    const sessionId = await admitNativeTestProject(
      sessions,
      project.projectFilePath,
      projectWithAsset('logo', 'assets/images/logo.png', bytes),
    );
    const handler = createProjectOriginalAssetProtocolHandler(sessions);
    const url = projectPreparedVideoUrl(sessionId, contentHash);

    const full = await handler(new Request(url));
    expect(full.status).toBe(200);
    expect(full.headers.get('content-type')).toBe('video/webm');
    expect(Buffer.from(await full.arrayBuffer())).toEqual(webmBytes);

    const ranged = await handler(new Request(url, { headers: { range: 'bytes=4-7' } }));
    expect(ranged.status).toBe(206);
    expect(ranged.headers.get('content-range')).toBe('bytes 4-7/16');
    expect(Buffer.from(await ranged.arrayBuffer())).toEqual(Buffer.from('4567'));

    const badHash = await handler(
      new Request(`noveltea-asset://prepared-video/${encodeURIComponent(sessionId)}/not-a-hash`),
    );
    expect(badHash.status).toBe(400);

    const missing = await handler(new Request(projectPreparedVideoUrl(sessionId, 'b'.repeat(64))));
    expect(missing.status).toBe(404);
  });
});
