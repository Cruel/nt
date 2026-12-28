import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { MaterialEditor } from '@/editors/materials/MaterialEditor';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { projectEdits } from '@/commands/project-editing';
import { useProjectSourceStore } from '@/project/project-source-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import {
  admitNativeRendererCommandFixture,
  holdFirstNativeProjectPatch,
} from '../test-support/native-acknowledged-command-fixture';

vi.mock('@/material-preview/MaterialPreview', () => ({
  MaterialPreview: ({ materialId }: { materialId: string }) => <div>{`preview:${materialId}`}</div>,
}));

vi.mock('@/preview/DerivedPreviewPane', () => ({
  DerivedPreviewPane: ({
    root,
    inputs,
  }: {
    root: { kind: string; recordId: string };
    inputs: { shape: string };
  }) => <div>{`native:${root.kind}:${root.recordId}:${inputs.shape}`}</div>,
}));

const previewResourceState = vi.hoisted(() => ({ value: null as unknown }));

vi.mock('@/material-preview/material-preview-provider', () => ({
  useMaterialPreviewResource: () => previewResourceState.value,
}));

function materialTab(id: string): WorkbenchTab {
  return {
    id: `tab:material-detail:materials:${id}`,
    title: id,
    editorType: 'material-detail',
    resource: {
      kind: 'record',
      stableId: `record:materials:${id}`,
      collection: 'materials',
      entityId: id,
    },
  };
}

beforeEach(() => {
  previewResourceState.value = null;
  useProjectStore.getState().clearProject();
  useProjectSourceStore.getState().clear();
  useWorkbenchStore.getState().resetWorkbench();
});

describe('focused Material editor', () => {
  it('authors the coupled MToon pipeline through native history', async () => {
    const project = createAuthoringProject();
    project.materials.toon = {
      id: 'toon',
      label: 'Toon',
      data: defaultMaterialData('Toon', 'engine-3d-mtoon'),
    };
    admitNativeRendererCommandFixture(project);
    render(<MaterialEditor tab={materialTab('toon')} />);
    const read = () =>
      useProjectStore.getState().admittedProject!.materials.toon!.data.parameters.u_mtoonPipeline
        ?.value;
    expect(screen.getByText('native:material-preview:toon:cube')).toBeInTheDocument();
    fireEvent.click(screen.getByLabelText('Transparent with Z write'));
    await waitFor(() => expect(read()).toEqual([1, 0, 0, 0]));
    fireEvent.change(screen.getByLabelText('Render queue offset'), { target: { value: '5' } });
    await waitFor(() => expect(read()).toEqual([1, 5, 0, 0]));
    fireEvent.change(screen.getByLabelText('Outline mode'), { target: { value: '2' } });
    await waitFor(() => expect(read()).toEqual([1, 5, 2, 0]));
    fireEvent.change(screen.getByLabelText('Outline width'), { target: { value: '0.05' } });
    await waitFor(() => expect(read()).toEqual([1, 5, 2, 0.05]));
    fireEvent.click(screen.getByLabelText('Transparent with Z write'));
    await waitFor(() => expect(read()).toEqual([0, 0, 2, 0.05]));
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read()).toEqual([1, 5, 2, 0.05]);
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read()).toEqual([0, 0, 2, 0.05]);
  });
  it('authors independent MToon parameters and textures through native history', async () => {
    const project = createAuthoringProject();
    project.materials.toon = {
      id: 'toon',
      label: 'Toon',
      data: defaultMaterialData('Toon', 'engine-3d-mtoon'),
    };
    project.assets.paint = {
      id: 'paint',
      label: 'Paint',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/paint.png' },
        aliases: [],
        imageMetadata: { width: 1, height: 1, hasAlpha: true, orientation: 1 },
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<MaterialEditor tab={materialTab('toon')} />);
    const read = () => useProjectStore.getState().admittedProject!.materials.toon!.data;
    const initial = structuredClone(read());
    // Parameter/texture drafts share map-level field sessions. Close each
    // session explicitly so timing-dependent coalescing cannot change the
    // number of distinct edits this round-trip exercises.
    const flush = async (family: 'parameters' | 'textures') => {
      const path = '/materials/toon/data/' + family;
      await act(async () => {
        projectEdits.endFieldSession(path);
        expect(await projectEdits.flushField(path)).toBe(true);
      });
    };
    const parameters = {
      u_baseColorFactor: [0.5, 0.6, 0.7, 1],
      u_mtoonShading: [-0.2, 0.8, 0.7, 0.6],
    };
    for (const [name, value] of Object.entries(parameters)) {
      const row = screen
        .getByText(name + ' · vec4', { exact: true })
        .closest<HTMLElement>('.grid')!;
      const field = within(row).getByRole('textbox');
      fireEvent.change(field, { target: { value: value.join(', ') } });
      fireEvent.blur(field);
      await waitFor(() => expect(read().parameters[name]?.value).toEqual(value));
      await flush('parameters');
    }
    const samplers = ['s_baseColor', 's_mtoonShadingShift'];
    const user = userEvent.setup();
    const textureSection = within(
      document.querySelector<HTMLElement>('[data-workbench-anchor="material.textures"]')!,
    );
    for (const name of samplers) {
      const row = textureSection.getByText(name, { exact: true }).closest<HTMLElement>('.grid')!;
      await user.click(within(row).getAllByRole('combobox')[0]!);
      await user.click(await screen.findByRole('option', { name: 'Paint (paint)' }));
      await waitFor(() =>
        expect(read().textures[name]?.source).toEqual({
          $ref: { collection: 'assets', id: 'paint' },
        }),
      );
      await flush('textures');
    }
    expect(read().parameters).toMatchObject({
      u_baseColorFactor: { value: parameters.u_baseColorFactor },
      u_mtoonShading: { value: parameters.u_mtoonShading },
    });
    expect(read().textures).toMatchObject({
      s_baseColor: { source: { $ref: { collection: 'assets', id: 'paint' } } },
      s_mtoonShadingShift: { source: { $ref: { collection: 'assets', id: 'paint' } } },
    });
    const final = structuredClone(read());
    for (let i = 0; i < Object.keys(parameters).length + samplers.length; i++)
      await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read()).toEqual(initial);
    for (let i = 0; i < Object.keys(parameters).length + samplers.length; i++)
      await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read()).toEqual(final);
    expect(screen.getByText('native:material-preview:toon:cube')).toBeInTheDocument();
  }, 45_000);
  it('edits sparse Engine3D pipeline fields and resets them through native history', async () => {
    const project = createAuthoringProject();
    project.materials.base = {
      id: 'base',
      label: 'Base',
      data: {
        ...defaultMaterialData('Base', 'engine-3d-pbr'),
        alphaMode: 'mask',
        doubleSided: true,
      },
    };
    project.materials.child = {
      id: 'child',
      label: 'Child',
      data: {
        ...defaultMaterialData('Child'),
        base: { kind: 'material', material: { $ref: { collection: 'materials', id: 'base' } } },
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<MaterialEditor tab={materialTab('child')} />);
    const read = () => useProjectStore.getState().admittedProject!.materials.child!.data;
    expect(screen.getByLabelText('Alpha mode')).toHaveValue('');
    fireEvent.change(screen.getByLabelText('Alpha mode'), { target: { value: 'opaque' } });
    await waitFor(() => expect(read().alphaMode).toBe('opaque'));
    fireEvent.change(screen.getByLabelText('Double sided'), { target: { value: 'false' } });
    await waitFor(() => expect(read().doubleSided).toBe(false));
    fireEvent.change(screen.getByLabelText('Alpha cutoff'), { target: { value: '0.25' } });
    fireEvent.blur(screen.getByLabelText('Alpha cutoff'));
    await waitFor(() => expect(read().alphaCutoff).toBe(0.25));
    fireEvent.change(screen.getByLabelText('Alpha mode'), { target: { value: '' } });
    await waitFor(() => expect(read().alphaMode).toBeUndefined());
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read().alphaMode).toBe('opaque');
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read().alphaMode).toBeUndefined();
  });
  it('edits sparse scene shaderOutput with inheritance and hides it on SDR-only postprocess Materials', async () => {
    const project = createAuthoringProject();
    project.materials.base = {
      id: 'base',
      label: 'Base',
      data: {
        ...defaultMaterialData('Base', 'engine-2d'),
        shaderOutput: 'sdr-and-linear-hdr',
        shader: { fragment: { kind: 'project', path: 'shaders/dual.fs.sc' } },
      },
    };
    project.materials.child = {
      id: 'child',
      label: 'Child',
      data: {
        ...defaultMaterialData('Child'),
        base: { kind: 'material', material: { $ref: { collection: 'materials', id: 'base' } } },
      },
    };
    project.materials.post = {
      id: 'post',
      label: 'Post',
      data: defaultMaterialData('Post', 'postprocess-tint'),
    };
    admitNativeRendererCommandFixture(project);
    const view = render(<MaterialEditor key="child" tab={materialTab('child')} />);
    const read = () => useProjectStore.getState().admittedProject!.materials.child!.data;
    expect(screen.getByLabelText('Shader output')).toHaveValue('');
    expect(screen.getByText('u_outputPipeline')).toBeInTheDocument();
    fireEvent.change(screen.getByLabelText('Shader output'), { target: { value: 'sdr' } });
    await waitFor(() => expect(read().shaderOutput).toBe('sdr'));
    fireEvent.change(screen.getByLabelText('Shader output'), { target: { value: '' } });
    await waitFor(() => expect(read().shaderOutput).toBeUndefined());
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read().shaderOutput).toBe('sdr');
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read().shaderOutput).toBeUndefined();
    view.rerender(<MaterialEditor key="post" tab={materialTab('post')} />);
    expect(screen.queryByLabelText('Shader output')).not.toBeInTheDocument();
  });
  it('persists inherited Engine3D preview shape through native undo and redo, retaining 2D previews', async () => {
    const project = createAuthoringProject();
    project.materials.base = {
      id: 'base',
      label: 'Base',
      data: { ...defaultMaterialData('Base', 'engine-3d-pbr'), preview: { geometry: 'plane' } },
    };
    project.materials.child = {
      id: 'child',
      label: 'Child',
      data: {
        ...defaultMaterialData('Child'),
        base: { kind: 'material', material: { $ref: { collection: 'materials', id: 'base' } } },
      },
    };
    project.materials.flat = {
      id: 'flat',
      label: 'Flat',
      data: defaultMaterialData('Flat', 'engine-2d'),
    };
    admitNativeRendererCommandFixture(project);
    const view = render(<MaterialEditor key="child" tab={materialTab('child')} />);
    expect(screen.getByText('native:material-preview:child:plane')).toBeInTheDocument();
    expect(screen.queryByText('preview:child')).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Cube' }));
    const read = () => useProjectStore.getState().admittedProject!.materials.child!.data;
    await waitFor(() => expect(read().preview?.geometry).toBe('cube'));
    expect(screen.getByText('native:material-preview:child:cube')).toBeInTheDocument();
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read().preview?.geometry).toBeUndefined();
    expect(screen.getByText('native:material-preview:child:plane')).toBeInTheDocument();
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read().preview?.geometry).toBe('cube');
    view.rerender(<MaterialEditor key="flat" tab={materialTab('flat')} />);
    expect(screen.getByText('preview:flat')).toBeInTheDocument();
    expect(screen.queryByText(/native:material-preview/)).not.toBeInTheDocument();
  });
  it('keeps shader paths and independent parameters visible during a delayed native acknowledgment', async () => {
    const project = createAuthoringProject();
    project.materials.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        ...defaultMaterialData('Panel', 'postprocess-tint'),
        parameters: { u_tint: { value: [0.2, 0.3, 0.4, 1] } },
      },
    };
    const native = admitNativeRendererCommandFixture(project);
    const held = holdFirstNativeProjectPatch();
    render(<MaterialEditor tab={materialTab('panel')} />);

    const shader = screen.getByText('Shader Sources').closest('section')!.querySelector('input')!;
    fireEvent.change(shader, { target: { value: 'shaders/panel.vs.sc' } });
    expect(shader).toHaveValue('shaders/panel.vs.sc');
    await waitFor(() => expect(held.isHeld()).toBe(true));
    await new Promise((resolve) => setTimeout(resolve, 1000));
    expect(shader).toHaveValue('shaders/panel.vs.sc');
    const tint = screen.getByDisplayValue('0.2, 0.3, 0.4, 1');
    fireEvent.change(tint, { target: { value: '0.1, 0.2, 0.3, 1' } });
    expect(tint).toHaveValue('0.1, 0.2, 0.3, 1');
    expect(native.patch).not.toHaveBeenCalled();

    await act(async () => held.release());
    await waitFor(() => {
      expect(useProjectStore.getState().document).toMatchObject({
        materials: {
          panel: {
            data: {
              shader: { vertex: { kind: 'project', path: 'shaders/panel.vs.sc' } },
              parameters: { u_tint: { value: [0.1, 0.2, 0.3, 1] } },
            },
          },
        },
      });
    });
    expect(native.patch.mock.calls.length).toBeLessThanOrEqual(2);
  });

  it('shows effective inherited values with provenance and opens built-in shader source read-only', () => {
    const project = createAuthoringProject();
    project.materials.base = {
      id: 'base',
      label: 'Base',
      data: {
        ...defaultMaterialData('Base', 'postprocess-tint'),
        parameters: { u_tint: { value: [0.2, 0.3, 0.4, 1] } },
      },
    };
    project.materials.child = {
      id: 'child',
      label: 'Child',
      data: {
        ...defaultMaterialData('Child'),
        base: { kind: 'material', material: { $ref: { collection: 'materials', id: 'base' } } },
      },
    };
    useProjectStore.getState().loadUnsavedProjectDocument(project);

    render(<MaterialEditor tab={materialTab('child')} />);

    expect(screen.getByText('Tint')).toBeInTheDocument();
    expect(screen.getByText('u_tint · color')).toBeInTheDocument();
    expect(screen.getByText('Base: Base')).toBeInTheDocument();
    fireEvent.click(screen.getAllByRole('button', { name: 'Open source' })[0]!);
    expect(
      useWorkbenchStore.getState().tabsById[
        'tab:engine-shader-source:engine:/vs_postprocess_tint.sc:material:child'
      ],
    ).toMatchObject({ editorType: 'engine-shader-source' });
  });

  it('offers only the interpretations a built-in 3D slot permits', () => {
    const project = createAuthoringProject();
    project.materials.mesh = {
      id: 'mesh',
      label: 'Mesh',
      data: defaultMaterialData('Mesh', 'engine-3d-pbr'),
    };
    useProjectStore.getState().loadUnsavedProjectDocument(project);

    render(<MaterialEditor tab={materialTab('mesh')} />);

    const colorSpace = screen.getByRole('combobox', { name: 'Color space of s_baseColor' });
    expect(colorSpace).toHaveTextContent('sRGB');
    expect(colorSpace).toBeDisabled();
    expect(screen.getByRole('combobox', { name: 'Color space of s_normal' })).toHaveTextContent(
      'Linear',
    );
  });

  it('shows the renderer-owned Engine2D draw texture as a read-only Renderer Input with policy controls', () => {
    const project = createAuthoringProject();
    project.materials.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        ...defaultMaterialData('Panel', 'engine-2d'),
        textures: { s_texColor: { address: 'repeat', filter: 'nearest' } },
      },
    };
    project.assets['texture-one'] = {
      id: 'texture-one',
      label: 'Texture One',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/texture-one.png' },
        aliases: [],
        sampling: 'linear',
        byteSize: 1,
        contentHash: `sha256:${'a'.repeat(64)}`,
        imageMetadata: { width: 1, height: 1, hasAlpha: true, orientation: 1 },
      },
    };
    project.assets['texture-two'] = {
      id: 'texture-two',
      label: 'Texture Two',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/texture-two.png' },
        aliases: [],
        sampling: 'linear',
        byteSize: 1,
        contentHash: `sha256:${'b'.repeat(64)}`,
        imageMetadata: { width: 1, height: 1, hasAlpha: true, orientation: 1 },
      },
    };
    useProjectStore.getState().loadUnsavedProjectDocument(project);

    render(<MaterialEditor tab={materialTab('panel')} />);

    expect(screen.queryByText('Texture One (texture-one)')).not.toBeInTheDocument();
    expect(screen.queryByText('Texture Two (texture-two)')).not.toBeInTheDocument();

    expect(screen.queryByText('No texture')).not.toBeInTheDocument();
    expect(screen.getByText('Renderer Inputs')).toBeInTheDocument();
    expect(screen.getByText('s_texColor')).toBeInTheDocument();
    expect(screen.getByText(/engine\.draw_texture/)).toBeInTheDocument();
    expect(screen.getByText(/stage 0/)).toBeInTheDocument();
    expect(screen.queryByText('Orphaned texture: s_texColor')).not.toBeInTheDocument();
  });

  it('declares and edits a Curve and a Gradient through native history', async () => {
    const project = createAuthoringProject();
    project.materials.ramp = {
      id: 'ramp',
      label: 'Ramp',
      data: {
        ...defaultMaterialData('Ramp', 'engine-2d'),
        shader: { fragment: { kind: 'project', path: 'shaders/ramp.fs.sc' } },
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<MaterialEditor tab={materialTab('ramp')} />);
    const read = (name: string) =>
      useProjectStore.getState().admittedProject!.materials.ramp!.data.parameters[name];
    const declare = (name: string, button: string) => {
      fireEvent.change(screen.getByLabelText('New curve or gradient parameter name'), {
        target: { value: name },
      });
      fireEvent.click(screen.getByRole('button', { name: button }));
    };
    const start = { t: 0, value: 0, mode: 'linear' };
    const end = { t: 1, value: 1, mode: 'linear' };

    declare('u_curve', 'Add curve');
    await waitFor(() => expect(read('u_curve')).toEqual({ type: 'curve', value: [start, end] }));
    const curve = within(screen.getByRole('group', { name: 'u_curve' }));
    fireEvent.click(curve.getByRole('button', { name: 'Add stop' }));
    const middle = { t: 0.5, value: 0.5, mode: 'linear' };
    await waitFor(() => expect(read('u_curve')?.value).toEqual([start, middle, end]));
    fireEvent.keyDown(curve.getByRole('slider', { name: 'Move stop 2' }), { key: 'ArrowRight' });
    await waitFor(() =>
      expect(read('u_curve')?.value).toEqual([start, { ...middle, t: 0.51 }, end]),
    );
    fireEvent.change(curve.getByLabelText('Mode of stop 1'), { target: { value: 'smooth' } });
    await waitFor(() =>
      expect(read('u_curve')?.value).toMatchObject([{ mode: 'smooth' }, { t: 0.51 }, {}]),
    );
    fireEvent.click(curve.getByRole('button', { name: 'Delete stop 2' }));
    const edited = [{ ...start, mode: 'smooth' }, end];
    await waitFor(() => expect(read('u_curve')?.value).toEqual(edited));
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read('u_curve')?.value).toHaveLength(3);
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read('u_curve')?.value).toEqual(edited);

    declare('u_ramp', 'Add gradient');
    await waitFor(() => expect(read('u_ramp')?.type).toBe('gradient'));
    const ramp = within(screen.getByRole('group', { name: 'u_ramp' }));
    fireEvent.click(ramp.getByRole('button', { name: 'Choose color of stop 1' }));
    const color = within(await screen.findByRole('dialog')).getAllByRole('textbox')[0]!;
    fireEvent.focus(color);
    fireEvent.change(color, { target: { value: '#ff000080' } });
    fireEvent.keyDown(color, { key: 'Enter' });
    fireEvent.blur(color);
    await waitFor(() =>
      expect(read('u_ramp')?.value).toMatchObject([{ t: 0, rgba: [1, 0, 0, 0.502] }, { t: 1 }]),
    );
  });

  it('shows the reflected stage for an author-owned custom sampler', () => {
    const project = createAuthoringProject();
    project.materials.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        ...defaultMaterialData('Panel', 'engine-2d'),
        shader: { fragment: { kind: 'project', path: 'shaders/panel.fs.sc' } },
        textures: { s_noise: { source: { uri: 'project:/assets/noise.png' } } },
      },
    };
    previewResourceState.value = {
      derivedInterface: {
        uniforms: {},
        samplers: {
          s_texColor: { type: 'texture2d', stage: 0, binding: null },
          s_noise: { type: 'texture2d', stage: 3, binding: null },
        },
      },
    };
    useProjectStore.getState().loadUnsavedProjectDocument(project);

    render(<MaterialEditor tab={materialTab('panel')} />);

    expect(screen.getByText('s_noise')).toBeInTheDocument();
    expect(screen.getByText(/This Material · stage 3/)).toBeInTheDocument();
  });

  it('keeps engine-bound inputs read-only and exposes orphan cleanup/rebind UI', () => {
    const project = createAuthoringProject();
    project.materials.hotspot = {
      id: 'hotspot',
      label: 'Hotspot',
      data: {
        ...defaultMaterialData('Hotspot', 'hotspot-overlay-alpha'),
        parameters: { legacy_amount: { value: 0.5 } },
        textures: { legacy_mask: { source: { uri: 'project:/assets/images/legacy.png' } } },
      },
    };
    useProjectStore.getState().loadUnsavedProjectDocument(project);

    render(<MaterialEditor tab={materialTab('hotspot')} />);

    expect(screen.getAllByText('Runtime supplied').length).toBeGreaterThan(0);
    expect(screen.getByText('Orphaned parameter: legacy_amount')).toBeInTheDocument();
    expect(screen.getByText('Orphaned texture: legacy_mask')).toBeInTheDocument();
    expect(screen.getAllByText('Rebind…').length).toBeGreaterThanOrEqual(2);
  });
});
