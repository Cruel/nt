import { mkdtemp, mkdir, rm, symlink, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { describe, expect, it } from 'vite-plus/test';
import { createNodeRuntimeArtifactPaths } from '../../main/services/node-runtime-artifact-adapters';
import { parseShaderCompileResponse } from '../../shared/shader-compile-contract';

describe('shader include absence proofs', () => {
  it('accepts native negative dependency revisions without losing location information', () => {
    const response = parseShaderCompileResponse({
      ok: true,
      success: true,
      diagnostics: [{ severity: 'warning', message: 'include', line: 3 }],
      outputs: [
        {
          program: 'program',
          programIdentity: 'identity',
          stage: 'vertex',
          variant: 'glsl-330',
          sourceIdentity: 'engine:/vs_quad.sc',
          dependencies: ['engine:/varying.def.sc'],
          dependencyRevisions: [
            { identity: 'project:/shaders/bgfx_shader.sh', contentHash: 'absent' },
            { identity: 'engine:/varying.def.sc', contentHash: `sha256:${'a'.repeat(64)}` },
          ],
          outputPath: '/tmp/shader.bin',
          runtimePath: 'project:/shaders/derived/glsl-330/shader.bin',
          cacheKey: 'key',
          byteHash: `sha256:${'b'.repeat(64)}`,
          byteSize: 1,
          reflectedInputs: [],
          cacheHit: false,
        },
      ],
    });
    expect(response.success).toBe(true);
    expect(response.outputs[0]?.dependencyRevisions[0]?.contentHash).toBe('absent');
    expect(response.diagnostics[0]?.line).toBe(3);
  });

  it('proves absence but rejects an appeared include, unsafe path, and symlink', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-shader-absence-'));
    try {
      await mkdir(path.join(root, 'shaders'));
      const paths = createNodeRuntimeArtifactPaths();
      const read = paths.readProjectTextSources!.bind(paths);
      const entry = (projectRelativePath: string) => ({
        assetId: 'include',
        projectRelativePath,
        expectedContentHash: 'absent' as const,
      });
      expect(await read(root, [entry('shaders/include.sc')])).toEqual([
        { status: 'absent', assetId: 'include' },
      ]);
      await writeFile(path.join(root, 'shaders/include.sc'), 'present');
      expect(await read(root, [entry('shaders/include.sc')])).toEqual([
        { status: 'unavailable', assetId: 'include' },
      ]);
      expect(await read(root, [entry('../include.sc')])).toEqual([
        { status: 'unavailable', assetId: 'include' },
      ]);
      if (process.platform !== 'win32') {
        await symlink(path.join(root, 'missing'), path.join(root, 'shaders/alias'));
        expect(await read(root, [entry('shaders/alias/include.sc')])).toEqual([
          { status: 'unavailable', assetId: 'include' },
        ]);
      }
    } finally {
      await rm(root, { recursive: true, force: true });
    }
  });
});
