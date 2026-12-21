import { existsSync } from 'node:fs';
import { copyFile, mkdir, mkdtemp, readFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { videoPreviewFor } from '../../main/services/media-import-validation-service';
import { importUntrackedProjectAssets } from '../../main/services/project-asset-audit-service';
import { probeOpaqueVideoTimeline } from '../../main/services/video-source-timing-service';

import { describe, expect, it, vi } from 'vite-plus/test';
import { validateImportedAudioVideo } from '../../main/services/media-import-validation-service';

const tool = { executable: '/private/ffmpeg', bundled: true } as const;

describe('media import validation', () => {
  it('uses the auto-rotated display aspect for non-square pixels', async () => {
    const preview = await validateImportedAudioVideo('/Project/portrait.mp4', 'video', {
      tool,
      run: async () => ({
        stdout: 'x'.repeat(160 * 90 * 3),
        stderr: 'Stream: Video: 720x576\n[Parsed_showinfo_0] sar:15/16 s:576x720',
      }),
    });
    expect(preview).toMatchObject({ width: 540, height: 720 });
  });

  it.each([
    ['audio', '-frames:a', '0:a:0'],
    ['video', '-frames:v', '0:v:0'],
  ] as const)(
    'selects and decodes one %s frame without re-encoding the file',
    async (kind, frameLimit, stream) => {
      const run = vi.fn(async (_executable: string, _args: readonly string[]) => ({
        stdout:
          kind === 'video'
            ? 'x'.repeat(160 * 90 * 3)
            : '#format: frame checksums\n#stream: 0\n0,          0,          0,     1024, 1024, abcdef\n',
        stderr: '[Parsed_showinfo_0] s:640x480',
      }));
      await validateImportedAudioVideo('/Project/clip with spaces.mkv', kind, { tool, run });
      expect(run).toHaveBeenCalledOnce();
      const [executable, args] = run.mock.calls[0]!;
      expect(executable).toBe('/private/ffmpeg');
      expect(args).toContain('pipe:1');
      expect(args).toContain(frameLimit);
      expect(args).toContain(stream);
      expect(args).toContain('/Project/clip with spaces.mkv');
    },
  );

  it('rejects valid containers that produce no decoded frames', async () => {
    await expect(
      validateImportedAudioVideo('/Project/empty.mp4', 'video', {
        tool,
        run: async () => ({ stdout: '#format: frame checksums\n', stderr: '' }),
      }),
    ).rejects.toThrow(/no decoded video frames/);
  });

  it('surfaces decoder failures as actionable import errors', async () => {
    await expect(
      validateImportedAudioVideo('/Project/corrupt.ogg', 'audio', {
        tool,
        run: async () => {
          throw new Error('Invalid data found when processing input');
        },
      }),
    ).rejects.toThrow(/Cannot import audio: FFmpeg could not decode.*Invalid data/);
  });
});

const binary =
  process.env.NOVELTEA_FFMPEG ?? path.resolve('../build/cli/linux/tools/ffmpeg/bin/ffmpeg');
it.skipIf(!existsSync(binary))(
  'admits a real clip independently of browser support and asynchronously reads presentation times',
  async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'nt-clip-'));
    const relative = 'assets/video/colors.mp4';
    const source = path.resolve('../tests/projects/feature-lab/assets/video/opaque-colors.mp4');
    const target = path.join(root, relative);
    try {
      vi.stubEnv('NOVELTEA_FFMPEG', binary);
      await mkdir(path.dirname(target), { recursive: true });
      await copyFile(source, target);
      const result = await importUntrackedProjectAssets(path.join(root, 'project.yaml'), [
        relative,
      ]);
      expect(result.diagnostics).toEqual([]);
      const asset = result.assets![0]!;
      expect(asset.kind).toBe('video');
      const preview = videoPreviewFor(asset.contentHash);
      expect(preview).toMatchObject({
        width: 96,
        height: 64,
        thumbnail: expect.stringMatching(/^data:image\/jpeg;base64,/u),
      });
      expect(preview!.thumbnail.length).toBeLessThan(64000);
      const timeline = probeOpaqueVideoTimeline(
        root,
        { assetId: 'colors', sourcePath: relative },
        { executable: binary, bundled: false },
      );
      const times = await timeline;
      expect(times.sampleTimesMs[0]).toBe(0);
      expect(times.endpointMs).toBeGreaterThan(0);
      expect(await readFile(target)).toEqual(await readFile(source));
    } finally {
      vi.unstubAllEnvs();
      await rm(root, { recursive: true, force: true });
    }
  },
);
