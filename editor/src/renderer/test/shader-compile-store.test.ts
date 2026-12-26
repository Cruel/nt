import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { useProjectStore } from '@/project/project-store';
import { useShaderCompileStore } from '@/shaders/shader-compile-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';

describe('shader compile store', () => {
  const compileShaders = vi.fn<typeof window.noveltea.compileShaders>();

  beforeEach(() => {
    useShaderCompileStore.getState().clear();
    compileShaders.mockReset();
    vi.stubGlobal('window', { noveltea: { compileShaders } });
  });

  afterEach(() => {
    useProjectStore.getState().clearProject();
    vi.unstubAllGlobals();
  });

  it('clears prior derived outputs before a new compile and keeps authoring state untouched on failure', async () => {
    const { loadProjectDocument } = useProjectStore.getState();
    expect(
      loadProjectDocument({
        document: createAuthoringProject(),
        projectPath: '/mock/project',
        projectFilePath: '/mock/project/project.yaml',
        projectSessionId: '11111111-1111-4111-8111-111111111111',
      }),
    ).toBe(true);
    const original = structuredClone(useProjectStore.getState().document);
    useShaderCompileStore.setState({
      outputs: [
        {
          program: 'old-program',
          programIdentity: 'old-identity',
          stage: 'fragment',
          variant: 'glsl-330',
          sourceIdentity: 'project:/shaders/old.fs.sc',
          dependencies: [],
          dependencyRevisions: [],
          outputPath: '/tmp/old.fs.bin',
          runtimePath: 'project:/shaders/derived/glsl-330/old.fs.bin',
          cacheKey: 'old-cache',
          byteHash: `sha256:${'a'.repeat(64)}`,
          byteSize: 4,
          reflectedInputs: [],
          cacheHit: false,
        },
      ],
    });
    let rejectCompile: (reason: Error) => void = () => undefined;
    compileShaders.mockReturnValue(
      new Promise((_, reject) => {
        rejectCompile = reject;
      }),
    );

    const compile = useShaderCompileStore.getState().runCompile({
      schema: 'noveltea.shader-source-programs',
      programs: {},
    });

    expect(useShaderCompileStore.getState().outputs).toEqual([]);
    expect(useProjectStore.getState().document).toEqual(original);
    rejectCompile(new Error('compile IPC failed'));
    await expect(compile).resolves.toMatchObject({ success: false, error: 'compile IPC failed' });
    expect(useShaderCompileStore.getState().outputs).toEqual([]);
    expect(useProjectStore.getState().document).toEqual(original);
  });
});
