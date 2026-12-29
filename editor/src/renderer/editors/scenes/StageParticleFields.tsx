import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { SceneData, SceneStepData } from '../../../shared/project-schema/authoring-scenes';
import { MAX_PARTICLES } from '../../../shared/project-schema/authoring-spatial';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { SemanticNumberInput } from '../scene-dialogue-fields';
import { StageTargetSelect, stageNodeTargets } from './StagePlaybackFields';

type Step = Extract<SceneStepData, { type: 'set-particle-emitting' | 'trigger-particle-burst' }>;

export const particleEmitterTargets = (
  project: AuthoringProject,
  scene: SceneData,
  owner: Step['owner'],
) => stageNodeTargets(project, scene, owner, (node) => Boolean(node.particleEmitter));

export function StageParticleFields({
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
  return (
    <section data-workbench-anchor="particles" className="space-y-2">
      <StageTargetSelect
        label={t('stageParticles.target')}
        choices={particleEmitterTargets(project, scene, step.owner)}
        target={step.target}
        onChange={(target) => replace({ ...step, target })}
      />
      {step.type === 'set-particle-emitting' ? (
        <Label>
          {t('particleEmitter.emitting')}
          <Select
            aria-label={t('particleEmitter.emitting')}
            value={step.emitting === null ? 'clear' : step.emitting ? 'start' : 'stop'}
            onValueChange={(value) =>
              replace({ ...step, emitting: value === 'clear' ? null : value === 'start' })
            }
          >
            <SelectItem value="start">{t('stageParticles.start')}</SelectItem>
            <SelectItem value="stop">{t('stageParticles.stop')}</SelectItem>
            <SelectItem value="clear">{t('stageParticles.clear')}</SelectItem>
          </Select>
        </Label>
      ) : (
        <Label>
          {t('stageParticles.count')}
          <SemanticNumberInput
            collection="scenes"
            recordId={sceneId}
            pathParts={['events', '@' + step.id, 'count']}
            value={step.count}
            min={1}
            max={MAX_PARTICLES}
            mode="integer"
            onChange={(event) => replace({ ...step, count: Number(event.target.value) })}
          />
        </Label>
      )}
    </section>
  );
}
