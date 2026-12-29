import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { SceneData, SceneStepData } from '../../../shared/project-schema/authoring-scenes';
import type { AmbientMotionEntryData } from '../../../shared/project-schema/authoring-spatial';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import { SemanticIdInput, SemanticNumberInput } from '../scene-dialogue-fields';
import { addressLabel } from '../stages/StageNodeSelector';
import { ambientTrackKey, ambientTrackOptions } from '../stages/ambient-motion-editing';
import { StageTargetSelect, stageNodeTargets } from './StagePlaybackFields';

type Step = Extract<SceneStepData, { type: 'stage-motion'; mode: 'ambient' }>;

const EVERY_ENTRY = '\0every';

/** Fields of the ambient `stage-motion` step. Finite cues have no form yet. */
export function StageMotionFields({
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
  replace: (step: Step) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const targetKey = step.target.slotId + ' / ' + addressLabel(step.target.address);
  let entries: readonly AmbientMotionEntryData[] = [];
  let inlineTracks: readonly { id: string }[] = [];
  const choices = stageNodeTargets(project, scene, step.owner, (node, key, owner) => {
    if (key === targetKey) {
      entries = node.motion ?? [];
      inlineTracks = owner.motionTracks ?? [];
    }
    return true;
  });
  const tracks = ambientTrackOptions(project, inlineTracks);
  const track = step.track ? ambientTrackKey(step.track) : '';
  return (
    <section data-workbench-anchor="stage-motion" className="space-y-2">
      <StageTargetSelect
        label={t('ambientMotion.target')}
        choices={choices}
        target={step.target}
        onChange={(target) => void replace({ ...step, target })}
      />
      <Label>
        {t('ambientMotion.action')}
        <Select
          aria-label={t('ambientMotion.action')}
          value={step.action}
          onValueChange={(action) => {
            if (action === 'set') {
              const entry = step.entry ?? entries[0]?.id ?? 'motion';
              const first = tracks[0]?.ref ?? null;
              void replace({ ...step, action, entry, track: step.track ?? first });
            } else if (action === 'disable' || action === 'clear')
              void replace({ ...step, action, track: null });
          }}
        >
          {(['set', 'disable', 'clear'] as const).map((action) => (
            <SelectItem key={action} value={action}>
              {t(`ambientMotion.actions.${action}`)}
            </SelectItem>
          ))}
        </Select>
      </Label>
      {step.action === 'set' ? (
        <Label>
          {t('ambientMotion.entry')}
          <SemanticIdInput
            aria-label={t('ambientMotion.entry')}
            collection="scenes"
            recordId={sceneId}
            pathParts={['events', '@' + step.id, 'entry']}
            value={step.entry ?? ''}
            onCommit={(entry) => replace({ ...step, entry })}
          />
        </Label>
      ) : (
        <Label>
          {t('ambientMotion.entry')}
          <Select
            aria-label={t('ambientMotion.entry')}
            value={step.entry ?? EVERY_ENTRY}
            onValueChange={(value) => {
              const next = { ...step };
              if (!value || value === EVERY_ENTRY) delete next.entry;
              else next.entry = value;
              void replace(next);
            }}
          >
            <SelectItem value={EVERY_ENTRY}>{t('ambientMotion.everyEntry')}</SelectItem>
            {[
              ...new Set([...entries.map((item) => item.id), ...(step.entry ? [step.entry] : [])]),
            ].map((id) => (
              <SelectItem key={id} value={id}>
                {id}
              </SelectItem>
            ))}
          </Select>
        </Label>
      )}
      {step.action === 'set' && (
        <>
          <Label>
            {t('stageInspector.attachments.motion')}
            <Select
              aria-label={t('stageInspector.attachments.motion')}
              value={track}
              onValueChange={(key) => {
                const next = tracks.find((option) => option.key === key);
                if (next) void replace({ ...step, track: next.ref });
              }}
            >
              {track && !tracks.some((option) => option.key === track) && (
                <SelectItem value={track} disabled>
                  {t('ambientMotion.missingTrack', { id: track.slice(7) })}
                </SelectItem>
              )}
              {tracks.map((option) => (
                <SelectItem key={option.key} value={option.key}>
                  {option.ref.kind === 'inline'
                    ? t('ambientMotion.inlineTrack', { label: option.label })
                    : option.label}
                </SelectItem>
              ))}
            </Select>
          </Label>
          <Label>
            {t('ambientMotion.rate')}
            <SemanticNumberInput
              collection="scenes"
              recordId={sceneId}
              pathParts={['events', '@' + step.id, 'playbackRate']}
              value={step.playbackRate}
              min={0.001}
              max={64}
              onChange={(event) =>
                void replace({ ...step, playbackRate: Number(event.target.value) })
              }
            />
          </Label>
          <Label className="flex items-center gap-2">
            {t('ambientMotion.startEnabled')}
            <Switch
              checked={step.enabled}
              onCheckedChange={(enabled) => void replace({ ...step, enabled })}
            />
          </Label>
        </>
      )}
    </section>
  );
}
