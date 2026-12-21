import assert from 'node:assert/strict';
import { existsSync } from 'node:fs';
import { mkdtemp, mkdir, readFile, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';

import { computeWatchFingerprint } from '../../scripts/contracts/check-docs-drift.mjs';
import { promoteReleaseDocs } from '../scripts/promote-release-docs.mjs';

async function writeContractFixture(root, contractPayload, { driftProvenance = false } = {}) {
  const contractsDir = join(root, 'engine/contracts');
  const guidesDir = join(root, 'site/src/content/docs/docs/dev/guides');
  await mkdir(contractsDir, { recursive: true });
  await mkdir(guidesDir, { recursive: true });
  await writeFile(join(contractsDir, 'lua-api.json'), JSON.stringify(contractPayload, null, 2));
  await writeFile(join(guidesDir, 'overview.mdx'), '# Overview (timeless, unwatched)\n');
  await writeFile(join(guidesDir, 'audio-and-video.mdx'), '# Audio and video\n');

  const realHash = computeWatchFingerprint(root, 'engine/contracts/lua-api.json#namespaces.audio');
  const provenance = {
    sources: {
      noveltea: {
        kind: 'repository',
        repository: 'https://github.com/Cruel/nt.git',
        revision: 'HEAD',
      },
    },
    documents: {
      'audio-and-video.mdx': {
        reviewed: '2026-12-21',
        strategy: 'Audio section watch.',
        sources: [{ source: 'noveltea', areas: ['engine/contracts/lua-api.json'] }],
        watches: [
          {
            input: 'engine/contracts/lua-api.json#namespaces.audio',
            sha256: driftProvenance ? '0'.repeat(64) : realHash,
          },
        ],
      },
    },
  };
  await writeFile(join(root, 'site/docs-provenance.json'), JSON.stringify(provenance, null, 2));
}

async function fixture() {
  const root = await mkdtemp(join(tmpdir(), 'noveltea-release-docs-'));
  const releaseSourceRoot = join(root, 'release-source');
  const devSourceRoot = join(root, 'dev-source');
  const releaseDist = join(root, 'release');
  const targetDist = join(root, 'target');
  await mkdir(join(releaseDist, 'docs/dev/reference/raw'), { recursive: true });
  await mkdir(join(releaseDist, '_astro'), { recursive: true });
  await mkdir(join(targetDist, 'docs/dev'), { recursive: true });
  await mkdir(join(targetDist, '_astro'), { recursive: true });
  await writeFile(join(targetDist, 'docs/dev/index.html'), 'master development docs');

  await writeContractFixture(releaseSourceRoot, {
    namespaces: { audio: { functions: [{ name: 'noveltea.audio.seek' }] } },
  });
  await writeContractFixture(
    devSourceRoot,
    { namespaces: { audio: { functions: [{ name: 'noveltea.audio.drifted' }] } } },
    { driftProvenance: true },
  );

  return { root, releaseSourceRoot, devSourceRoot, releaseDist, targetDist };
}

test('promotes exact release-rendered docs to /docs without replacing /docs/dev even if dev checkout drifted', async () => {
  const { root, releaseSourceRoot, releaseDist, targetDist } = await fixture();
  try {
    await writeFile(
      join(releaseDist, 'docs/dev/index.html'),
      '<link rel="canonical" href="https://noveltea.dev/docs/dev/"><p>Docs channel</p><p>Released · v1.2.3</p><a href="/docs/dev/">Dev</a>',
    );
    await writeFile(
      join(releaseDist, 'docs/dev/reference/index.html'),
      '<meta property="og:url" content="https://noveltea.dev/docs/dev/reference/">release reference v1.2.3',
    );
    await writeFile(join(releaseDist, 'docs/dev/reference/raw/project.schema.json'), '{}');
    await writeFile(join(releaseDist, '_astro/release.css'), 'release asset');

    await promoteReleaseDocs({
      releaseDist,
      targetDist,
      releaseVersion: 'v1.2.3',
      releaseSourceRoot,
    });

    const latestIndex = await readFile(join(targetDist, 'docs/index.html'), 'utf8');
    assert.match(latestIndex, /v1\.2\.3/);
    assert.match(latestIndex, /https:\/\/noveltea\.dev\/docs\//);
    assert.doesNotMatch(latestIndex, /https:\/\/noveltea\.dev\/docs\/dev\//);
    assert.match(latestIndex, /href="\/docs\/dev\/"/);
    assert.equal(await readFile(join(targetDist, 'docs/dev/index.html'), 'utf8'), 'master development docs');
    assert.equal(
      await readFile(join(targetDist, 'docs/reference/index.html'), 'utf8'),
      '<meta property="og:url" content="https://noveltea.dev/docs/reference/">release reference v1.2.3',
    );
    assert.equal(await readFile(join(targetDist, '_astro/release.css'), 'utf8'), 'release asset');
  } finally {
    await rm(root, { recursive: true, force: true });
  }
});

test('refuses to promote when the exact release checkout has a drifted contract watch', async () => {
  const { root, releaseSourceRoot, releaseDist, targetDist } = await fixture();
  try {
    await writeFile(
      join(releaseDist, 'docs/dev/index.html'),
      '<p>Docs channel</p><p>Released · v1.2.3</p>',
    );
    // Modify only the release checkout's watched contract section after provenance was stamped.
    await writeFile(
      join(releaseSourceRoot, 'engine/contracts/lua-api.json'),
      JSON.stringify({
        namespaces: { audio: { functions: [{ name: 'noveltea.audio.set_filter' }] } },
      }),
    );

    await assert.rejects(
      promoteReleaseDocs({
        releaseDist,
        targetDist,
        releaseVersion: 'v1.2.3',
        releaseSourceRoot,
      }),
      /drift: audio-and-video\.mdx <- engine\/contracts\/lua-api\.json#namespaces\.audio/,
    );
    assert.equal(existsSync(join(targetDist, 'docs/index.html')), false);
  } finally {
    await rm(root, { recursive: true, force: true });
  }
});

test('checks the exact release checkout rather than a clean development checkout', async () => {
  const { root, devSourceRoot, releaseDist, targetDist } = await fixture();
  try {
    await writeFile(
      join(releaseDist, 'docs/dev/index.html'),
      '<p>Docs channel</p><p>Released · v1.2.3</p>',
    );
    await assert.rejects(
      promoteReleaseDocs({
        releaseDist,
        targetDist,
        releaseVersion: 'v1.2.3',
        releaseSourceRoot: devSourceRoot,
      }),
      /drift check failed/,
    );
    assert.equal(existsSync(join(targetDist, 'docs/index.html')), false);
  } finally {
    await rm(root, { recursive: true, force: true });
  }
});

test('refuses to promote when releaseSourceRoot is omitted', async () => {
  const { root, releaseDist, targetDist } = await fixture();
  try {
    await writeFile(
      join(releaseDist, 'docs/dev/index.html'),
      '<p>Docs channel</p><p>Released · v1.2.3</p>',
    );
    await assert.rejects(
      promoteReleaseDocs({ releaseDist, targetDist, releaseVersion: 'v1.2.3' }),
      /Missing releaseSourceRoot/,
    );
  } finally {
    await rm(root, { recursive: true, force: true });
  }
});

test('refuses to promote docs that were not rendered as the expected release', async () => {
  const { root, releaseSourceRoot, releaseDist, targetDist } = await fixture();
  try {
    await writeFile(join(releaseDist, 'docs/dev/index.html'), '<p>Unreleased development channel</p>');

    await assert.rejects(
      promoteReleaseDocs({
        releaseDist,
        targetDist,
        releaseVersion: 'v1.2.3',
        releaseSourceRoot,
      }),
      /not rendered in latest-channel mode/,
    );
  } finally {
    await rm(root, { recursive: true, force: true });
  }
});
