import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { describe, expect, it, vi } from 'vite-plus/test';
import { PreviewPlayerControls } from '@/editors/preview/PreviewPlayerControls';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultSceneData, defaultSceneStep } from '../../shared/project-schema/authoring-scenes';
import type {
  PreviewPlayerHandle,
  PreviewPlayerOperation,
  PreviewPlayerResult,
} from '../../shared/preview-player-protocol';

const handle = {
  leaseId: '1c704428-7351-45c0-9219-a5991d81df8b',
  transportGeneration: 1,
  sessionGeneration: 2,
  backendGeneration: 3,
};
const rollback = {
  enabled: true,
  canRollback: true,
  canRollforward: false,
  rollbackDepth: 2,
  rollforwardDepth: 0,
  retainedBytes: 128,
  memoryBudgetBytes: 1024,
};

describe('PreviewPlayerControls', () => {
  it('seeds canonical content, applies voice and rollback settings, and resets the isolated generation', async () => {
    const project = createAuthoringProject();
    project.unlocks = { ending: { kind: 'ending' } };
    project.profileProperties = { visits: { type: 'integer', nullable: false, defaultValue: 0 } };
    project.localization.audioLocales = ['ja'];
    const scene = defaultSceneData('Opening');
    scene.events = [{ ...defaultSceneStep('choice'), id: 'route' }];
    project.scenes.opening = { id: 'opening', label: 'Opening', data: scene };
    const original = JSON.stringify(project);
    const replacement = { ...handle, sessionGeneration: 3, backendGeneration: 4 };
    const controller = {
      requestPreviewPlayerHandle: vi.fn(async () => handle),
      requestPreviewPlayer: vi.fn(
        async (
          current: PreviewPlayerHandle,
          operation: PreviewPlayerOperation,
        ): Promise<PreviewPlayerResult> => {
          if (operation.type === 'preview.profile.reset') return { handle: replacement };
          if (operation.type === 'preview.rollback.inspect') return { handle: current, rollback };
          if (operation.type === 'preview.rollback.setEnabled')
            return {
              handle: current,
              rollback: {
                ...rollback,
                enabled: false,
                canRollback: false,
                rollbackDepth: 0,
                retainedBytes: 0,
              },
            };
          return { handle: current };
        },
      ),
    };
    render(<PreviewPlayerControls controller={controller} project={project} disabled={false} />);
    fireEvent.click(screen.getByRole('button', { name: 'Player Profile' }));
    await screen.findByText('Rollback: 2 (available)');
    expect(controller.requestPreviewPlayer).toHaveBeenCalledWith(handle, {
      type: 'preview.rollback.inspect',
    });
    fireEvent.change(screen.getByLabelText('Unlock'), { target: { value: 'ending' } });
    fireEvent.change(screen.getByLabelText('Profile property'), { target: { value: 'visits' } });
    const target = {
      kind: 'scene-choice',
      recordId: 'opening',
      stepId: 'route',
      optionId: 'option',
    };
    fireEvent.change(screen.getByLabelText('Seen content'), {
      target: { value: JSON.stringify(target) },
    });
    expect(JSON.parse((screen.getByLabelText('Seed JSON') as HTMLTextAreaElement).value)).toEqual({
      unlocks: ['ending'],
      properties: { visits: 0 },
      seen: [target],
    });
    fireEvent.change(screen.getByLabelText('Seed JSON'), {
      target: {
        value: JSON.stringify({ unlocks: ['ending'], properties: { visits: 7 }, seen: [target] }),
      },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Apply seed' }));
    await screen.findByText('Preview profile seeded.');
    expect(controller.requestPreviewPlayer).toHaveBeenCalledWith(handle, {
      type: 'preview.profile.seed',
      unlocks: ['ending'],
      properties: { visits: 7 },
      seen: [target],
    });
    fireEvent.change(screen.getByLabelText('Voice locale (apply override)'), {
      target: { value: 'ja' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Apply voice locale' }));
    await screen.findByText('Voice locale applied.');
    expect(controller.requestPreviewPlayer).toHaveBeenCalledWith(handle, {
      type: 'preview.settings.setVoiceLocale',
      locale: 'ja',
    });
    fireEvent.click(screen.getByRole('switch', { name: 'Capture rollback history' }));
    await screen.findByText('Rollback history cleared.');
    expect(controller.requestPreviewPlayer).toHaveBeenCalledWith(handle, {
      type: 'preview.rollback.setEnabled',
      enabled: false,
    });
    await screen.findByText('Rollback: 0 (unavailable)');
    fireEvent.click(screen.getByRole('button', { name: 'Reset preview profile' }));
    await screen.findByText('Preview profile and settings reset.');
    expect(controller.requestPreviewPlayer).toHaveBeenCalledWith(handle, {
      type: 'preview.profile.reset',
    });
    expect(controller.requestPreviewPlayer).toHaveBeenCalledWith(replacement, {
      type: 'preview.rollback.inspect',
    });
    expect(screen.getByLabelText('Seed JSON')).toHaveValue('{}');
    expect(JSON.stringify(project)).toBe(original);
  });

  it('discards a pending inspection when the project becomes unavailable', async () => {
    const project = createAuthoringProject();
    let resolve!: (result: PreviewPlayerResult) => void;
    const controller = {
      requestPreviewPlayerHandle: vi.fn(async () => handle),
      requestPreviewPlayer: vi.fn(
        () =>
          new Promise<PreviewPlayerResult>((done) => {
            resolve = done;
          }),
      ),
    };
    const view = render(
      <PreviewPlayerControls controller={controller} project={project} disabled={false} />,
    );
    fireEvent.click(screen.getByRole('button', { name: 'Player Profile' }));
    await waitFor(() => expect(controller.requestPreviewPlayer).toHaveBeenCalled());
    view.rerender(<PreviewPlayerControls controller={controller} project={project} disabled />);
    await act(async () => resolve({ handle }));
    expect(screen.getByRole('button', { name: 'Player Profile' })).toBeDisabled();
    expect(screen.queryByRole('button', { name: 'Apply seed' })).not.toBeInTheDocument();
  });
});
