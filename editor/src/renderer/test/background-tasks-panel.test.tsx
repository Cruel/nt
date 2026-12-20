import { beforeEach, describe, expect, it } from 'vite-plus/test';
import { fireEvent, render, screen } from '@testing-library/react';
import { BackgroundTasksPanel } from '@/workbench/BackgroundTasksPanel';
import { BottomPanel } from '@/workbench/BottomPanel';
import { useBottomPanelStore } from '@/workbench/bottom-panel-store';
import { useBackgroundProcessingStore } from '@/video/background-processing-store';
import { toJsonValue } from '@/project/json-value';
import { useProjectStore } from '@/project/project-store';
import { usePreferencesStore } from '@/stores/preferences-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';

beforeEach(() => {
  useBackgroundProcessingStore.getState().reset();
  usePreferencesStore.getState().resetToDefaults();
  useProjectStore.getState().clearProject();
  useBottomPanelStore.getState().hydrate({ visible: true, activePanelId: 'background-tasks' });
});

describe('BackgroundTasksPanel and Problems video failure integration', () => {
  it('renders clip, operation, phase, progress, elapsed time, and cancel/resume/retry actions', () => {
    const project = createAuthoringProject();
    project.assets.clipA = {
      id: 'clipA',
      label: 'Intro Shot',
      data: {
        kind: 'video',
        source: { type: 'project-file', path: 'assets/video/intro.mp4' },
        aliases: [],
        extension: '.mp4',
        contentHash: `sha256:${'a'.repeat(64)}`,
        byteSize: 1000,
        imageMetadata: null,
      },
    };
    useProjectStore.setState({
      document: toJsonValue(project),
      projectSessionId: 'session-1',
      projectInstanceId: 'instance-1',
    });
    useBackgroundProcessingStore.getState().setSnapshot({
      preset: 'balanced',
      paused: false,
      activeCount: 1,
      queuedCount: 0,
      cancelledCount: 1,
      failedCount: 1,
      readyCount: 0,
      aggregateProgress: 0.42,
      tasks: [
        {
          id: 'assets/video/intro.mp4:rev1',
          assetId: 'clipA',
          clipLabel: 'intro.mp4',
          sourcePath: 'assets/video/intro.mp4',
          revision: 'rev1',
          operation: 'prepare-import',
          state: 'preparing',
          phase: 'encoding',
          progress: 0.42,
          startedAtMs: null,
          elapsedMs: 12_000,
          demanded: false,
          consumerCount: 1,
        },
        {
          id: 'assets/video/cut.mp4:rev2',
          assetId: 'clipB',
          clipLabel: 'cut.mp4',
          sourcePath: 'assets/video/cut.mp4',
          revision: 'rev2',
          operation: 'prepare-preview',
          state: 'cancelled',
          progress: null,
          startedAtMs: null,
          elapsedMs: 3_000,
          demanded: false,
          consumerCount: 0,
          failureKind: 'cancelled',
        },
        {
          id: 'assets/video/broken.mp4:rev3',
          assetId: 'clipC',
          clipLabel: 'broken.mp4',
          sourcePath: 'assets/video/broken.mp4',
          revision: 'rev3',
          operation: 'prepare-import',
          state: 'failed',
          progress: null,
          startedAtMs: null,
          elapsedMs: 5_000,
          demanded: false,
          consumerCount: 0,
          failureKind: 'output-size-limit',
          message: 'Video exceeds the 128 MiB encoded output limit.',
        },
      ],
    });

    render(<BackgroundTasksPanel />);
    expect(screen.getByText('intro.mp4')).toBeVisible();
    expect(screen.getByText('Encoding')).toBeVisible();
    expect(screen.getByText('42%')).toBeVisible();
    expect(screen.getByText('12s')).toBeVisible();
    expect(screen.getByText('Preparation Cancelled')).toBeVisible();
    expect(screen.getByText(/Video exceeds the 128 MiB encoded output limit/)).toBeVisible();

    fireEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(window.noveltea.cancelVideoPreparation).toHaveBeenCalledWith('session-1', 'clipA');

    fireEvent.click(screen.getByRole('button', { name: 'Resume' }));
    expect(window.noveltea.resumeVideoPreparation).toHaveBeenCalledWith('session-1', 'clipB');

    fireEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(window.noveltea.retryVideoPreparation).toHaveBeenCalledWith('session-1', 'clipC');

    fireEvent.click(screen.getByRole('button', { name: 'Pause Background Processing' }));
    expect(window.noveltea.setBackgroundProcessingPaused).toHaveBeenCalledWith(true);
    expect(usePreferencesStore.getState().backgroundProcessing.paused).toBe(true);
  });

  it('surfaces failed video preparations in Problems with Retry and Replace Source actions', () => {
    const project = createAuthoringProject();
    useProjectStore.setState({
      document: toJsonValue(project),
      projectSessionId: 'session-1',
      projectInstanceId: 'instance-1',
    });
    useBottomPanelStore.getState().hydrate({ visible: true, activePanelId: 'problems' });
    useBackgroundProcessingStore.getState().setSnapshot({
      preset: 'balanced',
      paused: false,
      activeCount: 0,
      queuedCount: 0,
      cancelledCount: 0,
      failedCount: 1,
      readyCount: 0,
      aggregateProgress: null,
      tasks: [
        {
          id: 'assets/video/broken.mp4:rev3',
          assetId: 'clipC',
          clipLabel: 'broken.mp4',
          sourcePath: 'assets/video/broken.mp4',
          revision: 'rev3',
          operation: 'prepare-import',
          state: 'failed',
          progress: null,
          startedAtMs: null,
          elapsedMs: 5_000,
          demanded: false,
          consumerCount: 0,
          failureKind: 'timeout',
          message: 'Video preparation timed out.',
        },
      ],
    });

    render(<BottomPanel />);
    expect(screen.getByTestId('video-preparation-problems')).toBeVisible();
    expect(screen.getByText(/Video preparation timed out/)).toBeVisible();
    expect(screen.getByRole('button', { name: 'Replace Source' })).toBeVisible();

    fireEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(window.noveltea.retryVideoPreparation).toHaveBeenCalledWith('session-1', 'clipC');
  });
});
