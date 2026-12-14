import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { ModelStageImportDialog } from '@/editors/assets/ModelStageImportDialog';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultStageData } from '../../shared/project-schema/authoring-spatial';
import type {
  ModelInspectionMetadata,
  ModelStageImportPlan,
} from '../../shared/model-asset-inspection';

const sourceRevision = `sha256:${'a'.repeat(64)}`;
const model: ModelInspectionMetadata = {
  sourceRevision,
  defaultScene: null,
  scenes: [
    { name: 'Main', roots: [0, 1] },
    { name: 'Other', roots: [2] },
  ],
  nodes: ['Door', 'Handle', 'Other'].map((name) => ({
    name,
    children: [],
    mesh: 0,
    textureMaterials: [],
    camera: null,
    decomposable: true,
  })),
  clips: [
    {
      name: 'Coupled',
      durationSeconds: 1,
      channels: [0, 1].map((node) => ({
        node,
        path: 'rotation',
        interpolation: 'linear',
        keyCount: 2,
      })),
    },
  ],
  cameras: [],
  materials: [],
  images: [],
  dependencies: [],
  bindings: [],
};

beforeEach(() => {
  useCommandStore.getState().resetCommandHistory();
  useProjectStore.getState().clearProject();
  useWorkbenchStore.getState().resetWorkbench();
});

describe('Model Stage import review', () => {
  it('blocks a split clip, permits cancel, and commits only an explicitly omitted clip', async () => {
    const project = createAuthoringProject();
    project.assets.cabinet = {
      id: 'cabinet',
      label: 'Cabinet',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/models/cabinet.glb' },
        aliases: [],
        imageMetadata: null,
      },
    };
    const fixture = admitNativeRendererCommandFixture(project);
    const session = useProjectStore.getState().projectSessionId!;
    const stage = defaultStageData('world-3d', false);
    stage.nodes.push({
      id: 'door',
      model: {
        asset: { $ref: { collection: 'assets', id: 'cabinet' } },
        scene: 'Main',
        roots: ['Door'],
        excludedClips: ['Coupled'],
      },
    });
    const planner = vi.fn<typeof window.noveltea.nativeProjectPlanModelStageImport>(
      async (_session, _revision, request): Promise<ModelStageImportPlan> =>
        request.excludedClips.includes(0)
          ? {
              ok: true,
              fields: {
                normalizedStage: { id: 'cabinet-stage', label: 'cabinet-stage', data: stage },
                sourceRevision,
                modelBindings: [],
              },
              cliDiagnostics: [],
            }
          : {
              ok: false,
              diagnostics: [
                {
                  code: 'model.import_split_clip',
                  severity: 'error',
                  path: '/stages/cabinet-stage',
                  message: 'Explicitly exclude split Model Clip: Coupled (index 0).',
                },
              ],
            },
    );
    Object.defineProperty(window.noveltea, 'nativeProjectPlanModelStageImport', {
      configurable: true,
      value: planner,
    });
    render(
      <ModelStageImportDialog
        session={session}
        revision={0}
        assetId="cabinet"
        model={model}
        sceneIndex={0}
      />,
    );
    const user = userEvent.setup();
    await user.click(screen.getByRole('button', { name: 'Import as Stage' }));
    let dialog = within(await screen.findByRole('dialog'));
    await user.click(dialog.getByRole('combobox'));
    expect(screen.getByRole('option', { name: 'Whole scene' })).toBeInTheDocument();
    await user.click(screen.getByRole('option', { name: 'Selected nodes' }));
    await user.click(dialog.getByRole('checkbox', { name: 'Main / Door' }));
    await user.click(dialog.getByRole('button', { name: 'Review import' }));
    expect(await dialog.findByText(/Choose which split clips to omit/)).toBeInTheDocument();
    expect(dialog.getByRole('button', { name: 'Import as Stage' })).toBeDisabled();
    expect(fixture.patch).not.toHaveBeenCalled();
    await user.click(dialog.getByRole('button', { name: 'Cancel' }));
    await waitFor(() => expect(screen.queryByRole('dialog')).not.toBeInTheDocument());
    expect(fixture.patch).not.toHaveBeenCalled();
    await user.click(screen.getByRole('button', { name: 'Import as Stage' }));
    dialog = within(await screen.findByRole('dialog'));
    const seedLights = dialog.getByRole('checkbox', {
      name: 'Add default hemisphere and directional lights',
    });
    expect(seedLights).toBeChecked();
    await user.click(seedLights);
    fireEvent.click(dialog.getByRole('checkbox', { name: 'Coupled [1]' }));
    await user.click(dialog.getByRole('button', { name: 'Review import' }));
    expect(await dialog.findByText('Stage import plan')).toBeInTheDocument();
    expect(fixture.patch).not.toHaveBeenCalled();
    await user.click(dialog.getByRole('button', { name: 'Import as Stage' }));
    await waitFor(() => expect(fixture.save).toHaveBeenCalledTimes(1));
    expect(planner.mock.lastCall?.[2]).toMatchObject({
      mode: 'selected',
      scene: 'Main',
      selectedNodes: [0],
      excludedClips: [0],
      seedDefaultLights: false,
      sourceRevision,
    });
    await waitFor(() =>
      expect(useProjectStore.getState().savedDocument).toMatchObject({
        stages: {
          'cabinet-stage': {
            data: {
              space: 'world-3d',
              nodes: expect.arrayContaining([
                { id: 'door', model: expect.objectContaining({ excludedClips: ['Coupled'] }) },
              ]),
            },
          },
        },
      }),
    );
    expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    expect(useProjectStore.getState().document).toMatchObject({ stages: {} });
    expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    expect(useProjectStore.getState().document).toMatchObject({
      stages: { 'cabinet-stage': { id: 'cabinet-stage' } },
    });
  });
});
