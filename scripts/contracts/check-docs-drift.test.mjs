import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, mkdirSync, rmSync, writeFileSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import {
  checkProvenanceTarget,
  computeWatchFingerprint,
  validateWatchInputEligibility,
} from './check-docs-drift.mjs';

const SCRIPT_PATH = fileURLToPath(new URL('./check-docs-drift.mjs', import.meta.url));

function makeFixtureRoot() {
  const root = mkdtempSync(path.join(tmpdir(), 'nt-docs-drift-test-'));
  mkdirSync(path.join(root, 'engine/contracts'), { recursive: true });
  mkdirSync(path.join(root, 'editor/agent-kit/guides'), { recursive: true });
  mkdirSync(path.join(root, 'engine/src/runtime'), { recursive: true });
  mkdirSync(path.join(root, 'cmake/patches'), { recursive: true });

  const luaContract = {
    schema: 'noveltea.contract.lua-api',
    namespaces: {
      audio: {
        title: 'Audio',
        functions: [{ name: 'noveltea.audio.seek', description: 'Seek voice.' }],
      },
      presentation: {
        title: 'Presentation',
        functions: [{ name: 'noveltea.presentation.play_video', description: 'Play cinematic.' }],
      },
    },
  };
  const materialsContract = {
    roles: [{ id: 'engine-3d', label: 'Engine 3D' }],
    presets: [{ id: 'postprocess-tint', defaultParameters: { u_tint: [1, 1, 1, 1] } }],
  };

  writeFileSync(
    path.join(root, 'engine/contracts/lua-api.json'),
    JSON.stringify(luaContract, null, 2) + '\n',
  );
  writeFileSync(
    path.join(root, 'engine/contracts/materials.json'),
    JSON.stringify(materialsContract, null, 2) + '\n',
  );
  writeFileSync(path.join(root, 'engine/src/runtime/runtime_executor.cpp'), '// v1\n');
  writeFileSync(path.join(root, 'cmake/NovelTeaLua.cmake'), 'set(LUA_VER 5.5.0)\n');
  writeFileSync(path.join(root, 'cmake/patches/rmlui-test.patch'), 'diff --git\n');

  writeFileSync(path.join(root, 'editor/agent-kit/guides/audio.md'), '# Audio\n');
  writeFileSync(path.join(root, 'editor/agent-kit/guides/video.md'), '# Video\n');
  writeFileSync(path.join(root, 'editor/agent-kit/guides/materials.md'), '# Materials\n');

  const provenance = {
    sources: {
      noveltea: { kind: 'repository', repository: 'https://github.com/Cruel/nt.git', revision: 'HEAD' },
    },
    documents: {
      'guides/audio.md': {
        reviewed: '2026-12-21',
        strategy: 'Audio section watch.',
        sources: [{ source: 'noveltea', areas: ['engine/contracts/lua-api.json'] }],
        watches: [
          {
            input: 'engine/contracts/lua-api.json#namespaces.audio',
            sha256: computeWatchFingerprint(root, 'engine/contracts/lua-api.json#namespaces.audio'),
          },
        ],
      },
      'guides/video.md': {
        reviewed: '2026-12-21',
        strategy: 'Presentation section watch.',
        sources: [{ source: 'noveltea', areas: ['engine/contracts/lua-api.json'] }],
        watches: [
          {
            input: 'engine/contracts/lua-api.json#namespaces.presentation',
            sha256: computeWatchFingerprint(root, 'engine/contracts/lua-api.json#namespaces.presentation'),
          },
        ],
      },
      'guides/materials.md': {
        reviewed: '2026-12-21',
        strategy: 'Material role ID selector watch.',
        sources: [{ source: 'noveltea', areas: ['engine/contracts/materials.json'] }],
        watches: [
          {
            input: 'engine/contracts/materials.json#roles[id=engine-3d]',
            sha256: computeWatchFingerprint(root, 'engine/contracts/materials.json#roles[id=engine-3d]'),
          },
          {
            input: 'cmake/NovelTeaLua.cmake',
            sha256: computeWatchFingerprint(root, 'cmake/NovelTeaLua.cmake'),
          },
          {
            input: 'cmake/patches/rmlui-test.patch',
            sha256: computeWatchFingerprint(root, 'cmake/patches/rmlui-test.patch'),
          },
        ],
      },
    },
  };

  writeFileSync(
    path.join(root, 'editor/agent-kit-provenance.json'),
    JSON.stringify(provenance, null, 2) + '\n',
  );

  return root;
}

test('passes offline with zero git history using --root', () => {
  const root = makeFixtureRoot();
  try {
    const output = execFileSync(process.execPath, [SCRIPT_PATH, '--target', 'agent-kit', '--root', root], {
      cwd: tmpdir(),
      encoding: 'utf8',
    });
    assert.match(output, /\[docs-drift\] agent-kit: OK/);
    assert.match(output, /3 documents, 5 watches verified/);
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('flags only guides watching the modified contract section', () => {
  const root = makeFixtureRoot();
  try {
    const contractPath = path.join(root, 'engine/contracts/lua-api.json');
    const luaContract = JSON.parse(readFileSync(contractPath, 'utf8'));
    luaContract.namespaces.audio.functions.push({
      name: 'noveltea.audio.set_filter',
      description: 'Apply DSP filter.',
    });
    writeFileSync(contractPath, JSON.stringify(luaContract, null, 2) + '\n');

    const result = checkProvenanceTarget(root, 'agent-kit');
    assert.equal(result.ok, false);
    assert.equal(result.errors.length, 0);
    assert.equal(result.drifted.length, 1);
    assert.equal(result.drifted[0].document, 'guides/audio.md');
    assert.equal(result.drifted[0].input, 'engine/contracts/lua-api.json#namespaces.audio');
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('produces zero alerts on .cpp-only refactors', () => {
  const root = makeFixtureRoot();
  try {
    writeFileSync(
      path.join(root, 'engine/src/runtime/runtime_executor.cpp'),
      '// completely refactored implementation\nint helper() { return 42; }\n',
    );
    const result = checkProvenanceTarget(root, 'agent-kit');
    assert.equal(result.ok, true);
    assert.equal(result.drifted.length, 0);
    assert.equal(result.errors.length, 0);
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('rejects nonexistent watched paths, missing pointers, and disallowed .cpp watches', () => {
  const root = makeFixtureRoot();
  try {
    assert.throws(
      () => validateWatchInputEligibility('engine/src/runtime/runtime_executor.cpp'),
      /Disallowed C\/C\+\+/,
    );
    assert.throws(
      () => validateWatchInputEligibility('engine/src/core/foo.hpp'),
      /Disallowed C\/C\+\+/,
    );
    assert.throws(
      () => validateWatchInputEligibility('docs/random/other.md'),
      /Ineligible watched path/,
    );
    assert.throws(
      () => computeWatchFingerprint(root, 'engine/contracts/missing.json'),
      /does not exist/,
    );
    assert.throws(
      () => computeWatchFingerprint(root, 'engine/contracts/lua-api.json#namespaces.does_not_exist'),
      /missing key 'does_not_exist'/,
    );
    assert.throws(
      () => computeWatchFingerprint(root, 'engine/contracts/materials.json#roles[id=nope]'),
      /matched 0 items/,
    );
    assert.throws(
      () => validateWatchInputEligibility('cmake/NovelTeaLua.cmake#section'),
      /only allowed on engine\/contracts\/\*\.json/,
    );
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('rejects .cpp entries inside sources.areas and watches in provenance manifest', () => {
  const root = makeFixtureRoot();
  try {
    const provPath = path.join(root, 'editor/agent-kit-provenance.json');
    const prov = JSON.parse(readFileSync(provPath, 'utf8'));
    prov.documents['guides/audio.md'].sources[0].areas.push('engine/src/audio/audio_system.cpp');
    prov.documents['guides/video.md'].watches.push({
      input: 'engine/src/runtime/runtime_executor.cpp',
      sha256: '0'.repeat(64),
    });
    writeFileSync(provPath, JSON.stringify(prov, null, 2) + '\n');

    const result = checkProvenanceTarget(root, 'agent-kit');
    assert.equal(result.ok, false);
    assert.ok(result.errors.some((e) => e.includes('sources.areas') && e.includes('audio_system.cpp')));
    assert.ok(result.errors.some((e) => e.includes('Disallowed C/C++') && e.includes('runtime_executor.cpp')));
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('site target allows unwatched conceptual guides while rejecting orphan entries', () => {
  const root = makeFixtureRoot();
  try {
    mkdirSync(path.join(root, 'site/src/content/docs/docs/dev/guides'), { recursive: true });
    writeFileSync(path.join(root, 'site/src/content/docs/docs/dev/guides/overview.mdx'), '# Overview\n');
    writeFileSync(path.join(root, 'site/src/content/docs/docs/dev/guides/audio.mdx'), '# Audio\n');
    const siteProvenance = {
      sources: {
        noveltea: { kind: 'repository', repository: 'https://github.com/Cruel/nt.git', revision: 'HEAD' },
      },
      documents: {
        'audio.mdx': {
          reviewed: '2026-12-21',
          strategy: 'Audio section watch.',
          sources: [{ source: 'noveltea', areas: ['engine/contracts/lua-api.json'] }],
          watches: [
            {
              input: 'engine/contracts/lua-api.json#namespaces.audio',
              sha256: computeWatchFingerprint(root, 'engine/contracts/lua-api.json#namespaces.audio'),
            },
          ],
        },
      },
    };
    const siteProvPath = path.join(root, 'site/docs-provenance.json');
    writeFileSync(siteProvPath, JSON.stringify(siteProvenance, null, 2) + '\n');

    const okResult = checkProvenanceTarget(root, 'site');
    assert.equal(okResult.ok, true);
    assert.equal(okResult.checkedDocuments, 1);

    siteProvenance.documents['deleted.mdx'] = siteProvenance.documents['audio.mdx'];
    writeFileSync(siteProvPath, JSON.stringify(siteProvenance, null, 2) + '\n');
    const orphanResult = checkProvenanceTarget(root, 'site');
    assert.equal(orphanResult.ok, false);
    assert.ok(orphanResult.errors.some((e) => e.includes('Orphan provenance entry') && e.includes('deleted.mdx')));
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('projection watches follow nested array types, tolerate cycles and ignore unrelated types', (t) => {
  const root = makeFixtureRoot();
  t.after(() => rmSync(root, { recursive: true, force: true }));
  const file = 'engine/contracts/rmlui-data-model.json';
  const contract = {
    roots: { gameplay: { ref: 'Gameplay' } },
    types: {
      Gameplay: { items: { kind: 'array', items: { ref: 'Item' } } },
      Item: { label: 'string', parent: { ref: 'Gameplay' } },
      Shell: { volume: 'number' },
    },
  };
  function fingerprint() {
    writeFileSync(path.join(root, file), JSON.stringify(contract));
    return computeWatchFingerprint(root, file + '#roots.gameplay');
  }
  const initial = fingerprint();
  contract.types.Shell.volume = 'integer';
  assert.equal(fingerprint(), initial);
  contract.types.Item.label = 'integer';
  assert.notEqual(fingerprint(), initial);
  delete contract.types.Item;
  assert.throws(fingerprint, /Unknown RmlUi projection type 'Item'/);
});
