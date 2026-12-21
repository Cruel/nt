import { cp, mkdir, readFile, readdir, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

import { checkProvenanceTarget } from '../../scripts/contracts/check-docs-drift.mjs';

const releaseDocsOrigin = 'https://noveltea.dev/docs/dev';
const latestDocsOrigin = 'https://noveltea.dev/docs';

async function rewritePromotedPageUrls(sourceDirectory, targetDirectory) {
  for (const entry of await readdir(sourceDirectory, { withFileTypes: true })) {
    const sourcePath = resolve(sourceDirectory, entry.name);
    const targetPath = resolve(targetDirectory, entry.name);
    if (entry.isDirectory()) {
      await rewritePromotedPageUrls(sourcePath, targetPath);
      continue;
    }
    if (!entry.isFile() || !entry.name.endsWith('.html')) continue;

    const html = await readFile(targetPath, 'utf8');
    await writeFile(targetPath, html.replaceAll(releaseDocsOrigin, latestDocsOrigin));
  }
}

export async function promoteReleaseDocs({
  releaseDist,
  targetDist,
  releaseVersion,
  releaseSourceRoot,
}) {
  if (!releaseSourceRoot) {
    throw new Error(
      'Missing releaseSourceRoot; refusing to promote release documentation without verifying drift against the exact release checkout.',
    );
  }

  const driftResult = checkProvenanceTarget(resolve(releaseSourceRoot), 'site');
  if (!driftResult.ok) {
    const details = [
      ...driftResult.errors.map((error) => `error: ${error}`),
      ...driftResult.drifted.map(
        (drift) =>
          `drift: ${drift.document} <- ${drift.input} (expected ${drift.expected.slice(0, 12)}, got ${drift.actual.slice(0, 12)})`,
      ),
    ];
    throw new Error(
      `Release documentation drift check failed for ${releaseSourceRoot}; refusing to publish /docs:\n${details.join('\n')}`,
    );
  }

  const sourceDocs = resolve(releaseDist, 'docs/dev');
  const sourceIndex = await readFile(resolve(sourceDocs, 'index.html'), 'utf8');

  if (!sourceIndex.includes('Docs channel') || !sourceIndex.includes('Released')) {
    throw new Error(
      'Release documentation was not rendered in latest-channel mode; refusing to publish it as /docs.',
    );
  }
  if (releaseVersion && !sourceIndex.includes(releaseVersion)) {
    throw new Error(
      `Release documentation does not identify expected release ${releaseVersion}; refusing to compose mixed revisions.`,
    );
  }

  const targetDocs = resolve(targetDist, 'docs');
  await mkdir(targetDocs, { recursive: true });
  await cp(sourceDocs, targetDocs, { recursive: true, force: true });
  await rewritePromotedPageUrls(sourceDocs, targetDocs);

  // Release-rendered pages may reference asset hashes produced by that exact revision.
  await cp(resolve(releaseDist, '_astro'), resolve(targetDist, '_astro'), {
    recursive: true,
    force: false,
    errorOnExist: false,
  });
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) {
  const [releaseDist, targetDist, releaseVersion, releaseSourceRoot] = process.argv.slice(2);
  if (!releaseDist || !targetDist || !releaseVersion || !releaseSourceRoot) {
    console.error(
      'usage: node scripts/promote-release-docs.mjs <release-dist> <target-dist> <release-version> <release-source-root>',
    );
    process.exit(2);
  }
  await promoteReleaseDocs({ releaseDist, targetDist, releaseVersion, releaseSourceRoot });
}
