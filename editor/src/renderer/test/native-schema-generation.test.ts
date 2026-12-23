import { mkdtempSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { describe, expect, it } from 'vite-plus/test';
import { z } from 'zod';
import { generateNativeContracts } from '../../../scripts/native-schema/generate';
import { nativeOperation } from '../../shared/project-schema/native-schema-operations';
import { nativeSchemaSources } from '../../../scripts/native-schema/sources';
import { mapRecordSchema } from '../../shared/project-schema/authoring-records';

describe('native Project schema generation', () => {
  it('accounts for the complete effective Project and workspace schema families', () => {
    const contracts = generateNativeContracts(nativeSchemaSources);
    expect(Object.keys(contracts.roots).sort()).toEqual(Object.keys(nativeSchemaSources).sort());
    expect(contracts.schemas.Project).toHaveProperty('properties.rooms');
    // Like the generation/reproducibility check below, this compiles the entire
    // Project schema graph; parallel test workers can contend for CPU time.
  }, 30000);
  it('preserves unchanged generated file timestamps and detects stale build outputs', () => {
    const output = mkdtempSync(path.join(tmpdir(), 'nt-schema-'));
    const script = path.resolve('scripts/generate-native-schema.mjs');
    const run = (...args: string[]) =>
      spawnSync(process.execPath, [script, '--output', output, ...args], {
        encoding: 'utf8',
        timeout: 60000,
      });
    try {
      const generated = run();
      expect(generated.status, generated.stderr).toBe(0);
      expect(run('--check').status).toBe(0);
      const retired = path.join(output, 'project_types.hpp');
      writeFileSync(retired, '// Retired generated C++ authoring types\n');
      const unexpected = run('--check');
      expect(unexpected.status).toBe(1);
      expect(unexpected.stderr).toContain('Unexpected generated artifact: project_types.hpp');
      expect(statSync(retired).isFile()).toBe(true);
      expect(run().status).toBe(0);
      expect(() => statSync(retired)).toThrow();
      expect(run('--check').status).toBe(0);
      const settingsSchema = JSON.parse(
        readFileSync(path.join(output, 'runtime-user-settings.schema.json'), 'utf8'),
      );
      expect(settingsSchema.required).toHaveLength(15);
      expect(settingsSchema.properties.schemaVersion.const).toBe(1);
      expect(settingsSchema.additionalProperties).toBe(false);
      const devices = settingsSchema.properties.inputBindings.additionalProperties.properties;
      const keyHeader = readFileSync(
        '../engine/include/noveltea/core/stage_controller_input.hpp',
        'utf8',
      );
      const keyNames = keyHeader.match(/stage_controller_key_names\{([\s\S]*?)\};/)?.[1];
      expect(keyNames).toBeDefined();
      const keys = Array.from(keyNames!.matchAll(/"([^"]*)"/g), (match) => match[1]!).filter(
        Boolean,
      );
      expect(devices.keyboard.anyOf[1].items.enum).toEqual([
        ...keys.filter((key) => !key.startsWith('gamepad_')),
        'wheel_up',
        'wheel_down',
      ]);
      expect(devices.gamepad.anyOf[1].items.enum).toEqual(
        keys.filter((key) => key.startsWith('gamepad_')),
      );
      for (const device of [devices.keyboard, devices.gamepad]) {
        expect(device.anyOf[0].type).toBe('null');
        expect(device.anyOf[1]).toMatchObject({ type: 'array', maxItems: 2, uniqueItems: true });
      }
      const target = path.join(output, 'contracts.json');
      const timestamp = statSync(target).mtimeMs;
      expect(run().status).toBe(0);
      expect(statSync(target).mtimeMs).toBe(timestamp);
      writeFileSync(target, readFileSync(target, 'utf8') + ' ');
      const stale = run('--check');
      expect(stale.status).toBe(1);
      expect(stale.stderr).toContain('Stale native schema artifact');
    } finally {
      rmSync(output, { recursive: true, force: true });
    }
  }, 240000);

  it('rejects semantics that JSON Schema would silently omit', () => {
    for (const schema of [
      z.string().trim(),
      z.string().refine((value) => value !== 'reserved'),
      z.string().transform((value) => value.length),
      z.string().overwrite((value) => value.toLowerCase()),
      z.object({ value: z.string() }).superRefine(() => {}),
    ]) {
      expect(() => generateNativeContracts({ Record: schema })).toThrow(/unregistered/i);
    }
  });

  it('fails closed on coercing primitives including nested definitions', () => {
    for (const [schema, path] of [
      [z.coerce.string(), 'Record'],
      [z.coerce.number(), 'Record'],
      [z.coerce.boolean(), 'Record'],
      [z.object({ nested: z.array(z.coerce.number()) }), 'Record/nested/element'],
    ] as const)
      expect(() => generateNativeContracts({ Record: schema })).toThrow(
        `Unsupported native coercion at ${path}`,
      );
  });

  it('rejects unknown operation IDs, unsupported Zod nodes, and non-JSON or dynamic defaults', () => {
    expect(() => nativeOperation('missing' as never, z.string().trim())).toThrow(/unregistered/i);
    expect(() => generateNativeContracts({ Record: z.date() })).toThrow(/unsupported/i);
    expect(() => generateNativeContracts({ Record: z.string().regex(/name/i) })).toThrow(
      /unsupported.*flags/i,
    );
    expect(() => generateNativeContracts({ Record: z.email() })).toThrow(/unsupported.*format/i);
    expect(() => generateNativeContracts({ Record: z.unknown().default(new Date()) })).toThrow(
      /non-JSON default/i,
    );
    let sequence = 0;
    expect(() => generateNativeContracts({ Record: z.number().default(() => sequence++) })).toThrow(
      /dynamic default/i,
    );
  });

  it('keeps UTF-16 length checks as explicit native semantics rather than code-point JSON Schema bounds', () => {
    const generated = generateNativeContracts({
      Record: z.object({ title: z.string().min(2).max(4) }),
    });
    expect(generated.schemas.Record).toHaveProperty('properties.title.x-native-utf16-length', {
      minimum: 2,
      maximum: 4,
    });
    expect(generated.schemas.Record).not.toHaveProperty('properties.title.minLength');
    expect(generated.operations).toContainEqual({ id: 'string.utf16-length', kind: 'refinement' });
  });

  it('preserves numeric and boolean literals in the native validation contracts', () => {
    const generated = generateNativeContracts({
      Record: z.object({ enabled: z.literal(true), version: z.literal(2) }),
    });
    expect(generated.schemas.Record).toHaveProperty('properties.enabled.const', true);
    expect(generated.schemas.Record).toHaveProperty('properties.version.const', 2);
    const record = generated.nodes[generated.roots.Record]!;
    expect(generated.nodes[record.children.enabled!]?.values).toEqual([true]);
    expect(generated.nodes[record.children.version!]?.values).toEqual([2]);
  });

  it('associates plural/select semantic operation IDs with the correct branches', () => {
    const generated = generateNativeContracts(nativeSchemaSources);
    const nodes = Object.values(generated.nodes);
    for (const [kind, expectedId] of [
      ['plural', 'localization.pattern.plural'],
      ['select', 'localization.pattern.select'],
    ] as const) {
      const branch = nodes.find(
        (node) =>
          node.type === 'object' &&
          node.children.kind &&
          generated.nodes[node.children.kind]?.values?.includes(kind) &&
          node.operations.some((operation) => operation.id === expectedId),
      );
      expect(branch, `Missing native semantic registration for ${kind}`).toBeDefined();
    }
  }, 30000);

  it('generates deterministic structural and semantic contracts for real recursive Map records', () => {
    const generated = generateNativeContracts({ MapRecord: mapRecordSchema });
    expect(generated).toEqual(generateNativeContracts({ MapRecord: mapRecordSchema }));
    expect(generated.schemas.MapRecord).toMatchObject({ $schema: expect.any(String) });
    expect(generated.operations.map((operation) => operation.id)).toEqual(
      expect.arrayContaining([
        'string.trim',
        'value.default',
        'lua.dependencies.unique',
        'lua.dependencies.empty',
      ]),
    );
    expect(generated.nodes[generated.roots.MapRecord]).toBeDefined();
  });
});
