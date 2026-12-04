import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { CompositionEditor } from '@/editors/stages/CompositionEditor';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { resolveSaveUnitForTab } from '@/project/save-unit-registry';
import { useDraftDirtyStore } from '@/workbench/draft-dirty-store';
import {
  commitCompositionData,
  handleEligible,
  initialValue,
  inputKinds,
  defaultType,
  valueMatches,
} from '@/editors/stages/composition-contract-editing';

const preview = vi.hoisted(() => ({ inputs: null as unknown }));
vi.mock('@/preview/DerivedPreviewPane', () => ({
  DerivedPreviewPane: ({ inputs }: { inputs: unknown }) => {
    preview.inputs = inputs;
    return <div>Native composition preview</div>;
  },
}));

const tab = {
  id: 'tab:composition-detail:compositions:panel',
  title: 'Panel',
  editorType: 'composition-detail',
  resource: {
    kind: 'record' as const,
    stableId: 'record:compositions:panel',
    collection: 'compositions',
    entityId: 'panel',
  },
};

describe('basic Composition editor', () => {
  afterEach(() => {
    useProjectStore.getState().clearProject();
    useCommandStore.getState().resetCommandHistory();
    useDraftDirtyStore.getState().resetDraftDirty();
  });

  it('authors a typed input, direct handle, signal and payload in one Composition-owned transaction', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [
          {
            id: 'root',
            bounds: { x: 0, y: 0, width: 10, height: 10 },
            inputRegion: { shape: 'bounds' },
          },
        ],
      },
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'mount',
            composition: {
              $ref: { collection: 'compositions', id: 'panel' },
            },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    fireEvent.click(screen.getByText('Composition Contract'));
    fireEvent.click(screen.getByRole('button', { name: 'root' }));
    fireEvent.change(screen.getByRole('textbox', { name: 'New input name' }), {
      target: { value: 'offset' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Add input' }));
    fireEvent.click(screen.getByText('offset · boolean'));
    const kind = screen.getByRole('combobox', { name: 'offset type' });
    expect(Array.from((kind as HTMLSelectElement).options, (option) => option.value)).toEqual([
      ...inputKinds,
    ]);
    fireEvent.change(kind, { target: { value: 'vec2' } });
    const handle = screen.getByRole('checkbox', { name: 'offset viewport handle' });
    expect(handle).toBeDisabled();
    const value = screen.getByRole('textbox', { name: 'offset default' });
    fireEvent.change(value, { target: { value: '4, 8' } });
    fireEvent.blur(value);
    fireEvent.change(screen.getByRole('combobox', { name: 'Binding input' }), {
      target: { value: 'offset' },
    });
    fireEvent.change(screen.getByRole('combobox', { name: 'Binding target' }), {
      target: { value: 'transform.position' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Bind input' }));
    expect(handle).toBeEnabled();
    fireEvent.click(handle);
    fireEvent.change(screen.getByRole('textbox', { name: 'New signal name' }), {
      target: { value: 'clicked' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Add signal' }));
    fireEvent.change(screen.getByRole('textbox', { name: 'New signal field name' }), {
      target: { value: 'point' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Add field' }));
    fireEvent.change(screen.getByRole('combobox', { name: 'point signal type' }), {
      target: { value: 'vec2' },
    });
    fireEvent.change(screen.getByRole('combobox', { name: 'Emitted signal' }), {
      target: { value: 'clicked' },
    });
    fireEvent.change(screen.getByRole('combobox', { name: 'point signal source' }), {
      target: { value: 'offset' },
    });
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
    expect(
      useDraftDirtyStore.getState().entriesByKey[tab.id + ':composition-contract']?.dirty,
    ).toBe(true);
    fireEvent.click(screen.getByRole('button', { name: 'Apply contract' }));
    await waitFor(() => expect(useCommandStore.getState().history.entries).toHaveLength(1));
    const admitted = useProjectStore.getState().admittedProject!;
    expect(admitted.compositions.panel?.data).toMatchObject({
      inputs: { offset: { type: 'vec2', default: [4, 8], viewportHandle: true } },
      signals: { clicked: { point: { type: 'vec2' } } },
      nodes: [
        {
          id: 'root',
          bindings: { 'transform.position': 'offset' },
          inputRegion: { signal: { name: 'clicked', payload: { point: { input: 'offset' } } } },
        },
      ],
    });
    expect(admitted.stages.hall).toEqual(project.stages.hall);
    expect(useCommandStore.getState().history.entries[0]?.originSaveUnitId).toBe(
      'record:compositions:panel',
    );
    await waitFor(() =>
      expect(
        useDraftDirtyStore.getState().entriesByKey[tab.id + ':composition-contract'],
      ).toBeUndefined(),
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(useProjectStore.getState().admittedProject?.compositions.panel?.data).toEqual(
      project.compositions.panel.data,
    );
  });

  it('rejects non-invertible handles and stale contract drafts without overwriting a concurrent edit', async () => {
    const project = createAuthoringProject();
    const base = { kind: 'composition' as const, nodes: [{ id: 'root' }] };
    project.compositions.panel = { id: 'panel', label: 'Panel', data: base };
    admitNativeRendererCommandFixture(project);
    const invalid = {
      ...base,
      inputs: {
        offset: {
          type: 'vec2' as const,
          default: [0, 0] as [number, number],
          viewportHandle: true,
        },
      },
    };
    expect(handleEligible(invalid, 'offset', invalid.inputs.offset)).toBe(false);
    await expect(commitCompositionData('panel', base, invalid, 'Invalid handle')).rejects.toThrow(
      'Viewport handle',
    );
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
    const first = { ...base, inputs: { enabled: { type: 'boolean' as const, default: true } } };
    await commitCompositionData('panel', base, first, 'External edit');
    await expect(
      commitCompositionData('panel', base, { ...base, signals: { clicked: {} } }, 'Stale draft'),
    ).rejects.toThrow('changed');
    expect(useProjectStore.getState().admittedProject?.compositions.panel?.data).toEqual(first);
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
  });

  it('provides defaults for all scalar and vector kinds and requires actual resource records', () => {
    const project = createAuthoringProject();
    for (const kind of inputKinds) {
      const type = defaultType(kind);
      const value = initialValue(type, project);
      expect(valueMatches(type, value, project)).toBe(
        !['asset', 'animation', 'material', 'motion-track'].includes(kind),
      );
    }
  });

  it('changes preview space and typed test inputs without editing authoring state', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [],
        inputs: {
          offset: { type: 'vec2', default: [1, 2] },
          enabled: { type: 'boolean', default: true },
          count: { type: 'integer', default: 3 },
        },
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    fireEvent.change(screen.getByRole('combobox', { name: 'Preview space' }), {
      target: { value: 'world-3d' },
    });
    const offset = screen.getByRole('textbox', { name: 'offset' });
    fireEvent.change(offset, { target: { value: '12, 34' } });
    fireEvent.blur(offset);
    fireEvent.click(screen.getByRole('checkbox', { name: 'enabled' }));
    const count = screen.getByRole('spinbutton', { name: 'count' });
    fireEvent.change(count, { target: { value: '4.5' } });
    fireEvent.blur(count);
    expect(count).toHaveAttribute('aria-invalid', 'true');
    await waitFor(() =>
      expect(preview.inputs).toMatchObject({
        space: 'world-3d',
        testInputs: { offset: [12, 34], enabled: false },
      }),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Reset offset' }));
    expect(preview.inputs).toMatchObject({ testInputs: { enabled: false } });
    expect(preview.inputs).not.toHaveProperty('testInputs.offset');
    expect(useProjectStore.getState().admittedProject?.compositions.panel).toEqual(
      project.compositions.panel,
    );
    expect(useProjectStore.getState().admittedProject?.stages).toEqual({});
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
  });

  it('creates authored nodes in its own save unit without editing a mounted Stage', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: { kind: 'composition', nodes: [] },
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          { id: 'mounted', composition: { $ref: { collection: 'compositions', id: 'panel' } } },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    fireEvent.change(screen.getByRole('textbox', { name: 'New node ID' }), {
      target: { value: 'root' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Add root' }));
    const nodes = () => useProjectStore.getState().admittedProject?.compositions.panel?.data.nodes;
    await waitFor(() => expect(nodes()).toEqual([{ id: 'root' }]));
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'root' })).toHaveAttribute('aria-pressed', 'true'),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Add child' }));
    await waitFor(() => expect(nodes()).toEqual([{ id: 'root', children: [{ id: 'group' }] }]));
    expect(useProjectStore.getState().admittedProject?.stages.hall).toEqual(project.stages.hall);
    expect(resolveSaveUnitForTab(tab, useProjectStore.getState().document)).toMatchObject({
      status: 'savable',
      descriptor: { id: 'record:compositions:panel' },
    });
    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    expect(nodes()).toEqual([{ id: 'root' }]);
  });
});
