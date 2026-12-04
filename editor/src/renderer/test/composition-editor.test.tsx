import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { CompositionEditor } from '@/editors/stages/CompositionEditor';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { resolveSaveUnitForTab } from '@/project/save-unit-registry';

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
