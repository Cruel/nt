import { Label } from '@/components/ui/label';
import { useTranslation } from 'react-i18next';
import { resolveMaterialData } from '../../../shared/project-schema/authoring-materials';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  roomNavigationTransitionEasingValues,
  type RoomNavigationTransition,
} from '../../../shared/project-schema/authoring-rooms';

export function changeRoomNavigationKind(
  transition: RoomNavigationTransition,
  kind: RoomNavigationTransition['kind'],
): RoomNavigationTransition {
  const camera = kind === 'camera-blend' || kind === 'camera-track';
  const { material, stage, track, resetContinuous, ...fields } = transition;
  return {
    ...fields,
    kind,
    durationMs: kind !== 'cut' && transition.durationMs === 0 ? 500 : transition.durationMs,
    color: transition.color,
    ...(kind === 'material' ? { material: material ?? null } : {}),
    ...(camera
      ? { stage: stage ?? null }
      : resetContinuous !== undefined
        ? { resetContinuous }
        : {}),
    ...(kind === 'camera-track' ? { track: track ?? null } : {}),
  };
}

export function RoomNavigationPolicyFields({
  project,
  transition,
  onChange,
}: {
  project: AuthoringProject;
  transition: RoomNavigationTransition;
  onChange: (transition: RoomNavigationTransition) => void;
}) {
  const { t } = useTranslation('workspace');
  const camera = transition.kind === 'camera-blend' || transition.kind === 'camera-track';
  const selectClass =
    'h-8 w-full min-w-0 rounded-md border border-input bg-background px-2 text-xs';
  return (
    <>
      {transition.kind === 'material' && (
        <Label className="grid min-w-0 gap-1">
          {t('roomNavigation.material')}
          <select
            className={selectClass}
            value={transition.material?.$ref.id ?? ''}
            onChange={(event) =>
              onChange({
                ...transition,
                material: event.currentTarget.value
                  ? { $ref: { collection: 'materials', id: event.currentTarget.value } }
                  : null,
              })
            }
          >
            <option value="">{t('roomNavigation.selectMaterial')}</option>
            {Object.entries(project.materials)
              .filter(([id]) => resolveMaterialData(project, id).data?.role === 'transition')
              .map(([id, record]) => (
                <option key={id} value={id}>
                  {record.label || id}
                </option>
              ))}
          </select>
        </Label>
      )}
      {camera && (
        <Label className="grid min-w-0 gap-1">
          {t('roomNavigation.stage')}
          <select
            className={selectClass}
            value={transition.stage?.$ref.id ?? ''}
            onChange={(event) =>
              onChange({
                ...transition,
                stage: event.currentTarget.value
                  ? { $ref: { collection: 'stages', id: event.currentTarget.value } }
                  : null,
              })
            }
          >
            <option value="">{t('roomNavigation.automaticStage')}</option>
            {Object.entries(project.stages ?? {})
              .filter(([, record]) => record.data.continuity === 'continuous')
              .map(([id, record]) => (
                <option key={id} value={id}>
                  {record.label || id}
                </option>
              ))}
          </select>
        </Label>
      )}
      {transition.kind === 'camera-track' && (
        <Label className="grid min-w-0 gap-1">
          {t('roomNavigation.track')}
          <select
            className={selectClass}
            value={transition.track?.$ref.id ?? ''}
            onChange={(event) =>
              onChange({
                ...transition,
                track: event.currentTarget.value
                  ? { $ref: { collection: 'motion-tracks', id: event.currentTarget.value } }
                  : null,
              })
            }
          >
            <option value="">{t('roomNavigation.selectTrack')}</option>
            {Object.entries(project['motion-tracks'] ?? {}).map(([id, record]) => (
              <option key={id} value={id}>
                {record.label || id}
              </option>
            ))}
          </select>
        </Label>
      )}
      {transition.kind !== 'cut' && (
        <Label className="grid min-w-0 gap-1">
          {t('roomNavigation.easing')}
          <select
            className={selectClass}
            value={transition.easing ?? 'linear'}
            onChange={(event) =>
              onChange({
                ...transition,
                easing: event.currentTarget.value as RoomNavigationTransition['easing'],
              })
            }
          >
            {roomNavigationTransitionEasingValues.map((value) => (
              <option key={value} value={value}>
                {t(`roomNavigation.${value}`)}
              </option>
            ))}
          </select>
        </Label>
      )}
    </>
  );
}
