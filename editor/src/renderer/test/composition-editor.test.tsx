import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { afterEach, describe, expect, it } from 'vite-plus/test';
import { CompositionEditor } from '@/editors/stages/CompositionEditor';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { resolveSaveUnitForTab } from '@/project/save-unit-registry';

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
