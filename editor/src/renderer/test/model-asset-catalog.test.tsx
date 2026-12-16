import { act, renderHook, waitFor } from '@testing-library/react';
import { afterEach, beforeEach, expect, it, vi } from 'vite-plus/test';
import { useModelAssetCatalog } from '@/editors/assets/useVrmaClips';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import type { ModelAssetInspection } from '../../shared/model-asset-inspection';
import type { ProjectWorkspaceWatchEvent } from '../../shared/project-watch-events';

beforeEach(() => {
  useCommandStore.getState().resetCommandHistory();
  useProjectStore.getState().clearProject();
});
afterEach(() => {
  Reflect.deleteProperty(window.noveltea, 'nativeProjectInspectModelAsset');
  vi.restoreAllMocks();
});

it('retains admitted Model and VRMA choices across unrelated revisions and refreshes only affected sources', async () => {
  const project = createAuthoringProject();
  for (const [id, path] of [
    ['avatar', 'assets/avatar.gltf'],
    ['motion', 'assets/motion.vrma'],
  ] as const) {
    project.assets[id] = {
      id,
      label: id,
      data: {
        kind: 'model',
        source: { type: 'project-file', path },
        aliases: [],
        imageMetadata: null,
        ...(id === 'avatar' ? { modelDependencies: ['assets/avatar.bin'] } : {}),
      },
    };
  }
  admitNativeRendererCommandFixture(project);
  const session = useProjectStore.getState().projectSessionId!;
  let motionName = 'Walk';
  const inspection = vi.fn(
    async (_session: string, _revision: number, id: string): Promise<ModelAssetInspection> => ({
      ok: true,
      diagnostics: [],
      model: {
        sourceRevision: 'sha256:' + 'a'.repeat(64),
        defaultScene: id === 'motion' ? null : 0,
        animationOnly: id === 'motion',
        scenes: id === 'motion' ? [] : [{ name: 'Main', roots: [] }],
        nodes: [],
        clips: [],
        cameras: [],
        materials: [],
        images: [],
        dependencies: [],
        bindings: [],
        ...(id === 'motion'
          ? {
              vrmaClips: [
                { name: motionName, durationSeconds: 1, hasBoneTracks: true, expressions: [] },
              ],
            }
          : {}),
      },
    }),
  );
  Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
    configurable: true,
    value: inspection,
  });
  const { result, rerender } = renderHook(({ enabled }) => useModelAssetCatalog(enabled), {
    initialProps: { enabled: true },
  });
  await waitFor(() => expect(result.current.vrmaClips[0]?.clip).toBe('Walk'));
  expect(result.current.renderableAssetIds).toEqual(['avatar']);
  expect(inspection.mock.calls.map((call) => call[2])).toEqual(['avatar', 'motion']);
  act(() => useCommandStore.setState({ nativeWorkingRevision: 1 }));
  expect(result.current.vrmaClips[0]?.clip).toBe('Walk');
  expect(inspection).toHaveBeenCalledTimes(2);
  rerender({ enabled: false });
  rerender({ enabled: true });
  expect(result.current.vrmaClips[0]?.clip).toBe('Walk');
  expect(inspection).toHaveBeenCalledTimes(2);
  const callback = vi.mocked(window.noveltea.onProjectWorkspaceChanged).mock.calls.at(-1)?.[0];
  expect(callback).toBeDefined();
  const change = (file: string): ProjectWorkspaceWatchEvent => ({
    projectSessionId: session,
    changedPaths: [file],
    authoringChangedPaths: [],
    assetChangedPaths: [file],
  });
  act(() => callback!(change('assets/avatar.bin')));
  await waitFor(() => expect(inspection).toHaveBeenCalledTimes(3));
  expect(inspection.mock.calls.at(-1)?.[2]).toBe('avatar');
  await waitFor(() => expect(result.current.renderableAssetIds).toEqual(['avatar']));
  expect(result.current.vrmaClips[0]?.clip).toBe('Walk');
  motionName = 'Run';
  act(() => callback!(change('assets/motion.vrma')));
  await waitFor(() => expect(result.current.vrmaClips[0]?.clip).toBe('Run'));
  expect(inspection.mock.calls.at(-1)?.[2]).toBe('motion');
  expect(inspection).toHaveBeenCalledTimes(4);
});
