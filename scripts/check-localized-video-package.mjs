// Exercise the real export projection with the Feature Lab's audio-bearing Animation.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import {
  createVideoCertificationProject, editYaml, resolveCertificationTools, runCliPackageExport,
} from './video-package-certification-fixture.mjs';

const work = await fs.mkdtemp(path.join(os.tmpdir(), 'nt-localized-video-'));
const { cli, ffmpeg } = resolveCertificationTools();
try {
  const { dir, projectFile, animationFile } = await createVideoCertificationProject(work, 'localized');
  const source = 'assets/video/opaque-colors.mp4';
  const translated = 'assets/video/translated.mov';
  const file = path.join(dir, translated);
  execFileSync(ffmpeg, ['-v', 'error', '-i', path.join(dir, source), '-t', '1.5',
    '-vf', "negate,format=yuva444p,geq=lum='lum(X,Y)':cb='cb(X,Y)':cr='cr(X,Y)':a='if(lt(X,48),0,255)'",
    '-c:v', 'prores_ks', '-profile:v', '4444', '-pix_fmt', 'yuva444p10le',
    '-threads', '2', '-c:a', 'copy', file]);
  const bytes = await fs.readFile(file);
  const record = path.join(dir, 'records/assets/translated.yaml');
  await fs.copyFile(path.join(dir, 'records/assets/opaque-colors.yaml'), record);
  await editYaml(record, (asset) => {
    asset.id = 'translated';
    asset.data.source.path = translated;
    asset.data.mimeType = 'video/quicktime';
    asset.data.extension = '.mov';
    asset.data.byteSize = bytes.length;
    asset.data.contentHash = 'sha256:' + createHash('sha256').update(bytes).digest('hex');
  });
  await editYaml(path.join(dir, 'i18n/assets/fr.yaml'), (assets) => {
    assets['opaque-colors'] = { ...assets['ui-pattern'], asset: 'translated' };
  });
  await editYaml(animationFile, (animation) => { delete animation.data.motions[0].sourceRange; });

  for (const locales of [['fr', 'fr-CA', 'ja'], ['fr-CA'], ['ja']]) {
    await editYaml(projectFile, (project) => {
      Object.assign(project.export.runtime.localization, { locales, defaultLocale: locales[0] });
    });
    const archive = path.join(work, locales.join('-') + '.ntpkg');
    runCliPackageExport({ cli, ffmpeg, projectDir: dir, archivePath: archive });
    const read = (name) => execFileSync('unzip', ['-p', archive, name], { maxBuffer: 128 * 1024 * 1024 });
    const paths = execFileSync('unzip', ['-Z1', archive], { encoding: 'utf8' }).split('\n');
    assert(!paths.includes(source) && !paths.includes(translated));
    const game = JSON.parse(read('game'));
    const logical = game.resources.assets.find((asset) => asset.id === 'opaque-colors');
    const { videos: packaged } = JSON.parse(read('assets/.prepared-media/manifest.json'));
    // Feature Lab ships other videos too.
    const videos = packaged.filter(({ assetId }) => ['opaque-colors', 'translated'].includes(assetId));
    const expected = new Set(locales.map((locale) => locale === 'ja' ? 'opaque-colors' : 'translated'));
    assert.deepEqual(videos.map((video) => video.assetId).sort(), [...expected].sort());
    for (const locale of locales) {
      const mapping = logical.localized.find((item) => item.locale === locale);
      assert.equal(mapping.state, locale === 'ja' ? 'source' : 'variant');
      if (locale !== 'ja') assert.equal(mapping.asset.id, 'translated');
    }
    for (const video of videos) {
      const variant = video.assetId === 'translated';
      const duration = video.samples.reduce((sum, sample) => sum + sample.durationMs, 0);
      assert.equal(duration, variant ? 1500 : 3000);
      assert.equal(Boolean(video.alphaWebp), variant);
      if (variant) {
        const mask = path.join(work, 'mask.webp');
        await fs.writeFile(mask, read(video.alphaWebp.path));
        const rgba = execFileSync(ffmpeg, ['-v', 'error', '-i', mask, '-frames:v', '1',
          '-pix_fmt', 'rgba', '-f', 'rawvideo', '-']);
        assert.equal(rgba[3], 0);
        assert.equal(rgba[4 * 80 + 3], 255);
      }
      const picture = path.join(work, 'picture.webm');
      await fs.writeFile(picture, read(video.browserVideo.path));
      const probe = execFileSync(ffmpeg, ['-v', 'error', '-i', picture, '-map', '0',
        '-c', 'copy', '-f', 'framehash', '-'], { encoding: 'utf8' });
      assert.deepEqual(probe.match(/^#media_type.*$/gm), ['#media_type 0: video']);
      const frame = execFileSync(ffmpeg, ['-v', 'error', '-i', picture, '-frames:v', '1',
        '-pix_fmt', 'rgb24', '-f', 'rawvideo', '-']);
      assert(variant ? frame[1] > 180 && frame[2] > 180 : frame[0] > 180);
      console.log(locales.join(','), video.assetId, video.samples.length, duration, [...frame.subarray(0, 3)]);
    }
  }
  assert.deepEqual(await fs.readFile(file), bytes);
} finally {
  await fs.rm(work, { recursive: true, force: true });
}
