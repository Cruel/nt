// Test-only source spelling conversion for the pinned historical 2D workload.
// The production reader remains strict. Convert only fields identified by
// its schema, with exact old-shape checks and a reversible per-file audit.
import './native-schema/register-typescript.mjs';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFile, readdir, writeFile } from 'node:fs/promises';
import path from 'node:path';
import { z } from 'zod';

const { authoringRecordSchemas } =
  await import('../src/shared/project-schema/authoring-records.ts');
const { authoringTypographySchema } =
  await import('../src/shared/project-schema/authoring-typography.ts');
const { authoringLocalizationSchema, localizationAssetTargetSchema } =
  await import('../src/shared/project-schema/authoring-localization.ts');
const { textContentSchema } = await import('../src/shared/project-schema/authoring-flow.ts');
const { workspaceManifestSchema } =
  await import('../src/shared/project-workspace/workspace-manifest-schema.ts');
const { BareYamlReferenceError, convertYamlReferences, decodeSparseRecordYaml } =
  await import('../src/shared/project-workspace/sparse-record-yaml-source.ts');
const { decodeLayoutYaml } = await import('../src/shared/project-workspace/layout-yaml-source.ts');
const { decodeVariableYaml } =
  await import('../src/shared/project-workspace/variable-yaml-source.ts');
const { compactYamlText, expandYamlText } =
  await import('../src/shared/project-workspace/text-content-yaml.ts');
const { decodeStructuredYaml, encodeStructuredYaml } =
  await import('../src/shared/project-workspace/structured-yaml-source.ts');

const root = path.resolve(process.argv[2] ?? '');
assert.equal(process.argv.length, 3, 'Expected one disposable pinned benchmark source directory');
const manifest = decodeStructuredYaml(await readFile(path.join(root, 'project.yaml'), 'utf8'));
assert.equal(manifest.project.id, 'feature-lab');
const sha = (text) => createHash('sha256').update(text).digest('hex');
const paths = [];
async function walk(dir) {
  for (const entry of await readdir(path.join(root, dir), { withFileTypes: true })) {
    const relative = path.posix.join(dir, entry.name);
    if (entry.isDirectory()) await walk(relative);
    else if (entry.isFile() && relative.endsWith('.yaml')) paths.push(relative);
  }
}
await walk('records');
await walk('i18n');
paths.push('project.yaml', 'typography.yaml');

function reader(relative) {
  const collection = /^records\/([^/]+)\//u.exec(relative)?.[1];
  if (collection === 'layouts') return decodeLayoutYaml;
  if (collection === 'variables') return decodeVariableYaml;
  if (collection && Object.hasOwn(authoringRecordSchemas, collection))
    return (source) => decodeSparseRecordYaml(collection, source);
  const schema =
    relative === 'project.yaml'
      ? workspaceManifestSchema
      : relative === 'typography.yaml'
        ? authoringTypographySchema
        : relative === 'i18n/project.yaml'
          ? authoringLocalizationSchema
          : /^i18n\/assets\/[^/]+\.yaml$/u.test(relative)
            ? z.record(z.string(), localizationAssetTargetSchema)
            : undefined;
  if (!schema) return undefined;
  return (source) =>
    convertYamlReferences(
      schema,
      decodeStructuredYaml(source),
      'read',
      relative.startsWith('i18n/assets/')
        ? 'i18n/assets/*.yaml'
        : relative === 'project.yaml' || relative === 'typography.yaml'
          ? relative
          : 'root',
    );
}

const staged = [];
for (const relative of paths.sort()) {
  const read = reader(relative);
  if (!read) continue;
  const before = await readFile(path.join(root, relative), 'utf8');
  const original = decodeStructuredYaml(before);
  const value = structuredClone(original);
  const changes = [];
  let after = before;
  // Each step removes a specific legacy wrapper. No guessing based on
  // property names, no untyped recursive reference rewrite.
  for (;;) {
    try {
      read(after);
      break;
    } catch (error) {
      const textPath = /^Invalid YAML text content at (\/.*)\.$/u.exec(error.message)?.[1];
      const ref = error instanceof BareYamlReferenceError;
      const pointer = ref ? error.path : textPath;
      if (!pointer) throw new Error(relative + ': ' + error.message, { cause: error });
      const parts = pointer
        .slice(1)
        .split('/')
        .map((part) => part.replaceAll('~1', '/').replaceAll('~0', '~'));
      const owner = parts.slice(0, -1).reduce((node, key) => node[key], value);
      const key = parts.at(-1);
      const old = owner[key];
      let next;
      if (ref) {
        const wrapped = old?.$ref;
        assert.ok(wrapped && Object.keys(old).length === 1, relative + pointer);
        assert.deepEqual(
          Object.keys(wrapped).sort(),
          Object.hasOwn(wrapped, 'collection') ? ['collection', 'id'] : ['id', 'registry'],
        );
        assert.equal(typeof wrapped.id, 'string');
        assert.equal(
          error.message,
          `Expected a bare ${wrapped.collection ?? wrapped.registry} reference at ${pointer}.`,
        );
        next = wrapped.id;
      } else {
        // The historical schema treated omitted markup as plain. The
        // replacement must preserve that effective mode as well as content.
        const parsed = textContentSchema.safeParse(
          relative.startsWith('records/rooms/') && pointer === '/data/description'
            ? { markup: 'plain', ...old }
            : old,
        );
        assert.ok(parsed.success, relative + pointer + ': ' + JSON.stringify(old));
        next = compactYamlText(parsed.data);
        assert.deepEqual(textContentSchema.parse(expandYamlText(next)), parsed.data);
      }
      assert.notDeepEqual(old, next, relative + pointer);
      changes.push({ pointer, old: structuredClone(old), next });
      owner[key] = next;
      after = JSON.stringify(value);
    }
  }
  if (!changes.length) continue;
  // This is a disposable benchmark archive, not a user document edit.
  // Serialize only changed files; their parsed contents are checked below.
  after = encodeStructuredYaml(value);
  read(after);
  assert.deepEqual(decodeStructuredYaml(after), value);
  // Reconstruct the exact original parsed value, proving no unrelated data
  // was rewritten by the conversion or YAML serializer.
  const reversed = decodeStructuredYaml(after);
  for (const change of changes.toReversed()) {
    const parts = change.pointer
      .slice(1)
      .split('/')
      .map((part) => part.replaceAll('~1', '/').replaceAll('~0', '~'));
    const owner = parts.slice(0, -1).reduce((node, key) => node[key], reversed);
    assert.deepEqual(owner[parts.at(-1)], change.next);
    owner[parts.at(-1)] = change.old;
  }
  assert.deepEqual(reversed, original);
  staged.push({
    path: relative,
    before_sha256: sha(before),
    after_sha256: sha(after),
    converted_paths: changes.map(({ pointer }) => pointer),
    after,
  });
}
for (const change of staged) await writeFile(path.join(root, change.path), change.after);
console.log(JSON.stringify(staged.map(({ after: _after, ...entry }) => entry)));
