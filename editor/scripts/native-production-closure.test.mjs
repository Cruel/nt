import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { mkdtemp, mkdir, rm, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { test } from 'node:test';
import { verifyNativeProductionClosure } from './native-production-closure.mjs';

async function fixture(run) {
  const root = await mkdtemp(path.join(os.tmpdir(), 'noveltea-native-closure-'));
  try {
    const electron = path.join(root, 'dist-electron');
    const island = path.join(root, 'dist-scriptc-island');
    await mkdir(path.join(electron, 'main'), { recursive: true });
    await mkdir(island, { recursive: true });
    return await run({ electron, island });
  } finally {
    await rm(root, { recursive: true, force: true });
  }
}

void test('clean emitted Electron and ScriptC production closure is accepted', async () => {
  await fixture(async ({ electron, island }) => {
    await writeFile(
      path.join(electron, 'main', 'main.cjs'),
      '//#region src/main/services/native-editor-session-controller.ts\nmodule.exports = {};\n',
    );
    await writeFile(
      path.join(island, 'noveltea-scriptc-island.mjs'),
      '//#region scripts/noveltea-scriptc-island.ts\nexport const native = true;\n',
    );
    assert.deepEqual(await verifyNativeProductionClosure([electron, island]), []);
  });
});

void test('retired workspace authority is rejected from a renamed Electron chunk using its source map', async () => {
  await fixture(async ({ electron, island }) => {
    const target = path.join(electron, 'main', 'main.cjs');
    await writeFile(target, 'module.exports = { native: true };\n');
    await writeFile(
      `${target}.map`,
      JSON.stringify({
        version: 3,
        sources: [
          '../../src/shared/project-workspace/project-workspace-service.ts',
          '../../src/main/services/native-authoring-worker.ts',
        ],
        mappings: '',
      }),
    );
    await writeFile(
      path.join(island, 'island.mjs'),
      '//#region scripts/noveltea-scriptc-island.ts\nexport {};\n',
    );
    assert.match(
      (await verifyNativeProductionClosure([electron, island])).join('\n'),
      /main\/main\.cjs.*project-workspace-service\.ts/,
    );
  });
});

void test('retired source analysis is rejected from emitted ScriptC chunks without maps', async () => {
  await fixture(async ({ electron, island }) => {
    await writeFile(
      path.join(electron, 'main', 'main.cjs'),
      '//#region src/main.ts\nmodule.exports = {};\n',
    );
    await writeFile(
      path.join(island, 'unexpected.mjs'),
      '//#region src/shared/authoring-dependency-graph.ts\nexport const oldGraph = true;\n',
    );
    assert.match(
      (await verifyNativeProductionClosure([electron, island])).join('\n'),
      /unexpected\.mjs.*authoring-dependency-graph\.ts/,
    );
  });
});

void test('retired editor validation and runtime cache cannot hide in a main bundle', async () => {
  await fixture(async ({ electron, island }) => {
    const target = path.join(electron, 'main', 'main.cjs');
    await writeFile(target, 'module.exports = { native: true };\n');
    await writeFile(
      `${target}.map`,
      JSON.stringify({
        version: 3,
        sources: [
          '../../src/main/services/editor-authoring-validation-service.ts',
          '../../src/main/services/editor-runtime-cache-service.ts',
          '../../src/main/services/legacy-native-authoring-preview.ts',
          '../../src/shared/legacy-runtime-artifact-preparation.ts',
          '../../src/shared/legacy-runtime-build-cache.ts',
          '../../src/shared/authoring-compiler-lowering.ts',
          '../../src/shared/authoring-compiler-dialogue-interaction-lowering.ts',
          '../../src/shared/authoring-compiler-scene-room-lowering.ts',
          '../../src/shared/authoring-compiler-shared-lowering.ts',
          '../../src/shared/authoring-condition-lowering.ts',
          '../../src/shared/authoring-lua-localization-lowering.ts',
          '../../src/shared/authoring-rml-localization-lowering.ts',
          '../../src/shared/authoring-message-lowering.ts',
          '../../src/shared/export-localization-closure.ts',
          '../../src/shared/flow-prediction-index-compiler.ts',
          '../../src/shared/runtime-artifact-preparation.ts',
          '../../src/shared/runtime-distribution-notices.ts',
          '../../src/main/services/node-runtime-artifact-adapters.ts',
          '../../src/renderer/export/runtime-artifact-adapters.ts',
          '../../src/shared/runtime-build-cache.ts',
          '../../src/shared/runtime-test-catalog.ts',
          '../../src/shared/project-schema/test-playback-projection.ts',
          '../../src/test-support/legacy-platform-export/platform-staging-service.ts',
          '../../src/test-support/media-qualification/transparent-video-tracer.ts',
        ],
        mappings: '',
      }),
    );
    await writeFile(
      path.join(island, 'island.mjs'),
      '//#region scripts/noveltea-scriptc-island.ts\nexport {};\n',
    );
    const failures = (await verifyNativeProductionClosure([electron, island])).join('\n');
    for (const module of [
      'editor-authoring-validation-service.ts',
      'editor-runtime-cache-service.ts',
      'legacy-native-authoring-preview.ts',
      'legacy-runtime-artifact-preparation.ts',
      'legacy-runtime-build-cache.ts',
      'authoring-compiler-lowering.ts',
      'authoring-compiler-dialogue-interaction-lowering.ts',
      'authoring-compiler-scene-room-lowering.ts',
      'authoring-compiler-shared-lowering.ts',
      'authoring-condition-lowering.ts',
      'authoring-lua-localization-lowering.ts',
      'authoring-rml-localization-lowering.ts',
      'authoring-message-lowering.ts',
      'export-localization-closure.ts',
      'flow-prediction-index-compiler.ts',
      'runtime-artifact-preparation.ts',
      'runtime-distribution-notices.ts',
      'node-runtime-artifact-adapters.ts',
      'runtime-artifact-adapters.ts',
      'runtime-build-cache.ts',
      'runtime-test-catalog.ts',
      'test-playback-projection.ts',
      'platform-staging-service.ts',
      'transparent-video-tracer.ts',
    ])
      assert.match(failures, new RegExp(`main/main\\.cjs.*${module.replaceAll('.', '\\.')}`));
  });
});

void test('distinct output roots retain distinct violations for an identical chunk name', async () => {
  await fixture(async ({ electron, island }) => {
    const source = '//#region src/shared/authoring-dependency-graph.ts\nexport {}\n';
    await writeFile(path.join(electron, 'main', 'shared.mjs'), source);
    await writeFile(path.join(island, 'shared.mjs'), source);
    const failures = await verifyNativeProductionClosure([path.join(electron, 'main'), island]);
    assert.equal(failures.length, 2);
    assert.match(failures.join('\n'), /main\/shared\.mjs includes retired/u);
    assert.match(failures.join('\n'), /dist-scriptc-island\/shared\.mjs includes retired/u);
  });
});

void test('missing build output and untraceable bundled code fail closed', async () => {
  await fixture(async ({ electron, island }) => {
    await writeFile(path.join(electron, 'main', 'main.cjs'), 'module.exports = 42;');
    assert.match(
      (await verifyNativeProductionClosure([electron, island])).join('\n'),
      /no module provenance.*main\/main\.cjs/,
    );
    assert.match(
      (await verifyNativeProductionClosure([electron, path.join(island, 'missing')])).join('\n'),
      /missing production output/,
    );
  });
});

void test('bundled production roots cannot bypass the module inventory with source annotations', async () => {
  await fixture(async ({ electron, island }) => {
    const bundle = path.join(electron, 'main', 'main.cjs');
    await writeFile(bundle, '//#region src/main.ts\nmodule.exports = { ready: true };\n');
    await writeFile(
      path.join(island, 'island.mjs'),
      '//#region scripts/noveltea-scriptc-island.ts\nexport {};\n',
    );
    const failures = await verifyNativeProductionClosure([electron, island], {
      requireManifestRoots: [electron],
    });
    assert.match(failures.join('\n'), /missing production module manifest.*dist-electron/);
    assert.doesNotMatch(failures.join('\n'), /dist-scriptc-island/);
  });
});

void test('pure emitted ESM forwarding chunks do not need redundant provenance', async () => {
  await fixture(async ({ electron, island }) => {
    await writeFile(
      path.join(electron, 'main', 'main.cjs'),
      '//#region src/main.ts\nmodule.exports = {};\n',
    );
    await writeFile(
      path.join(island, 'forwarder.mjs'),
      'import "./safe.mjs";\nimport { n as native } from "./safe.mjs";\nexport { native };\n',
    );
    await writeFile(
      path.join(island, 'safe.mjs'),
      '//#region src/shared/product-version.ts\nexport const n = 1;\n',
    );
    assert.deepEqual(await verifyNativeProductionClosure([electron, island]), []);
  });
});

void test('production module manifests certify minified chunks without source maps', async () => {
  await fixture(async ({ electron, island }) => {
    const code = '(()=>{const a=1;globalThis.example=a})()';
    const emitted = path.join(electron, 'main', 'main.cjs');
    await writeFile(emitted, code);
    await writeFile(
      path.join(electron, 'native-production-provenance.json'),
      JSON.stringify({
        version: 1,
        chunks: {
          'main/main.cjs': {
            sha256: createHash('sha256').update(code).digest('hex'),
            modules: ['src/main.ts', 'src/main/services/native-editor-session-controller.ts'],
          },
        },
      }),
    );
    await writeFile(
      path.join(island, 'scriptc.mjs'),
      '//#region scripts/noveltea-scriptc-island.ts\nexport {};\n',
    );
    assert.deepEqual(await verifyNativeProductionClosure([electron, island]), []);
    await writeFile(emitted, `${code}\n// modified after the manifest was generated`);
    assert.match(
      (await verifyNativeProductionClosure([electron, island])).join('\n'),
      /hash mismatch.*main\/main\.cjs/,
    );
  });
});

void test('production manifests reject hidden retired modules and missing chunks', async () => {
  await fixture(async ({ electron, island }) => {
    const code = 'export const value=1;';
    await writeFile(path.join(island, 'island.mjs'), code);
    await writeFile(
      path.join(island, 'native-production-provenance.json'),
      JSON.stringify({
        version: 1,
        chunks: {
          'island.mjs': {
            sha256: createHash('sha256').update(code).digest('hex'),
            modules: ['src/shared/project-workspace/resident-project-workspace-session.ts'],
          },
        },
      }),
    );
    await writeFile(
      path.join(electron, 'main', 'main.cjs'),
      '//#region src/main.ts\nmodule.exports={};',
    );
    let failures = (await verifyNativeProductionClosure([electron, island])).join('\n');
    assert.match(failures, /island\.mjs.*resident-project-workspace-session\.ts/);
    await writeFile(path.join(island, 'second.mjs'), 'export const native = true;');
    failures = (await verifyNativeProductionClosure([electron, island])).join('\n');
    assert.match(failures, /missing manifest entry.*second\.mjs/);
  });
});

void test('manifest-only forgery cannot hide retired sources visible in emitted chunks', async () => {
  await fixture(async ({ electron, island }) => {
    const code = '//#region src/cli/application.ts\nexport const legacy = true;\n';
    await writeFile(path.join(island, 'candidate.mjs'), code);
    await writeFile(
      path.join(island, 'native-production-provenance.json'),
      JSON.stringify({
        version: 1,
        chunks: {
          'candidate.mjs': {
            sha256: createHash('sha256').update(code).digest('hex'),
            modules: ['src/cli/native-application.ts'],
          },
        },
      }),
    );
    await writeFile(
      path.join(electron, 'main', 'main.cjs'),
      '//#region src/main.ts\nmodule.exports = {};',
    );
    assert.match(
      (await verifyNativeProductionClosure([electron, island])).join('\n'),
      /candidate\.mjs hides emitted retired Project authority src\/cli\/application\.ts/u,
    );
    await writeFile(
      path.join(island, 'candidate.mjs.map'),
      JSON.stringify({ version: 3, sources: ['scripts/noveltea.ts'], mappings: '' }),
    );
    assert.match(
      (await verifyNativeProductionClosure([electron, island])).join('\n'),
      /candidate\.mjs hides emitted retired Project authority scripts\/noveltea\.ts/u,
    );
  });
});

void test('legacy Node tools and fixture producers are rejected even when minified', async () => {
  await fixture(async ({ electron, island }) => {
    const code = 'export const legacy=1;';
    await writeFile(path.join(electron, 'main', 'main.cjs'), code);
    await writeFile(
      path.join(electron, 'native-production-provenance.json'),
      JSON.stringify({
        version: 1,
        chunks: {
          'main/main.cjs': {
            sha256: createHash('sha256').update(code).digest('hex'),
            modules: ['scripts/generate-compiled-project-goldens.ts', 'src/cli/application.ts'],
          },
        },
      }),
    );
    await writeFile(
      path.join(island, 'native.mjs'),
      '//#region scripts/noveltea-scriptc-island.ts\nexport {};',
    );
    const violations = (await verifyNativeProductionClosure([electron, island])).join('\n');
    assert.match(
      violations,
      /retired Project authority scripts\/generate-compiled-project-goldens\.ts/u,
    );
    assert.match(violations, /retired Project authority src\/cli\/application\.ts/u);
  });
});

void test('a manifest may identify an emitted forwarding-only chunk without owning modules', async () => {
  await fixture(async ({ electron, island }) => {
    await writeFile(
      path.join(electron, 'main', 'main.cjs'),
      '//#region src/main.ts\nmodule.exports = {};',
    );
    const forwarder = 'import "./native.mjs";\n';
    const native = 'export const native = true;\n';
    await writeFile(path.join(island, 'forwarder.mjs'), forwarder);
    await writeFile(path.join(island, 'native.mjs'), native);
    const hash = (text) => createHash('sha256').update(text).digest('hex');
    await writeFile(
      path.join(island, 'native-production-provenance.json'),
      JSON.stringify({
        version: 1,
        chunks: {
          'forwarder.mjs': { sha256: hash(forwarder), modules: [] },
          'native.mjs': { sha256: hash(native), modules: ['src/shared/product-version.ts'] },
        },
      }),
    );
    assert.deepEqual(await verifyNativeProductionClosure([electron, island]), []);
  });
});
