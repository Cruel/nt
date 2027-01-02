// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, expect, it, vi } from 'vite-plus/test';
import { StageMeshInspector } from '@/editors/stages/inspector/StageMeshInspector';
import { StageRoomContextBar } from '@/editors/stages/StageRoomContextBar';
import {
  compositionRooms,
  knownSiblingOutputs,
  missingStageSurfaces,
  stageRoomContexts,
} from '@/editors/stages/stage-room-contexts';
import { StageOutputsPanel } from '@/editors/stages/inspector/StageOutputsPanel';
import { StageVisualMaskField } from '@/editors/stages/inspector/StageVisualMaskField';
import { StageVisualInspector } from '@/editors/stages/inspector/StageVisualInspector';
import { commitStageOutputs } from '@/editors/stages/spatial-record-editing';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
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

it('reorders and removes repeated output Materials by position', () => {
  const data = stage({ kind: 'viewport' });
  const pass = (r: number) => ({
    material: { $ref: { collection: 'materials' as const, id: 'tint' } },
    parameters: {
      u_tint: {
        type: 'color' as const,
        source: {
          kind: 'literal' as const,
          value: { r, g: 1, b: 1, a: 1 },
        },
      },
    },
    textures: {},
  });
  const first = pass(0.25);
  const second = pass(0.75);
  data.outputs![0]!.postprocess = [first, second];
  render(
    <StageOutputsPanel
      project={createAuthoringProject()}
      stageId="room"
      data={data}
      disabled={false}
      onError={vi.fn()}
    />,
  );
  fireEvent.click(screen.getByLabelText('Move output 1 pass 2 up'));
  expect(vi.mocked(commitStageOutputs).mock.lastCall?.[2]?.[0]?.postprocess).toEqual([
    second,
    first,
  ]);
  // The default clock is never stored, and choosing it again removes the entry.
  const clock = screen.getByLabelText('Output 1 pass 2 clock');
  fireEvent.change(clock, { target: { value: 'unscaled' } });
  expect(vi.mocked(commitStageOutputs).mock.lastCall?.[2]?.[0]?.postprocess).toEqual([
    first,
    { ...second, clock: 'unscaled' },
  ]);
  fireEvent.change(clock, { target: { value: 'gameplay' } });
  expect(vi.mocked(commitStageOutputs).mock.lastCall?.[2]?.[0]?.postprocess).toEqual([
    first,
    second,
  ]);
  fireEvent.click(screen.getByLabelText('Remove output 1 pass 1'));
  expect(vi.mocked(commitStageOutputs).mock.lastCall?.[2]?.[0]?.postprocess).toEqual([second]);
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

  const forward = screen.getByLabelText('Output 1 forward input');
  expect(forward).not.toBeChecked();
  fireEvent.click(forward);
  expect(committed()).toEqual({ ...target, forwardInput: true });
  // Display only is the default, so withdrawing consent removes the field.
  show({ ...target, forwardInput: true });
  fireEvent.click(screen.getByLabelText('Output 1 forward input'));
  expect(committed()).toEqual(target);

  show(target);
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

  fireEvent.change(screen.getByLabelText('Output 1 color pipeline'), { target: { value: 'hdr' } });
  expect(vi.mocked(commitStageOutputs).mock.lastCall?.[2]?.[0]?.colorPipeline).toBe('hdr');
  cleanup();
  render(
    <StageOutputsPanel
      stageId="room"
      data={{
        ...stage(target, [{ id: 'monitor' }]),
        outputs: [{ camera, colorPipeline: 'hdr', target }],
      }}
      disabled={false}
      onError={vi.fn()}
    />,
  );
  fireEvent.change(screen.getByLabelText('Output 1 color pipeline'), { target: { value: 'sdr' } });
  expect(vi.mocked(commitStageOutputs).mock.lastCall?.[2]?.[0]?.colorPipeline).toBeUndefined();
});

it('enables bloom with defaults on HDR outputs and drops it with HDR', () => {
  const target: Target = { kind: 'surface', surface: 'feed' };
  const show = (output: object) => {
    cleanup();
    render(
      <StageOutputsPanel
        stageId="room"
        data={{ ...stage(target), outputs: [{ camera, target, ...output }] }}
        disabled={false}
        onError={vi.fn()}
      />,
    );
  };
  const committed = () => vi.mocked(commitStageOutputs).mock.lastCall?.[2]?.[0];

  show({});
  expect(screen.queryByLabelText('Output 1 bloom')).toBeNull();

  show({ colorPipeline: 'hdr' });
  fireEvent.click(screen.getByLabelText('Output 1 bloom'));
  expect(committed()?.bloom).toEqual({});

  show({ colorPipeline: 'hdr', bloom: { intensity: 2 } });
  const intensity = screen.getByLabelText('Output 1 bloom intensity');
  fireEvent.focus(intensity);
  fireEvent.change(intensity, { target: { value: '0.8' } });
  fireEvent.blur(intensity);
  expect(committed()?.bloom).toEqual({});
  fireEvent.change(screen.getByLabelText('Output 1 color pipeline'), { target: { value: 'sdr' } });
  expect(committed()).toEqual({ camera, target });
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

const mountOf = (slotId: string, id: string) => ({
  slotId,
  stage: { $ref: { collection: 'stages' as const, id } },
});
const roomProject = () => {
  const project = createAuthoringProject();
  const feed = (surface: string) => ({
    ...stage({ kind: 'surface', surface }),
    outputs: [{ camera, target: { kind: 'surface' as const, surface } }],
  });
  project.stages.wall = {
    id: 'wall',
    label: 'Wall',
    data: stage({ kind: 'viewport' }, [
      { id: 'screen', visualOutput: { surface: 'image', mount: 'cam' } },
      { id: 'panel', composition: { $ref: { collection: 'compositions', id: 'panel' } } },
    ]),
  };
  project.stages.street = { id: 'street', label: 'Street', data: feed('image') };
  project.stages.garden = { id: 'garden', label: 'Garden', data: feed('leaves') };
  project.compositions.panel = {
    id: 'panel',
    label: 'Panel',
    data: {
      kind: 'composition',
      nodes: [
        {
          id: 'glow',
          visualColor: '#ffffff',
          compositing: { mask: { output: { surface: 'leaves', mount: 'yard' } } },
        },
      ],
    },
  };
  const room = {
    id: 'hall',
    label: 'Hall',
    data: {
      ...defaultRoomData('Hall'),
      stages: [mountOf('view', 'wall'), mountOf('cam', 'street')],
    },
  };
  project.rooms.hall = room;
  project.rooms.office = {
    ...structuredClone(room),
    id: 'office',
    label: 'Office',
    data: {
      ...structuredClone(room.data),
      stages: [mountOf('main', 'wall'), mountOf('cam', 'street'), mountOf('yard', 'garden')],
    },
  };
  return { project, room };
};

it('finds sibling outputs per Room and what each context leaves out', () => {
  const { project, room } = roomProject();
  const contexts = stageRoomContexts(project, 'wall');
  expect(contexts.map(({ room: id, slot }) => `${id}/${slot}`).sort()).toEqual(
    [`${room.id}/view`, 'office/main'].sort(),
  );
  expect(knownSiblingOutputs(project, 'wall', contexts)).toEqual(
    expect.arrayContaining([
      { mount: 'cam', surface: 'image' },
      { mount: 'yard', surface: 'leaves' },
    ]),
  );
  const missing = (id?: string) =>
    missingStageSurfaces(
      project,
      project.stages.wall.data.nodes,
      [],
      contexts.find((context) => context.room === id)?.outputs ?? [],
    ).map(({ mount }) => mount);
  expect(missing()).toEqual(['cam', 'yard']);
  expect(missing(room.id)).toEqual(['yard']);
  expect(missing('office')).toEqual([]);
  expect(
    compositionRooms(project, 'panel')
      .map(({ id }) => id)
      .sort(),
  ).toEqual([room.id, 'office'].sort());
});

it('offers an explicit Room context without blocking the preview', () => {
  const { project } = roomProject();
  const contexts = stageRoomContexts(project, 'wall');
  const office = contexts.find((context) => context.room === 'office')!;
  const onSelect = vi.fn();
  const bar = (missing: { surface: string; mount?: string }[], selected: typeof office | null) => (
    <StageRoomContextBar
      missing={missing}
      contexts={contexts}
      selected={selected}
      onSelect={onSelect}
    />
  );
  const view = render(bar([{ surface: 'image', mount: 'cam' }], null));
  expect(screen.getByRole('status').textContent).toContain('cam / image');
  const select = screen.getByLabelText('Preview in Room');
  fireEvent.change(select, { target: { value: 'office/main' } });
  expect(onSelect).toHaveBeenLastCalledWith(office);
  view.rerender(bar([], office));
  expect(screen.queryByRole('status')).toBeNull();
  fireEvent.change(select, { target: { value: '' } });
  expect(onSelect).toHaveBeenLastCalledWith(null);
  view.rerender(bar([], null));
  expect(screen.queryByLabelText('Preview in Room')).toBeNull();
});

it('swaps a Visual Mask image for a sibling output and keeps its settings', () => {
  const onCommit = vi.fn().mockResolvedValue(true);
  const image = { $ref: { collection: 'assets' as const, id: 'photo' } };
  const mask = { image, channel: 'r' as const, invert: true };
  const node = { id: 'screen', visualColor: '#ffffff', compositing: { mask } };
  render(
    <StageVisualMaskField
      node={node}
      project={createAuthoringProject()}
      value={mask}
      surfaces={['feed']}
      siblings={[{ mount: 'cam', surface: 'image' }]}
      disabled={false}
      onCommit={onCommit}
    />,
  );
  fireEvent.change(screen.getByLabelText('Stage Output'), { target: { value: 'cam/image' } });
  const output = { surface: 'image', mount: 'cam' };
  expect(onCommit).toHaveBeenLastCalledWith({ channel: 'r', invert: true, output });
  const target: Target = { kind: 'viewport' };
  expect(accepts(stage(target, [{ ...node, compositing: { mask: { output } } }]))).toBe(true);
  expect(accepts(stage(target, [{ ...node, compositing: { mask: { image, output } } }]))).toBe(
    false,
  );
  expect(accepts(stage(target, [{ ...node, compositing: { mask: {} } }]))).toBe(false);
});

it('inspects one output, explains blocked modes and never edits the Stage', () => {
  const data = stage({ kind: 'viewport' });
  data.outputs = [
    { camera, target: { kind: 'viewport' } },
    { camera, target: { kind: 'surface', surface: 'feed' }, colorPipeline: 'hdr' },
  ];
  const report = {
    index: 1,
    mode: 'final' as const,
    resolved: true,
    width: 640,
    height: 360,
    requestedPipeline: 'hdr' as const,
    effectivePipeline: 'sdr' as const,
    format: 'rgba8' as const,
    passes: 2,
    bytes: 2 * 1024 * 1024,
    fallbackReason: 'no float targets',
    failure: '',
    unavailable: {
      final: null,
      'no-postprocess': null,
      'bloom-threshold': 'hdr-fallback' as const,
      bloom: 'hdr-fallback' as const,
      'hdr-intensity': 'hdr-fallback' as const,
    },
  };
  const onChange = vi.fn();
  const show = (target: Parameters<typeof onChange>[0], reported: typeof report | null) => {
    cleanup();
    render(
      <StageOutputsPanel
        stageId="room"
        data={data}
        disabled={false}
        onError={vi.fn()}
        inspection={{ target, report: reported, onChange }}
      />,
    );
  };

  show(null, null);
  fireEvent.click(screen.getByLabelText('Inspect output 2'));
  expect(onChange).toHaveBeenLastCalledWith({ index: 1, mode: 'final' });

  show({ index: 1, mode: 'final' }, report);
  const mode = screen.getByLabelText('Output 2 inspected image');
  for (const [name, blocked] of [
    ['Final', false],
    ['No Postprocess', false],
    ['Bloom Threshold', true],
    ['Bloom', true],
    ['HDR Intensity', true],
  ] as const)
    expect(screen.getByRole<HTMLOptionElement>('option', { name }).disabled, name).toBe(blocked);
  for (const text of ['640 × 360', 'HDR requested, SDR used', 'RGBA8', '2.0 MiB'])
    expect(screen.getByText(text)).toBeInTheDocument();
  expect(screen.getByText('HDR fallback: no float targets')).toBeInTheDocument();
  fireEvent.change(mode, { target: { value: 'no-postprocess' } });
  expect(onChange).toHaveBeenLastCalledWith({ index: 1, mode: 'no-postprocess' });

  // An answer for the previously selected output says nothing about this one.
  show({ index: 0, mode: 'final' }, report);
  expect(screen.queryByText('640 × 360')).toBeNull();

  expect(commitStageOutputs).not.toHaveBeenCalled();
  show({ index: 1, mode: 'final' }, report);
  fireEvent.click(screen.getByLabelText('Remove output 1'));
  expect(onChange).toHaveBeenLastCalledWith(null);
});

it('shares one namespace between viewport IDs and surface names', () => {
  const viewport: Target = { kind: 'viewport' };
  type Output = NonNullable<StageData['outputs']>[number];
  const data = (...outputs: Omit<Output, 'camera'>[]): StageData => ({
    ...stage(viewport),
    outputs: outputs.map((output) => ({ camera, ...output })),
  });
  const paths = (value: StageData) =>
    stageDataSchema.safeParse(value).error?.issues.map((issue) => issue.path.join('.'));
  const feed = { target: { kind: 'surface', surface: 'feed' } as const };
  expect(accepts(data({ id: 'main', target: viewport }, { target: viewport }, feed))).toBe(true);
  expect(paths(data({ id: 'feed', target: viewport }, feed))).toEqual(['outputs.1.target.surface']);
  expect(paths(data(feed, { id: 'feed', target: viewport }))).toEqual(['outputs.1.id']);
  expect(paths(data({ id: 'other', ...feed }))).toEqual(['outputs.0.id']);
});

it('edits viewport IDs, reports duplicate names at the field and lists nested Cameras', () => {
  const nested = { id: 'rig', children: [{ id: 'close', camera: { projection: 'canvas-2d' } }] };
  const show = (id?: string) => {
    cleanup();
    render(
      <StageOutputsPanel
        stageId="room"
        data={{
          ...stage({ kind: 'viewport' }, [nested as StageNodeData]),
          outputs: [
            { ...(id && { id }), camera, target: { kind: 'viewport' } },
            { camera, target: { kind: 'surface', surface: 'feed' } },
          ],
        }}
        disabled={false}
        onError={vi.fn()}
      />,
    );
  };
  const committed = () => vi.mocked(commitStageOutputs).mock.lastCall?.[2]?.[0];
  const type = (label: string, value: string) => {
    const field = screen.getByLabelText(label);
    fireEvent.change(field, { target: { value } });
    fireEvent.blur(field);
    return field;
  };

  show();
  const field = type('Output 1 viewport ID', 'feed');
  expect(field.getAttribute('aria-invalid')).toBe('true');
  expect(screen.getByRole('alert').textContent).toContain('feed');
  type('Output 1 viewport ID', 'Not an ID');
  expect(screen.getByRole('alert')).toBeTruthy();
  expect(commitStageOutputs).not.toHaveBeenCalled();
  type('Output 1 viewport ID', 'main');
  expect(committed()).toEqual({ id: 'main', camera, target: { kind: 'viewport' } });

  show('main');
  type('Output 2 surface ID', 'main');
  expect(screen.getByRole('alert').textContent).toContain('main');
  type('Output 1 viewport ID', '');
  expect(committed()).toEqual({ camera, target: { kind: 'viewport' } });
  fireEvent.change(screen.getByLabelText('Output 1 camera'), { target: { value: 'rig/close' } });
  expect(committed()?.camera.terminal).toEqual(['rig', 'close']);
  // The selector survives a change of target kind.
  fireEvent.change(screen.getByLabelText('Output 1 target'), { target: { value: 'surface' } });
  expect(committed()).toEqual({ camera, target: { kind: 'surface', surface: 'main' } });
});
