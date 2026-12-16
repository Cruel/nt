import { execFileSync, spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import {
  chmodSync,
  cpSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  rmSync,
  writeFileSync,
} from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { afterEach, describe, expect, it } from 'vite-plus/test';

const generator = path.resolve(process.cwd(), '../cmake/generate-player-template-metadata.mjs');
const rules = JSON.parse(
  readFileSync(path.resolve(process.cwd(), '../cmake/player-license-sources.json'), 'utf8'),
) as {
  vcpkgRuntimeRoots: string[];
  vcpkgLinuxRoots: string[];
  vcpkgNativeRoots: string[];
  fetched: Record<
    string,
    {
      player?: boolean;
      requiresOzz?: boolean;
      version?: string;
      paths?: string[];
      evidence?: string;
      components?: Array<{ name: string; paths: string[] }>;
    }
  >;
  emscriptenPorts: Record<string, { versionPattern: string; paths: string[] }>;
};
const roots: string[] = [];
const hash = (data: Buffer | string) => createHash('sha256').update(data).digest('hex');

afterEach(() => {
  while (roots.length) rmSync(roots.pop()!, { force: true, recursive: true });
});

function directory() {
  const root = mkdtempSync(path.join(os.tmpdir(), 'nt-player-license-generator-'));
  roots.push(root);
  return root;
}

function write(root: string, relative: string, bytes: Buffer | string) {
  const file = path.join(root, relative);
  mkdirSync(path.dirname(file), { recursive: true });
  writeFileSync(file, bytes);
}

function generate(root: string, android = false, env = process.env) {
  const build = path.join(root, 'build');
  const stage = path.join(root, 'stage');
  mkdirSync(stage, { recursive: true });
  const result = spawnSync(
    process.execPath,
    [
      existsSync(path.join(root, 'repository/cmake/generate-player-template-metadata.mjs'))
        ? path.join(root, 'repository/cmake/generate-player-template-metadata.mjs')
        : generator,
      path.join(build, 'vcpkg_installed'),
      stage,
      'v0.1.0',
      build,
      ...(android ? ['--android'] : []),
    ],
    { encoding: 'utf8', env },
  );
  return { result, stage };
}

function pinDownloadedSource(root: string, name: string, version: string, downloadName?: string) {
  const build = path.join(root, 'build');
  const source = path.join(build, '_deps', `${name}-src`);
  const prefix = path.join(build, '_deps', `${name}-subbuild`, `${name}-populate-prefix`, 'src');
  mkdirSync(prefix, { recursive: true });
  const archiveName = downloadName ?? `${name}-${version}.tar.gz`;
  const archive = path.join(prefix, archiveName);
  execFileSync('tar', ['-czf', archive, '-C', source, '.']);
  const url = downloadName
    ? 'https://fixture.invalid/tar.gz/pinned-commit'
    : `https://fixture.invalid/${archiveName}`;
  const checksum = hash(readFileSync(archive));
  write(
    root,
    `repository/cmake/${name}.cmake`,
    `FetchContent_Declare(\n  ${name}\n${downloadName ? `  # Pinned ${name} ${version}\n` : ''}  URL ${url}\n  URL_HASH SHA256=${checksum}\n${downloadName ? `  DOWNLOAD_NAME ${downloadName}\n` : ''})\n`,
  );
  write(
    prefix,
    `${name}-populate-stamp/${name}-populate-urlinfo.txt`,
    `method=url\nsource_dir=${source}\nurl(s)=${url}\nhash=SHA256=${checksum}\n`,
  );
}

function webFixture() {
  const root = directory();
  const build = path.join(root, 'build');
  const emsdk = path.join(root, 'emsdk');
  const repository = path.join(root, 'repository');
  mkdirSync(path.join(repository, 'cmake'), { recursive: true });
  cpSync(generator, path.join(repository, 'cmake/generate-player-template-metadata.mjs'), {
    recursive: true,
  });
  cpSync(
    path.resolve(process.cwd(), '../cmake/player-license-sources.json'),
    path.join(repository, 'cmake/player-license-sources.json'),
  );
  cpSync(
    path.resolve(process.cwd(), '../cmake/licenses'),
    path.join(repository, 'cmake/licenses'),
    { recursive: true },
  );
  write(repository, 'CMakeLists.txt', '');
  write(repository, 'engine/CMakeLists.txt', '');
  write(repository, 'cmake/NovelTeaBgfxVersion.cmake', '');
  write(
    repository,
    'engine/assets/system/fonts/LiberationSans.ttf',
    readFileSync(path.resolve(process.cwd(), '../engine/assets/system/fonts/LiberationSans.ttf')),
  );
  write(
    build,
    'CMakeCache.txt',
    `EMSDK:PATH=${emsdk}\nCMAKE_TOOLCHAIN_FILE:FILEPATH=${emsdk}/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake\n`,
  );
  write(
    build,
    'runtime-assets/system/fonts/LiberationSans.ttf',
    readFileSync(path.resolve(process.cwd(), '../engine/assets/system/fonts/LiberationSans.ttf')),
  );
  const licenseBytes = Buffer.from('MIT License\r\nCopyright \xc2\xa9 Test\r\n', 'utf8');
  for (const [name, rule] of Object.entries(rules.fetched)) {
    if (rule.player === false || rule.requiresOzz) continue;
    const sourceRoot = path.join(build, '_deps', `${name}-src`);
    mkdirSync(sourceRoot, { recursive: true });
    for (const relative of rule.paths ??
      rule.components?.flatMap((part) => part.paths) ?? ['LICENSE']) {
      if (relative.startsWith('@repo/')) continue;
      write(sourceRoot, relative, licenseBytes);
    }
    if (rule.evidence)
      write(sourceRoot, rule.evidence, 'Permission is hereby granted; Lua.org, PUC-Rio');
    if (!rule.version) {
      execFileSync('git', ['init', '-q', sourceRoot]);
      execFileSync('git', ['-C', sourceRoot, 'config', 'core.autocrlf', 'false']);
      execFileSync('git', [
        '-C',
        sourceRoot,
        '-c',
        'user.name=Fixture',
        '-c',
        'user.email=fixture@example.test',
        'add',
        '.',
      ]);
      execFileSync('git', [
        '-C',
        sourceRoot,
        '-c',
        'user.name=Fixture',
        '-c',
        'user.email=fixture@example.test',
        'commit',
        '-qm',
        'pinned test revision',
      ]);
      const revision = execFileSync('git', ['-C', sourceRoot, 'rev-parse', 'HEAD'], {
        encoding: 'utf8',
      }).trim();
      write(
        repository,
        `cmake/${name}.cmake`,
        `FetchContent_Declare(\n  ${name}\n  GIT_TAG ${revision}\n)\n`,
      );
      write(
        build,
        `_deps/${name}-subbuild/${name}-populate-prefix/src/${name}-populate-stamp/${name}-populate-gitinfo.txt`,
        `method=git\nsource_dir=${sourceRoot}\n`,
      );
    } else {
      pinDownloadedSource(root, name, rule.version);
    }
  }
  write(
    build,
    '_deps/rmlui_bgfx-src/CMakeLists.txt',
    '# Player integration: no separate library license',
  );
  write(build, '_deps/noveltea_cgltf-src/LICENSE', 'Host-only Model importer');
  write(build, '_deps/ozz-src/LICENSE.md', licenseBytes);
  write(build, '_deps/imgui-src/LICENSE.txt', 'MIT License\nExcluded host-only code\n');
  for (const [name, rule] of Object.entries(rules.emscriptenPorts)) {
    const directoryName = (
      {
        sdl3: 'SDL-release-3.4.2',
        freetype: 'freetype-VER-2-13-3',
        libpng: 'libpng-1.6.58',
        zlib: 'zlib-1.3.2',
      } as Record<string, string>
    )[name];
    for (const license of rule.paths) {
      write(
        emsdk,
        `upstream/emscripten/cache/ports/${name}/${directoryName}/${license}`,
        licenseBytes,
      );
    }
  }
  return { root, build, emsdk, licenseBytes };
}

function androidFixture() {
  const fixture = webFixture();
  write(fixture.build, 'CMakeCache.txt', '');
  // Keep the Linux NVDEC/libva source trees present to prove Android
  // metadata ignores desktop-only fetches without weakening its inventory.
  const stage = path.join(fixture.root, 'stage');
  const sdlAar = 'source/android/app/libs/SDL3-3.4.10.aar';
  const prefabRoot = path.join(fixture.root, 'sdl-prefab');
  write(prefabRoot, 'prefab/prefab.json', JSON.stringify({ name: 'SDL3', version: '3.4.10' }));
  mkdirSync(path.dirname(path.join(stage, sdlAar)), { recursive: true });
  execFileSync('zip', ['-q', path.join(stage, sdlAar), 'prefab/prefab.json'], {
    cwd: prefabRoot,
  });
  write(
    stage,
    'source/android/prebuilt-system/fonts/LiberationSans.ttf',
    readFileSync(path.resolve(process.cwd(), '../engine/assets/system/fonts/LiberationSans.ttf')),
  );
  write(stage, 'source/android/prebuilt-native/x86_64/libSDL3.so', 'sdl native fixture');
  write(stage, 'source/android/prebuilt-native/x86_64/libnoveltea-player.so', 'player fixture');
  return { ...fixture, stage };
}

function getIndex(stage: string) {
  return JSON.parse(readFileSync(path.join(stage, 'licenses/index.json'), 'utf8')) as {
    components: Array<{
      component: string;
      version: string;
      files: Array<{
        path: string;
        size: number;
        sha256: string;
      }>;
    }>;
  };
}

describe('resolved player-template license generation', () => {
  it('attests an extensionless jsoncons source URL using its explicit download name', () => {
    const fixture = webFixture();
    const name = 'noveltea_jsoncons';
    const version = rules.fetched[name]!.version!;
    const archiveName = `jsoncons-${version}.tar.gz`;
    pinDownloadedSource(fixture.root, name, version, archiveName);
    const { result, stage } = generate(fixture.root);
    expect(result.status, result.stderr).toBe(0);
    expect(getIndex(stage).components.find((item) => item.component === 'jsoncons')?.version).toBe(
      version,
    );
    write(fixture.build, `_deps/${name}-src/LICENSE`, 'Modified jsoncons license');
    expect(generate(fixture.root).result.stderr).toContain('modified license bytes');
  });

  it.skipIf(process.platform === 'win32')(
    'attests a FreeType release pinned to a peeled Git commit',
    () => {
      const fixture = androidFixture();
      const source = path.join(fixture.build, '_deps/freetype-src');
      execFileSync('git', ['init', '-q', source]);
      execFileSync('git', ['-C', source, 'add', '.']);
      execFileSync('git', [
        '-C',
        source,
        '-c',
        'user.name=Fixture',
        '-c',
        'user.email=fixture@example.test',
        'commit',
        '-qm',
        'FreeType release fixture',
      ]);
      const revision = execFileSync('git', ['-C', source, 'rev-parse', 'HEAD'], {
        encoding: 'utf8',
      }).trim();
      const recipe = `FetchContent_Declare(\n  freetype\n  # Pinned FreeType ${rules.fetched.freetype.version} (peeled annotated tag)\n  GIT_TAG ${revision}\n)\n`;
      write(fixture.root, 'repository/cmake/freetype.cmake', recipe);
      write(
        fixture.build,
        '_deps/freetype-subbuild/freetype-populate-prefix/src/freetype-populate-stamp/freetype-populate-gitinfo.txt',
        `method=git\nsource_dir=${source}\n`,
      );
      const accepted = generate(fixture.root, true);
      expect(accepted.result.status, accepted.result.stderr).toBe(0);
      write(
        fixture.root,
        'repository/cmake/freetype.cmake',
        recipe.replace(/# Pinned[^\n]+/, '# Unversioned commit'),
      );
      expect(generate(fixture.root, true).result.stderr).toContain('Stale license version pin');
      write(
        fixture.root,
        'repository/cmake/freetype.cmake',
        recipe.replace(revision, '0'.repeat(40)),
      );
      expect(generate(fixture.root, true).result.stderr).toContain('not its FetchContent pin');
    },
  );

  it.skipIf(process.platform === 'win32')(
    'resolves deterministic Android ABI/flavor notices for the fetched and packaged dependency closure',
    () => {
      const fixture = androidFixture();
      const first = generate(fixture.root, true);
      expect(first.result.status, first.result.stderr).toBe(0);
      const index = getIndex(first.stage);
      const names = index.components.map((item) => item.component);
      for (const name of ['SDL3', 'bgfx', 'bx', 'bimg', 'freetype', 'lua', 'Liberation Sans'])
        expect(names).toContain(name);
      expect(names).not.toContain('imgui');
      expect(names).not.toContain('rmlui_bgfx');
      expect(names).not.toContain('nv-codec-headers');
      expect(names).not.toContain('libva (headers)');
      expect(names).not.toContain('ozz-animation');
      expect(names).not.toContain('noveltea_cgltf');
      const sdl = index.components.find((item) => item.component === 'SDL3')!;
      expect(sdl.version).toBe('3.4.10');
      expect(readFileSync(path.join(first.stage, sdl.files[0]!.path))).toEqual(
        readFileSync(path.resolve(process.cwd(), '../cmake/licenses/sdl3-3.4.10-LICENSE.txt')),
      );
      const firstIndex = readFileSync(path.join(first.stage, 'licenses/index.json'));
      const firstSbom = readFileSync(path.join(first.stage, 'SBOM.cdx.json'));
      const second = generate(fixture.root, true);
      expect(second.result.status, second.result.stderr).toBe(0);
      expect(readFileSync(path.join(second.stage, 'licenses/index.json'))).toEqual(firstIndex);
      expect(readFileSync(path.join(second.stage, 'SBOM.cdx.json'))).toEqual(firstSbom);
      expect(
        JSON.parse(firstSbom.toString()).components.map((item: { name: string }) => item.name),
      ).toEqual(names);
    },
  );

  it.skipIf(process.platform === 'win32')(
    'rejects missing composite licenses and unmapped Android native or Java dependencies',
    () => {
      const fixture = androidFixture();
      expect(generate(fixture.root, true).result.status).toBe(0);
      const bimgLicense = path.join(fixture.build, '_deps/bgfx.cmake-src/bimg/LICENSE');
      rmSync(bimgLicense);
      expect(generate(fixture.root, true).result.stderr).toContain(
        'Required bimg license source missing',
      );
      writeFileSync(bimgLicense, fixture.licenseBytes);
      write(fixture.stage, 'source/android/prebuilt-native/x86_64/libunknown.so', 'unmapped');
      expect(generate(fixture.root, true).result.stderr).toContain(
        'Unmapped shipped Android native library',
      );
      rmSync(path.join(fixture.stage, 'source/android/prebuilt-native/x86_64/libunknown.so'));
      write(fixture.stage, 'source/android/app/libs/another-runtime.jar', 'unmapped');
      expect(generate(fixture.root, true).result.stderr).toContain(
        'Unmapped Android Java/AAR dependency',
      );
    },
  );
  it('produces byte-preserved, named composite notices and deterministic SBOM/index files', () => {
    const fixture = webFixture();
    const first = generate(fixture.root);
    expect(first.result.status, first.result.stderr).toBe(0);
    const index = getIndex(first.stage);
    for (const name of ['bgfx', 'bx', 'bimg', 'lua', 'Liberation Sans', 'freetype'])
      expect(index.components.some((item) => item.component === name)).toBe(true);
    expect(index.components.some((item) => item.component === 'imgui')).toBe(false);
    expect(index.components.some((item) => item.component === 'rmlui_bgfx')).toBe(false);
    expect(index.components.some((item) => item.component === 'noveltea_cgltf')).toBe(false);
    expect(index.components.some((item) => item.component === 'ozz-animation')).toBe(false);
    const bgfx = index.components.find((item) => item.component === 'bgfx')!;
    expect(readFileSync(path.join(first.stage, bgfx.files[0]!.path))).toEqual(fixture.licenseBytes);
    expect(bgfx.files[0]!.sha256).toBe(hash(fixture.licenseBytes));
    const indexBytes = readFileSync(path.join(first.stage, 'licenses/index.json'));
    const sbomBytes = readFileSync(path.join(first.stage, 'SBOM.cdx.json'));
    const second = generate(fixture.root);
    expect(second.result.status, second.result.stderr).toBe(0);
    expect(readFileSync(path.join(second.stage, 'licenses/index.json'))).toEqual(indexBytes);
    expect(readFileSync(path.join(second.stage, 'SBOM.cdx.json'))).toEqual(sbomBytes);
    expect(
      JSON.parse(sbomBytes.toString()).components.map((item: { name: string }) => item.name),
    ).toEqual(index.components.map((item) => item.component));
  });

  it('includes Dear ImGui notices only for devtools-enabled Web player builds', () => {
    const fixture = webFixture();
    const existing = readFileSync(path.join(fixture.build, 'CMakeCache.txt'), 'utf8');
    write(fixture.build, 'CMakeCache.txt', `${existing}NOVELTEA_ENABLE_DEVTOOLS:BOOL=ON\n`);
    // The standard-fixture case deliberately mutates ImGui's otherwise unused notice.
    // Re-pin that fixture source before validating the developer player closure.
    pinDownloadedSource(fixture.root, 'imgui', '1.92.8-docking');
    const { result, stage } = generate(fixture.root);
    expect(result.status, result.stderr).toBe(0);
    const imgui = getIndex(stage).components.find((item) => item.component === 'imgui');
    expect(imgui).toBeDefined();
    expect(imgui?.files).toHaveLength(1);
    expect(readFileSync(path.join(stage, imgui!.files[0]!.path), 'utf8')).toContain('MIT License');
  });

  it.each(process.platform === 'win32' ? [false] : [false, true])(
    'includes attested Ozz notices only when the evaluator is enabled (Android: %s)',
    (android) => {
      const fixture = android ? androidFixture() : webFixture();
      const cache = readFileSync(path.join(fixture.build, 'CMakeCache.txt'), 'utf8');
      write(fixture.build, 'CMakeCache.txt', `${cache}NOVELTEA_ENABLE_OZZ_ANIMATION:BOOL=ON\n`);
      pinDownloadedSource(fixture.root, 'ozz', '0.17.0');
      const { result, stage } = generate(fixture.root, android);
      expect(result.status, result.stderr).toBe(0);
      const ozz = getIndex(stage).components.find((item) => item.component === 'ozz-animation');
      expect(ozz?.version).toBe('0.17.0');
      expect(ozz?.files).toHaveLength(1);
      expect(readFileSync(path.join(stage, ozz!.files[0]!.path))).toEqual(fixture.licenseBytes);
      write(fixture.build, '_deps/ozz-src/LICENSE.md', 'Modified Ozz license');
      expect(generate(fixture.root, android).result.stderr).toContain('modified license bytes');
      rmSync(path.join(fixture.build, '_deps/ozz-src'), { recursive: true });
      expect(generate(fixture.root, android).result.stderr).toContain(
        'Missing enabled Ozz runtime source dependency',
      );
    },
  );

  it('fails if composite license text is missing or replaced by a placeholder', () => {
    const fixture = webFixture();
    const target = path.join(fixture.build, '_deps/bgfx.cmake-src/bimg/LICENSE');
    rmSync(target);
    expect(generate(fixture.root).result.stderr).toContain('Required bimg license source missing');
    writeFileSync(target, 'No dependency notice file was found in the resolved source tree.');
    pinDownloadedSource(fixture.root, 'bgfx.cmake', rules.fetched['bgfx.cmake']!.version!);
    expect(generate(fixture.root).result.stderr).toContain('placeholder text');
  });

  it('rejects notices the runtime reader cannot display while retaining upstream form-feed bytes', () => {
    const fixture = webFixture();
    const source = path.join(fixture.build, '_deps/bgfx.cmake-src/bimg/LICENSE');
    writeFileSync(source, `License\n${'x'.repeat(1024 * 1024)}`);
    pinDownloadedSource(fixture.root, 'bgfx.cmake', rules.fetched['bgfx.cmake']!.version!);
    expect(generate(fixture.root).result.stderr).toContain('empty or placeholder text');

    writeFileSync(source, 'License\u0085invalid control');
    pinDownloadedSource(fixture.root, 'bgfx.cmake', rules.fetched['bgfx.cmake']!.version!);
    expect(generate(fixture.root).result.stderr).toContain('empty or placeholder text');

    const original = 'License\fPage two\n';
    writeFileSync(source, original);
    pinDownloadedSource(fixture.root, 'bgfx.cmake', rules.fetched['bgfx.cmake']!.version!);
    const output = generate(fixture.root);
    expect(output.result.status, output.result.stderr).toBe(0);
    const component = getIndex(output.stage).components.find((item) => item.component === 'bimg')!;
    expect(readFileSync(path.join(output.stage, component.files[0]!.path), 'utf8')).toBe(original);
  });

  it.skipIf(process.platform === 'win32')(
    'accepts CRLF-delimited tar listings without weakening license-byte verification',
    () => {
      const fixture = webFixture();
      const bin = path.join(fixture.root, 'bin');
      const fakeTar = path.join(bin, 'tar');
      write(
        bin,
        'tar',
        String.raw`#!/usr/bin/env node
const { spawnSync } = require('node:child_process');
const result = spawnSync(process.env.NT_REAL_TAR, process.argv.slice(2));
if (result.stdout) {
  const bytes = process.argv[2] === '-tf'
    ? Buffer.from(result.stdout.toString('utf8').replace(/\r?\n/g, '\r\n'))
    : result.stdout;
  process.stdout.write(bytes);
}
if (result.stderr) process.stderr.write(result.stderr);
process.exit(result.status ?? 1);
`,
      );
      chmodSync(fakeTar, 0o755);
      const env = {
        ...process.env,
        PATH: `${bin}${path.delimiter}${process.env.PATH ?? ''}`,
        NT_REAL_TAR: execFileSync('which', ['tar'], { encoding: 'utf8' }).trim(),
      };
      const first = generate(fixture.root, false, env);
      expect(first.result.status, first.result.stderr).toBe(0);
      write(fixture.build, '_deps/bgfx.cmake-src/bimg/LICENSE', 'Modified license text\n');
      expect(generate(fixture.root, false, env).result.stderr).toContain('modified license bytes');
    },
  );

  it('accepts a relocated configured FetchContent build root but rejects unrelated source paths', () => {
    const fixture = webFixture();
    const name = 'bgfx.cmake';
    const buildRoot = '/workspace/build/linux-release';
    const metadata = path.join(
      fixture.build,
      `_deps/${name}-subbuild/${name}-populate-prefix/src/${name}-populate-stamp/${name}-populate-urlinfo.txt`,
    );
    const original = readFileSync(metadata, 'utf8');
    const source = path.join(fixture.build, '_deps', `${name}-src`);
    write(
      fixture.build,
      'CMakeCache.txt',
      readFileSync(path.join(fixture.build, 'CMakeCache.txt'), 'utf8') +
        `CMAKE_CACHEFILE_DIR:INTERNAL=${buildRoot}\n`,
    );
    const relocated = original.replace(
      `source_dir=${source}`,
      `source_dir=${buildRoot}/_deps/${name}-src`,
    );
    writeFileSync(metadata, relocated);
    const accepted = generate(fixture.root);
    expect(accepted.result.status, accepted.result.stderr).toBe(0);
    writeFileSync(metadata, relocated.replace(`${name}-src`, `${name}-wrong-src`));
    expect(generate(fixture.root).result.stderr).toContain('source path mismatch');
    writeFileSync(metadata, relocated);
    write(
      fixture.build,
      'CMakeCache.txt',
      readFileSync(path.join(fixture.build, 'CMakeCache.txt'), 'utf8').replace(
        `CMAKE_CACHEFILE_DIR:INTERNAL=${buildRoot}\n`,
        '',
      ),
    );
    expect(generate(fixture.root).result.stderr).toContain('source path mismatch');
  });

  it('accepts Windows Git CRLF checkout conversion without accepting modified license content', () => {
    const fixture = webFixture();
    const source = path.join(fixture.build, '_deps/sol2-src');
    const license = path.join(source, 'LICENSE.txt');
    execFileSync('git', ['-C', source, 'config', 'core.autocrlf', 'true']);
    execFileSync('git', ['-C', source, 'add', '--renormalize', 'LICENSE.txt']);
    execFileSync('git', [
      '-C',
      source,
      '-c',
      'user.name=Fixture',
      '-c',
      'user.email=fixture@example.test',
      'commit',
      '-qm',
      'Normalize pinned license text',
    ]);
    const revision = execFileSync('git', ['-C', source, 'rev-parse', 'HEAD'], {
      encoding: 'utf8',
    }).trim();
    write(
      fixture.root,
      'repository/cmake/sol2.cmake',
      `FetchContent_Declare(\n  sol2\n  GIT_TAG ${revision}\n)\n`,
    );
    const checkedOut = readFileSync(license);
    const canonical = execFileSync('git', ['-C', source, 'show', 'HEAD:LICENSE.txt']);
    expect(checkedOut).not.toEqual(canonical);
    const accepted = generate(fixture.root);
    expect(accepted.result.status, accepted.result.stderr).toBe(0);
    const notice = getIndex(accepted.stage).components.find(
      (component) => component.component === 'sol2',
    );
    expect(notice).toBeDefined();
    expect(readFileSync(path.join(accepted.stage, notice!.files[0]!.path))).toEqual(checkedOut);
    writeFileSync(license, checkedOut.toString('utf8').replace('MIT License', 'Tampered License'));
    expect(generate(fixture.root).result.stderr).toContain('modified license bytes');
  });

  it('attests shared pinned source archives and rejects unrelated local paths or changed bytes', () => {
    const fixture = webFixture();
    const name = 'bgfx.cmake';
    const prefix = path.join(fixture.build, `_deps/${name}-subbuild/${name}-populate-prefix/src`);
    const metadata = path.join(prefix, `${name}-populate-stamp/${name}-populate-urlinfo.txt`);
    const originalMetadata = readFileSync(metadata, 'utf8');
    const archive = path.join(prefix, `${name}-${rules.fetched[name]!.version!}.tar.gz`);
    const archiveBytes = readFileSync(archive);
    const cache = path.join(fixture.root, 'source-cache');
    const cached = path.join(cache, 'dependencies/source-archive', 'a'.repeat(64), 'source.tar.gz');
    write(path.dirname(cached), 'source.tar.gz', archiveBytes);
    write(
      fixture.build,
      'CMakeCache.txt',
      readFileSync(path.join(fixture.build, 'CMakeCache.txt'), 'utf8') +
        `NOVELTEA_BUILD_CACHE_ROOT:PATH=${cache}\n`,
    );
    writeFileSync(metadata, originalMetadata.replace(/^url\(s\)=.+$/m, `url(s)=${cached}`));
    rmSync(archive);
    const accepted = generate(fixture.root);
    expect(accepted.result.status, accepted.result.stderr).toBe(0);
    writeFileSync(cached, 'corrupted');
    expect(generate(fixture.root).result.stderr).toContain('archive checksum mismatch');
    writeFileSync(cached, archiveBytes);
    writeFileSync(metadata, originalMetadata.replace(/^url\(s\)=.+$/m, `url(s)=${archive}`));
    expect(generate(fixture.root).result.stderr).toContain('disagrees with CMake URL/hash pin');
  });

  it('rejects missing download metadata, mismatched pins, corrupt archives, and modified extracted notices', () => {
    const fixture = webFixture();
    const prefix = path.join(
      fixture.build,
      '_deps/bgfx.cmake-subbuild/bgfx.cmake-populate-prefix/src',
    );
    const metadata = path.join(prefix, 'bgfx.cmake-populate-stamp/bgfx.cmake-populate-urlinfo.txt');
    const originalMetadata = readFileSync(metadata, 'utf8');
    rmSync(metadata);
    expect(generate(fixture.root).result.stderr).toContain(
      'Missing resolved FetchContent download metadata',
    );
    writeFileSync(
      metadata,
      originalMetadata.replace(/hash=SHA256=[a-f0-9]+/, `hash=SHA256=${'0'.repeat(64)}`),
    );
    expect(generate(fixture.root).result.stderr).toContain('disagrees with CMake URL/hash pin');
    writeFileSync(metadata, originalMetadata);
    const archive = path.join(prefix, `bgfx.cmake-${rules.fetched['bgfx.cmake']!.version!}.tar.gz`);
    const originalArchive = readFileSync(archive);
    writeFileSync(archive, 'corrupt archive');
    expect(generate(fixture.root).result.stderr).toContain('archive checksum mismatch');
    writeFileSync(archive, originalArchive);
    write(fixture.build, '_deps/bgfx.cmake-src/bimg/LICENSE', 'MIT License\nModified notice\n');
    expect(generate(fixture.root).result.stderr).toContain('modified license bytes');
  });

  it('attests the same pinned source through direct and cached archive resolution', () => {
    const fixture = webFixture();
    const version = rules.fetched['bgfx.cmake']!.version!;
    const prefix = path.join(
      fixture.build,
      '_deps/bgfx.cmake-subbuild/bgfx.cmake-populate-prefix/src',
    );
    const metadata = path.join(prefix, 'bgfx.cmake-populate-stamp/bgfx.cmake-populate-urlinfo.txt');
    const original = readFileSync(metadata, 'utf8');
    const archive = path.join(prefix, `bgfx.cmake-${version}.tar.gz`);
    const bytes = readFileSync(archive);
    const checksum = hash(bytes);
    const recipe =
      `set(NOVELTEA_BGFX_VERSION "${version}")\n` +
      `set(NOVELTEA_BGFX_ARCHIVE_SHA256 "${checksum}")\n` +
      'noveltea_cached_source(source-archive\n' +
      '  "https://fixture.invalid/bgfx.cmake-${NOVELTEA_BGFX_VERSION}.tar.gz"\n' +
      '  "${NOVELTEA_BGFX_ARCHIVE_SHA256}" _noveltea_bgfx_archive)\n' +
      'FetchContent_Declare(\n  bgfx.cmake\n  URL "${_noveltea_bgfx_archive}"\n' +
      '  URL_HASH SHA256=${NOVELTEA_BGFX_ARCHIVE_SHA256}\n)\n';
    write(fixture.root, 'repository/cmake/bgfx.cmake.cmake', recipe);
    const direct = generate(fixture.root);
    expect(direct.result.status, direct.result.stderr).toBe(0);
    const directIndex = getIndex(direct.stage);

    const cache = path.join(fixture.root, 'cache');
    const cached = path.join(cache, 'dependencies/source-archive', 'a'.repeat(64), 'source.tar.gz');
    write(cache, path.relative(cache, cached), bytes);
    writeFileSync(metadata, original.replace(/^url\(s\)=.+$/m, `url(s)=${cached}`));
    const cacheFile = path.join(fixture.build, 'CMakeCache.txt');
    writeFileSync(
      cacheFile,
      readFileSync(cacheFile, 'utf8') + `NOVELTEA_BUILD_CACHE_ROOT:PATH=${cache}\n`,
    );
    const resolved = generate(fixture.root);
    expect(resolved.result.status, resolved.result.stderr).toBe(0);
    expect(getIndex(resolved.stage)).toEqual(directIndex);

    writeFileSync(cached, 'corrupt cached archive');
    expect(generate(fixture.root).result.stderr).toContain('archive checksum mismatch');
    writeFileSync(cached, bytes);
    write(
      fixture.root,
      'repository/cmake/bgfx.cmake.cmake',
      recipe.replace(
        '"${NOVELTEA_BGFX_ARCHIVE_SHA256}" _noveltea_bgfx_archive',
        `"${'0'.repeat(64)}" _noveltea_bgfx_archive`,
      ),
    );
    expect(generate(fixture.root).result.stderr).toContain('Cached source declaration disagrees');
  });

  it('retains explicit version annotations for immutable commit archive URLs', () => {
    const fixture = webFixture();
    const version = rules.fetched['bgfx.cmake']!.version!;
    const prefix = path.join(
      fixture.build,
      '_deps/bgfx.cmake-subbuild/bgfx.cmake-populate-prefix/src',
    );
    const name = `bgfx.cmake-${version}.tar.gz`;
    const commitArchive = `${'a'.repeat(40)}.tar.gz`;
    const declaration = path.join(fixture.root, 'repository/cmake/bgfx.cmake.cmake');
    const metadata = path.join(prefix, 'bgfx.cmake-populate-stamp/bgfx.cmake-populate-urlinfo.txt');
    const recipe = readFileSync(declaration, 'utf8').replaceAll(name, commitArchive);
    writeFileSync(metadata, readFileSync(metadata, 'utf8').replaceAll(name, commitArchive));
    write(prefix, commitArchive, readFileSync(path.join(prefix, name)));
    writeFileSync(declaration, recipe);
    expect(generate(fixture.root).result.stderr).toContain('Stale license version pin');
    writeFileSync(declaration, recipe.replace('  URL ', `  # Pinned bgfx ${version}\n  URL `));
    const result = generate(fixture.root).result;
    expect(result.status, result.stderr).toBe(0);
  });

  it('rejects a Git source moved away from its pin or carrying modified notice bytes', () => {
    const fixture = webFixture();
    const source = path.join(fixture.build, '_deps/sol2-src');
    write(source, 'LICENSE.txt', 'MIT License\nModified notice\n');
    expect(generate(fixture.root).result.stderr).toContain('modified license bytes');
    execFileSync('git', ['-C', source, 'add', '.']);
    execFileSync('git', [
      '-C',
      source,
      '-c',
      'user.name=Fixture',
      '-c',
      'user.email=fixture@example.test',
      'commit',
      '-qm',
      'unpinned revision',
    ]);
    expect(generate(fixture.root).result.stderr).toContain('not its FetchContent pin');
  });

  it('fails if Emscripten port version resolution is ambiguous', () => {
    const fixture = webFixture();
    write(
      fixture.emsdk,
      'upstream/emscripten/cache/ports/sdl3/SDL-release-3.5.0/LICENSE.txt',
      'MIT License',
    );
    expect(generate(fixture.root).result.stderr).toContain('Ambiguous Emscripten port sdl3');
  });

  it('uses installed target-vcpkg copyright text and omits host-only tools and tests', () => {
    const root = directory();
    const build = path.join(root, 'build');
    const target = 'x64-linux-noveltea';
    write(build, 'CMakeCache.txt', `VCPKG_TARGET_TRIPLET:STRING=${target}\n`);
    const bundledFont = readFileSync(
      path.resolve(process.cwd(), '../engine/assets/system/fonts/LiberationSans.ttf'),
    );
    write(build, 'runtime-assets/system/fonts/LiberationSans.ttf', bundledFont);
    const packagedFont = 'stage/assets/system/fonts/LiberationSans.ttf';
    write(root, packagedFont, bundledFont);
    const installed = [
      ...rules.vcpkgRuntimeRoots,
      ...rules.vcpkgNativeRoots,
      ...rules.vcpkgLinuxRoots,
    ];
    const names = [...installed, 'brotli', 'bzip2', 'expat', 'catch2', 'imgui', 'vcpkg-cmake'];
    const text = Buffer.from('MIT License\r\nOriginal source\r\n');
    const freeTypeText = Buffer.from('FreeType License\nPage one\fPage two\n');
    const statusEntries = names.map(
      (name) =>
        `Package: ${name}\nVersion: 1.0.0\n${name === 'dbus' ? 'Depends: expat\n' : ''}Architecture: ${name.startsWith('vcpkg-') ? 'x64-linux' : target}\nStatus: install ok installed\n`,
    );
    const featureEntries = [
      `Package: freetype\nFeature: brotli\nDepends: brotli\nArchitecture: ${target}\nStatus: install ok installed\n`,
      `Package: freetype\nFeature: bzip2\nDepends: bzip2\nArchitecture: ${target}\nStatus: install ok installed\n`,
      `Package: sdl3\nFeature: dbus\nDepends: dbus\nArchitecture: ${target}\nStatus: install ok installed\n`,
    ];
    const statusFile = 'vcpkg_installed/vcpkg/status';
    write(build, statusFile, [...statusEntries, ...featureEntries].join('\n'));
    for (const name of names) {
      const source = `vcpkg_installed/${target}/share/${name}/copyright`;
      write(build, source, name === 'freetype' ? freeTypeText : text);
    }
    const { result, stage } = generate(root);
    expect(result.status, result.stderr).toBe(0);
    const index = getIndex(stage);
    expect(index.components.some((item) => item.component === 'sdl3')).toBe(true);
    expect(index.components.some((item) => item.component === 'dbus')).toBe(true);
    expect(index.components.some((item) => item.component === 'libvpx')).toBe(true);
    const vpx = index.components.find((item) => item.component === 'libvpx')!;
    expect(vpx.files).toHaveLength(2);
    expect(readFileSync(path.join(stage, vpx.files[1]!.path))).toEqual(
      readFileSync(path.resolve(process.cwd(), '../cmake/licenses/libvpx-1.16.0-patents.txt')),
    );
    for (const name of ['brotli', 'bzip2', 'expat'])
      expect(index.components.some((item) => item.component === name)).toBe(true);
    expect(index.components.some((item) => item.component === 'catch2')).toBe(false);
    expect(index.components.some((item) => item.component === 'imgui')).toBe(false);
    expect(index.components.some((item) => item.component === 'vcpkg-cmake')).toBe(false);
    const sdl = index.components.find((item) => item.component === 'sdl3')!;
    expect(readFileSync(path.join(stage, sdl.files[0]!.path))).toEqual(text);
    const freetype = index.components.find((item) => item.component === 'freetype')!;
    expect(readFileSync(path.join(stage, freetype.files[0]!.path))).toEqual(freeTypeText);

    rmSync(path.join(root, packagedFont));
    expect(generate(root).result.stderr).toContain('Required desktop template font is missing');
    write(root, packagedFont, bundledFont);

    // Installed target feature dependencies cannot silently disappear from the SBOM/notices.
    const withoutBrotli = statusEntries.filter((_, index) => names[index] !== 'brotli');
    write(build, statusFile, [...withoutBrotli, ...featureEntries].join('\n'));
    expect(generate(root).result.stderr).toContain('Missing installed player dependency brotli');

    write(build, statusFile, [...statusEntries, statusEntries[0], ...featureEntries].join('\n'));
    expect(generate(root).result.stderr).toContain('Ambiguous installed player dependency');
  });
});
