import { createHash } from 'node:crypto';
import { mkdtempSync, mkdirSync, writeFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { afterEach, describe, expect } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { assetDataFromImportMetadata } from '../../shared/project-schema/authoring-assets';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultExportProfile } from '../../shared/project-schema/authoring-export';
import { compileNativeFixture, invokeNativeCompiler, nativeIt } from './native-compiler-fixture';

const digest = (text: string) =>
  `sha256:${createHash('sha256').update(text).digest('hex')}` as const;
const roots: string[] = [];
afterEach(() => {
  for (const root of roots.splice(0)) rmSync(root, { recursive: true, force: true });
});

type PhysicalResult = {
  status: string;
  diagnostics?: { code: string; message: string }[];
  artifact?: {
    packageOptions: {
      fileEntries: { packagePath: string; expectedSha256: string }[];
      textEntries: { packagePath: string; text: string }[];
    };
  };
};

function fixture(contents: Record<string, string>) {
  const root = mkdtempSync(path.join(tmpdir(), 'nt-native-notices-'));
  roots.push(root);
  const project = createAuthoringProject({ name: 'Notices', version: '1.0.0', author: 'Tester' });
  project.rooms.start = { id: 'start', label: 'Start', data: defaultRoomData('Start') };
  project.entrypoint = { kind: 'room', id: 'start' };
  project.settings.distributionNotices = [
    { path: 'support/licenses/global.md', displayName: 'Project notice' },
  ];
  const sourceRevisions: Record<string, string> = {};
  const write = (relative: string, text: string) => {
    mkdirSync(path.dirname(path.join(root, relative)), { recursive: true });
    writeFileSync(path.join(root, relative), text);
    sourceRevisions[relative] = invokeNativeCompiler<string>('--source-revision', undefined, [
      path.join(root, relative),
    ]);
  };
  for (const id of ['included', 'excluded']) {
    const relative = `assets/images/${id}.png`;
    const data = assetDataFromImportMetadata({
      kind: 'image',
      projectRelativePath: relative,
      extension: '.png',
      imageMetadata: { width: 2, height: 2, hasAlpha: false, orientation: 1 },
    });
    data.attachments = [{ path: `support/licenses/${id}.txt`, purpose: 'distribution-notice' }];
    project.assets[id] = { id, label: id, data };
    write(relative, 'fixture image bytes');
  }
  // The default Project's Bootstrap module is file-backed and must be admitted too.
  write('scripts/bootstrap.lua', 'return {}\n');
  for (const [relative, text] of Object.entries(contents)) write(relative, text);
  const compiledProject = compileNativeFixture(project);
  const prepare = (ids: string[]) => {
    const assembly = invokeNativeCompiler<{
      status: string;
      artifact: unknown;
      diagnostics: unknown[];
    }>('--assemble-admitted-stdin', {
      project,
      compiledProject,
      referencedAssetIds: ids,
      profile: defaultExportProfile(project),
      materialEffectiveInputs: {},
      projectRoot: root,
    });
    expect(assembly.status, JSON.stringify(assembly.diagnostics)).toBe('prepared');
    return invokeNativeCompiler<PhysicalResult>('--prepare-physical-stdin', {
      artifact: assembly.artifact,
      project,
      projectRoot: root,
      sourceRevisions,
      materialEffectiveInputs: {},
    });
  };
  return { project, prepare, write };
}

function notices(result: PhysicalResult) {
  expect(result.status, JSON.stringify(result.diagnostics)).toBe('prepared');
  return result.artifact!.packageOptions.fileEntries.filter((entry) =>
    entry.packagePath.startsWith('licenses/'),
  );
}
function blocked(result: PhysicalResult) {
  expect(result.status, JSON.stringify(result)).toBe('blocked');
  expect(result.artifact).toBeUndefined();
  expect(
    result.diagnostics?.some(
      (item) =>
        item.code.startsWith('runtime-artifact.physical-source.') ||
        item.code === 'runtime-package.distribution-notice.invalid',
    ),
  ).toBe(true);
}

describe('native Project distribution notice inventory', () => {
  nativeIt('selects the physical Asset closure and preserves distinct paths and bytes', () => {
    const contents = {
      'support/licenses/global.md': '# literal markdown\r\n',
      'support/licenses/included.txt': 'identical',
      'support/licenses/excluded.txt': 'identical',
    };
    const { project, prepare } = fixture(contents);
    project.assets.included!.data.attachments!.push({
      path: 'support/licenses/global.md',
      purpose: 'distribution-notice',
    });
    const result = prepare(['included']);
    expect(notices(result).map(({ packagePath }) => packagePath)).toEqual([
      'licenses/support/licenses/global.md',
      'licenses/support/licenses/included.txt',
    ]);
    const index = result.artifact!.packageOptions.textEntries.find(
      (item) => item.packagePath === 'licenses/index.json',
    )!;
    expect(JSON.parse(index.text).notices).toEqual([
      {
        path: 'licenses/support/licenses/global.md',
        source: 'support/licenses/global.md',
        displayName: 'Project notice',
        contentHash: digest(contents['support/licenses/global.md']),
      },
      {
        path: 'licenses/support/licenses/included.txt',
        source: 'support/licenses/included.txt',
        displayName: 'included.txt',
        contentHash: digest('identical'),
      },
    ]);
    project.settings.distributionNotices.push({ path: 'support/licenses/included.txt' });
    const both = notices(prepare(['included', 'excluded']));
    expect(both.map((entry) => entry.packagePath)).toEqual([
      'licenses/support/licenses/excluded.txt',
      'licenses/support/licenses/global.md',
      'licenses/support/licenses/included.txt',
    ]);
    expect(both[0]!.expectedSha256).toBe(both[2]!.expectedSha256);
  });

  nativeIt(
    'rejects conflicting explicit names without depending on a discarded Asset notice',
    () => {
      const { project, prepare } = fixture({ 'support/licenses/global.md': 'notice' });
      expect(notices(prepare([])).map((entry) => entry.packagePath)).toEqual([
        'licenses/support/licenses/global.md',
      ]);
      project.assets.included!.data.attachments = [
        {
          path: 'support/licenses/global.md',
          purpose: 'distribution-notice',
          displayName: 'Conflicting name',
        },
      ];
      const result = prepare(['included']);
      blocked(result);
      expect(result.diagnostics?.[0]?.message).toMatch(/Conflicting/);
    },
  );

  nativeIt('blocks missing, unsafe, oversized, control-containing and empty notices', () => {
    const { project, prepare, write } = fixture({ 'support/licenses/global.md': 'valid' });
    blocked(prepare(['included']));
    project.settings.distributionNotices = [{ path: '../escaped.txt' }];
    blocked(prepare([]));
    project.settings.distributionNotices = [{ path: 'support/licenses/global.md' }];
    for (const text of ['x'.repeat(1024 * 1024 + 1), 'hi\u0000there', '']) {
      write('support/licenses/global.md', text);
      blocked(prepare([]));
    }
  });

  nativeIt('rejects an index larger than the canonical runtime notice limit', () => {
    const { project, prepare } = fixture({});
    project.settings.distributionNotices = Array.from({ length: 513 }, (_, index) => ({
      path: `support/licenses/notice-${index}.txt`,
    }));
    const result = prepare([]);
    blocked(result);
    expect(result.diagnostics?.[0]?.message).toMatch(/512-entry/);
  });
});
