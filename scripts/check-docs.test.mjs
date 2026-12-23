import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { checkDocs } from './check-docs.mjs';

const SCRIPT_PATH = fileURLToPath(new URL('./check-docs.mjs', import.meta.url));

const RENDER_GUIDE = `# Rendering

## Owns / does not own
## How it works
## Main files
- \`engine/src/render/renderer.cpp\`
## Common changes
## Rules
## Testing
## Read more
`;

const GUIDE = `# Runtime

## Owns / does not own
## How it works
## Main files
- \`engine/src/runtime/session.cpp:12\`
## Common changes
## Rules
## Testing
## Read more
- [Saving](SAVING.md#slots)
`;

function makeFixture(t, { files = {}, configure } = {}) {
  const root = mkdtempSync(path.join(tmpdir(), 'nt-check-docs-test-'));
  t.after(() => rmSync(root, { recursive: true, force: true }));
  const config = {
    sourceRoots: ['.', 'engine', 'engine/src'],
    excludedFolders: ['docs'],
    guides: [
      {
        name: 'Runtime',
        guide: 'docs/runtime/OVERVIEW.md',
        folders: ['engine/src/runtime'],
        documents: ['docs/OVERVIEW.md', 'docs/runtime'],
      },
      {
        name: 'Rendering',
        guide: 'docs/rendering/OVERVIEW.md',
        folders: ['engine/src/render'],
        documents: ['docs/rendering'],
      },
    ],
  };
  configure?.(config);
  const contents = {
    'docs/guides.json': JSON.stringify(config),
    'docs/OVERVIEW.md': '# Map\n\n- `docs/runtime/OVERVIEW.md`\n- `docs/rendering/OVERVIEW.md`\n',
    'docs/runtime/OVERVIEW.md': GUIDE,
    'docs/runtime/SAVING.md': '# Saving\n',
    'docs/rendering/OVERVIEW.md': RENDER_GUIDE,
    'docs/archive/HISTORY.md': '# History of `engine/src/runtime/gone.cpp`\n',
    'engine/src/runtime/session.cpp': '',
    'engine/src/render/renderer.cpp': '',
    ...files,
  };
  for (const [file, content] of Object.entries(contents)) {
    if (content === null) continue;
    mkdirSync(path.dirname(path.join(root, file)), { recursive: true });
    writeFileSync(path.join(root, file), content);
  }
  execFileSync('git', ['init', '-q', root]);
  return root;
}

function assertOnlyError(root, pattern) {
  const { errors } = checkDocs(root);
  assert.equal(errors.length, 1, errors.join('\n'));
  assert.match(errors[0], pattern);
}

test('passes a valid tree and skips the archive', (t) => {
  const root = makeFixture(t);
  assert.deepEqual(checkDocs(root).errors, []);
  const run = spawnSync(process.execPath, [SCRIPT_PATH, '--root', root], { encoding: 'utf8' });
  assert.equal(run.status, 0, run.stderr);
  assert.match(run.stdout, /4 documents, 2 guides/);
});

for (const [name, reference, missing] of [
  ['a repository path', 'See `engine/src/runtime/gone.cpp`.', 'engine/src/runtime/gone.cpp'],
  ['a bare source file name', 'See `gone.cpp`.', 'gone.cpp'],
  ['a relative link', 'See [gone](../runtime/GONE.md#part).', 'docs/runtime/GONE.md'],
  ['a path in a command block', '```sh\nnode engine/gone.mjs --check\n```', 'engine/gone.mjs'],
  ['one of several braced names', '`engine/src/runtime/{session,gone}.cpp`', 'engine/src/runtime/gone.cpp'],
  ['a generated path without the marker', 'Run `build/tests/runtime`.', 'build/tests/runtime'],
]) {
  test(`reports ${name} that does not exist, with its line`, (t) => {
    const root = makeFixture(t, { files: { 'docs/runtime/SAVING.md': `# Saving\n\n${reference}\n` } });
    const { errors } = checkDocs(root);
    assert.equal(errors.length, 1, errors.join('\n'));
    assert.match(errors[0], /^docs\/runtime\/SAVING\.md:[34]: /);
    assert.ok(errors[0].includes(`'${missing}' does not exist`), errors[0]);
  });
}

test('accepts existing references, placeholders and ordinary code', (t) => {
  const root = makeFixture(t, {
    files: {
      'docs/runtime/SAVING.md': [
        '`session.cpp`, `runtime/session.cpp`, `engine/src/runtime/`, `engine/src/*/session.cpp`',
        '`engine/src/<name>/x.cpp`, `application/json`, `.test.ts`, `Session::save()`, [web](https://example.com/a.md)',
      ].join('\n'),
    },
  });
  assert.deepEqual(checkDocs(root).errors, []);
});

test('the marker exempts only the generated or external paths it names', (t) => {
  const root = makeFixture(t, {
    files: {
      'docs/runtime/SAVING.md':
        '<!-- not-in-repo: build/ bgfx.h -->\n`build/tests/runtime` `bgfx.h` `engine/src/runtime/gone.cpp`\n',
    },
  });
  assertOnlyError(root, /'engine\/src\/runtime\/gone\.cpp' does not exist/);
});

test('reports a document that cannot be reached from the map', (t) => {
  const root = makeFixture(t, { files: { 'docs/runtime/ORPHAN.md': '# Orphan\n' } });
  assertOnlyError(root, /^docs\/runtime\/ORPHAN\.md: cannot be reached from docs\/OVERVIEW\.md/);
});

test('reports a document that no guide owns', (t) => {
  const root = makeFixture(t, { files: { 'docs/audio/NOTES.md': '# Notes\n' } });
  assertOnlyError(root, /'docs\/audio\/NOTES\.md' belongs to no guide/);
});

for (const folder of ['engine/src/audio', 'services']) {
  test(`reports new source folder ${folder} and how to fix it`, (t) => {
    const root = makeFixture(t, {
      files: { [`${folder}/main.cpp`]: '' },
    });
    const run = spawnSync(process.execPath, [SCRIPT_PATH, '--root', root], { encoding: 'utf8' });
    assert.equal(run.status, 1);
    assert.ok(run.stderr.includes(`Source folder '${folder}' is not listed under any guide`), run.stderr);
    assert.match(run.stderr, /Add it to 'folders' of the guide that covers it in docs\/guides\.json/);
  });
}

test('reports folders that are listed twice or no longer exist', (t) => {
  const root = makeFixture(t, {
    configure: (config) => { config.guides[1].folders.push('engine/src/runtime', 'engine/src/gone'); },
  });
  const { errors } = checkDocs(root);
  assert.equal(errors.length, 2, errors.join('\n'));
  assert.match(errors[0], /'engine\/src\/runtime' is listed under both 'Runtime' and 'Rendering'/);
  assert.match(errors[1], /'engine\/src\/gone' does not exist/);
});

test('reports a guide that does not exist', (t) => {
  const root = makeFixture(t, {
    files: { 'docs/OVERVIEW.md': '# Map\n\n- `docs/runtime/OVERVIEW.md`\n', 'docs/rendering/OVERVIEW.md': null },
  });
  const { errors } = checkDocs(root);
  assert.ok(errors.some((error) => /^docs\/rendering\/OVERVIEW\.md: guide 'Rendering' does not exist/.test(error)), errors.join('\n'));
});

test('reports a missing required heading', (t) => {
  const root = makeFixture(t, { files: { 'docs/runtime/OVERVIEW.md': GUIDE.replace('## Rules\n', '') } });
  assertOnlyError(root, /required heading '## Rules' is missing/);
});

test('reports required headings that are out of order', (t) => {
  const swapped = GUIDE.replace('## Rules\n## Testing\n', '## Testing\n## Rules\n');
  assertOnlyError(makeFixture(t, { files: { 'docs/runtime/OVERVIEW.md': swapped } }), /out of order/);
});

test('reports a guide over the word limit but not a long reference', (t) => {
  const long = 'word '.repeat(1001);
  const root = makeFixture(t, {
    files: { 'docs/runtime/OVERVIEW.md': GUIDE + long, 'docs/runtime/SAVING.md': long },
  });
  assertOnlyError(root, /^docs\/runtime\/OVERVIEW\.md: \d+ words is over the 1000-word guide limit/);
});
