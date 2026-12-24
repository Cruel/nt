// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, expect, it, vi } from 'vite-plus/test';
import { StageMeshInspector } from '@/editors/stages/inspector/StageMeshInspector';
import { StageOutputsPanel } from '@/editors/stages/inspector/StageOutputsPanel';
import { StageVisualInspector } from '@/editors/stages/inspector/StageVisualInspector';
import { commitStageOutputs } from '@/editors/stages/spatial-record-editing';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  stageDataSchema,
  type StageData,
  type StageNodeData,
} from '../../shared/project-schema/authoring-spatial';

vi.mock('@/editors/stages/spatial-record-editing', async (original) => ({
  ...(await original<typeof import('@/editors/stages/spatial-record-editing')>()),
  commitStageOutputs: vi.fn().mockResolvedValue({ ok: true, diagnostics: [] }),
}));

afterEach(() => {
  cleanup();
  vi.clearAllMocks();
});

type Target = NonNullable<StageData['outputs']>[number]['target'];
const camera = { compositionInstances: [], terminal: ['camera'] };
const stage = (target: Target, nodes: StageNodeData[] = []): StageData => ({
  kind: 'stage',
  space: 'canvas-2d',
  nodes: [{ id: 'camera', camera: { projection: 'canvas-2d' } }, ...nodes],
  outputs: [{ camera, target }],
});
const accepts = (data: StageData) => stageDataSchema.safeParse(data).success;

it('accepts one bounded surface size and one image per Node', () => {
  const surface = (size: object) =>
    accepts(stage({ kind: 'surface', surface: 'monitor', ...size } as Target));
  for (const size of [{}, { scale: 2 }, { width: 8192, height: 2048 }])
    expect(surface(size), JSON.stringify(size)).toBe(true);
  for (const size of [
    { scale: 0 },
    { scale: 2.01 },
    { width: 64 },
    { width: 1.5, height: 2 },
    { width: 8193, height: 1 },
    { width: 4097, height: 4096 },
    { scale: 1, width: 64, height: 64 },
  ])
    expect(surface(size), JSON.stringify(size)).toBe(false);

  const image = { $ref: { collection: 'assets' as const, id: 'photo' } };
  const target: Target = { kind: 'surface', surface: 'monitor' };
  const screenNode = { id: 'screen', visualOutput: { surface: 'monitor', flipX: true } };
  expect(accepts(stage(target, [screenNode]))).toBe(true);
  expect(accepts(stage(target, [{ ...screenNode, visual: { kind: 'image', image } }]))).toBe(false);
});

it('edits the size and exclusions of a surface output', () => {
  const show = (target: Target) => {
    cleanup();
    render(
      <StageOutputsPanel
        stageId="room"
        data={stage(target, [{ id: 'monitor' }, { id: 'desk', children: [{ id: 'lamp' }] }])}
        disabled={false}
        onError={vi.fn()}
      />,
    );
  };
  const committed = () => vi.mocked(commitStageOutputs).mock.lastCall?.[2]?.[0]?.target;
  const target: Target = { kind: 'surface', surface: 'feed', scale: 0.5 };

  show(target);
  fireEvent.change(screen.getByLabelText('Output 1 size mode'), { target: { value: 'fixed' } });
  expect(committed()).toEqual({ kind: 'surface', surface: 'feed', width: 1024, height: 576 });

  fireEvent.change(screen.getByLabelText('Output 1 hide a node'), {
    target: { value: 'desk/lamp' },
  });
  const exclude = [{ compositionInstances: [], terminal: ['desk', 'lamp'] }];
  expect(committed()).toEqual({ ...target, exclude });

  show({ ...target, exclude });
  const id = screen.getByLabelText('Output 1 surface ID');
  fireEvent.change(id, { target: { value: 'security' } });
  fireEvent.blur(id);
  expect(committed()).toEqual({ ...target, surface: 'security', exclude });
  fireEvent.click(screen.getByLabelText('Output 1 show desk/lamp again'));
  expect(committed()).toEqual(target);
});

it('replaces a Visual or Mesh image with a mirrored Stage Output', () => {
  const project = createAuthoringProject();
  const onCommitPatch = vi.fn().mockResolvedValue(true);
  const onCommit = vi.fn().mockResolvedValue(true);
  const visual = (node: StageNodeData) => (
    <StageVisualInspector
      node={node}
      space="canvas-2d"
      project={project}
      surfaces={['feed']}
      disabled={false}
      canFocusRegions={false}
      onCommitPatch={onCommitPatch}
    />
  );
  const view = render(visual({ id: 'screen', visualColor: '#ffffff' }));
  fireEvent.change(screen.getByLabelText('Source'), { target: { value: 'output' } });
  expect(onCommitPatch).toHaveBeenLastCalledWith(
    expect.objectContaining({
      visual: undefined,
      visualColor: undefined,
      visualOutput: { surface: 'feed' },
    }),
  );
  view.rerender(visual({ id: 'screen', visualOutput: { surface: 'feed' } }));
  fireEvent.click(screen.getByLabelText('Mirror Horizontally'));
  expect(onCommitPatch).toHaveBeenLastCalledWith({
    visualOutput: { surface: 'feed', flipX: true },
  });
  view.rerender(visual({ id: 'screen', visualOutput: { surface: 'gone' } }));
  expect(screen.getByRole('status').textContent).toContain('gone');

  const mesh: NonNullable<StageNodeData['mesh']> = {
    primitive: 'plane',
    texture: { $ref: { collection: 'assets', id: 'photo' } },
  };
  view.rerender(
    <StageMeshInspector
      node={{ id: 'screen', mesh }}
      mesh={mesh}
      project={project}
      surfaces={['feed']}
      disabled={false}
      onCommit={onCommit}
    />,
  );
  fireEvent.change(screen.getByLabelText('Stage Output'), { target: { value: 'feed' } });
  expect(onCommit).toHaveBeenLastCalledWith({ primitive: 'plane', output: { surface: 'feed' } });
});
