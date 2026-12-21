// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { afterEach, expect, it, vi } from 'vite-plus/test';
import { StageVisualInspector } from '@/editors/stages/inspector/StageVisualInspector';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { assetDataFromImportMetadata } from '../../shared/project-schema/authoring-assets';

vi.mock('react-i18next', () => ({ useTranslation: () => ({ t: (key: string) => key }) }));
vi.mock('@/components/materials/MaterialApplicationEditor', () => ({
  MaterialApplicationEditor: () => null,
}));
afterEach(cleanup);

it('chooses a Video Asset without an Animation and commits direct playback settings', async () => {
  const project = createAuthoringProject();
  project.assets.clip = {
    id: 'clip',
    label: 'Clip',
    data: assetDataFromImportMetadata({
      kind: 'video',
      projectRelativePath: 'assets/video/clip.mp4',
      extension: '.mp4',
      mimeType: 'video/mp4',
      contentHash: 'sha256:' + 'a'.repeat(64),
      imageMetadata: null,
    }),
  };
  const onCommitPatch = vi.fn().mockResolvedValue(true);
  const props = {
    space: 'canvas-2d' as const,
    project,
    disabled: false,
    canFocusRegions: false,
    onCommitPatch,
  };
  const view = render(<StageVisualInspector {...props} node={{ id: 'node' }} />);
  fireEvent.change(screen.getByLabelText('stageInspector.visual.sourceKind'), {
    target: { value: 'video' },
  });
  await waitFor(() => expect(onCommitPatch).toHaveBeenCalled());
  const visual = onCommitPatch.mock.calls[0][0].visual;
  expect(visual).toMatchObject({
    kind: 'video',
    video: { $ref: { id: 'clip' } },
    autoplay: true,
    loop: true,
  });
  view.rerender(<StageVisualInspector {...props} node={{ id: 'node', visual }} />);
  const end = screen.getByLabelText('stageInspector.visual.videoEnd');
  fireEvent.change(end, { target: { value: '375' } });
  fireEvent.blur(end);
  expect(onCommitPatch).toHaveBeenLastCalledWith({ visual: { ...visual, endMs: 375 } });
  const speed = screen.getByLabelText('stageInspector.visual.videoSpeed');
  fireEvent.focus(speed);
  fireEvent.change(speed, { target: { value: '0.5' } });
  fireEvent.blur(speed);
  expect(onCommitPatch).toHaveBeenLastCalledWith({ visual: { ...visual, speed: 0.5 } });
  fireEvent.click(screen.getByLabelText('stageInspector.visual.videoLoop'));
  expect(onCommitPatch).toHaveBeenLastCalledWith({ visual: { ...visual, loop: false } });
});
