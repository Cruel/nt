import { render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { expect, it, vi } from 'vite-plus/test';
import { audioSourceTargets, StageAudioFields } from '@/editors/scenes/StageAudioFields';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  defaultSceneData,
  defaultSceneStep,
  type SceneStepData,
} from '../../shared/project-schema/authoring-scenes';
import { defaultStageData } from '../../shared/project-schema/authoring-spatial';

type Step = Extract<
  SceneStepData,
  { type: 'set-stage-audio-playing' | 'set-stage-audio-loop-range' }
>;

it('targets Audio Sources and tells clearing apart from stopping and inheriting', async () => {
  const project = createAuthoringProject();
  const scene = defaultSceneData('Opening');
  const stage = defaultStageData();
  stage.nodes.push(
    {
      id: 'radio',
      audioSource: { asset: { $ref: { collection: 'assets', id: 'hum' } }, playback: 'loop' },
    },
    { id: 'plain' },
  );
  project.stages.wall = { id: 'wall', label: 'Wall', data: stage };
  project.sessionStages = [
    { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'wall' } } },
  ];
  const targets = audioSourceTargets(project, scene, 'runtime-session');
  expect([...targets.keys()]).toEqual(['main / radio']);
  const show = (type: Step['type'], fields: object) => {
    const replace = vi.fn();
    const step = {
      ...defaultSceneStep(type),
      owner: 'runtime-session',
      target: targets.get('main / radio'),
      ...fields,
    } as Step;
    const { unmount } = render(
      <StageAudioFields
        project={project}
        scene={scene}
        sceneId="opening"
        step={step}
        replace={replace}
      />,
    );
    return { replace, unmount };
  };

  const playing = show('set-stage-audio-playing', { playing: false });
  const select = screen.getByRole('combobox', { name: 'Playing' });
  expect(select).toHaveTextContent('Stop');
  await userEvent.click(select);
  await userEvent.click(await screen.findByRole('option', { name: 'Clear Override' }));
  expect(playing.replace).toHaveBeenLastCalledWith(expect.objectContaining({ playing: null }));
  playing.unmount();

  const range = show('set-stage-audio-loop-range', { loopRange: null });
  const loop = screen.getByRole('combobox', { name: 'Loop range' });
  expect(loop).toHaveTextContent('Clear Override');
  await userEvent.click(loop);
  await userEvent.click(await screen.findByRole('option', { name: 'Inherit asset loop' }));
  expect(range.replace).toHaveBeenLastCalledWith(expect.objectContaining({ loopRange: 'inherit' }));
  range.unmount();
});
