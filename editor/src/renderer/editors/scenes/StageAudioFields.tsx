import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { SceneData, SceneStepData } from '../../../shared/project-schema/authoring-scenes';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { AudioLoopRangeFields } from '../AudioLoopRangeFields';
import { StageTargetSelect, stageNodeTargets } from './StagePlaybackFields';

type Step = Extract<
  SceneStepData,
  { type: 'set-stage-audio-playing' | 'set-stage-audio-loop-range' | 'trigger-stage-audio' }
>;

/** The Audio Sources whose playback mode accepts the step. */
export const audioSourceTargets = (
  project: AuthoringProject,
  scene: SceneData,
  owner: Step['owner'],
  type: Step['type'],
) =>
  stageNodeTargets(project, scene, owner, ({ audioSource }) => {
    if (!audioSource) return false;
    if (type === 'trigger-stage-audio') return audioSource.playback === 'one-shot';
    if (type === 'set-stage-audio-loop-range') return audioSource.playback === 'loop';
    return audioSource.playback !== 'one-shot';
  });

export function StageAudioFields({
  project,
  scene,
  sceneId,
  step,
  replace,
}: {
  project: AuthoringProject;
  scene: SceneData;
  sceneId: string;
  step: Step;
  replace: (step: Step) => void;
}) {
  const { t } = useTranslation('workspace');
  const clear = t('stageAudio.clear');
  return (
    <>
      <StageTargetSelect
        label={t('stageAudio.target')}
        choices={audioSourceTargets(project, scene, step.owner, step.type)}
        target={step.target}
        onChange={(target) => replace({ ...step, target })}
      />
      {step.type === 'set-stage-audio-playing' ? (
        <Label>
          {t('stageInspector.audioSource.playing')}
          <Select
            aria-label={t('stageInspector.audioSource.playing')}
            value={step.playing === null ? 'clear' : step.playing ? 'play' : 'stop'}
            onValueChange={(value) =>
              replace({ ...step, playing: value === 'clear' ? null : value === 'play' })
            }
          >
            <SelectItem value="play">{t('stageAudio.play')}</SelectItem>
            <SelectItem value="stop">{t('stageAudio.stop')}</SelectItem>
            <SelectItem value="clear">{clear}</SelectItem>
          </Select>
        </Label>
      ) : step.type === 'trigger-stage-audio' ? null : (
        <AudioLoopRangeFields
          collection="scenes"
          recordId={sceneId}
          pathParts={['events', '@' + step.id, 'loopRange']}
          value={step.loopRange}
          clearLabel={clear}
          onChange={(loopRange) => replace({ ...step, loopRange })}
        />
      )}
    </>
  );
}
