import { Label } from '@/components/ui/label';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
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
  const selectClass = 'h-8 w-full min-w-0 text-xs';
  return (
    <>
      {transition.kind === 'material' && (
        <Label className="grid min-w-0 gap-1">
          {t('roomNavigation.material')}
          <Select
            value={transition.material?.$ref.id ?? ''}
            onValueChange={(id) =>
              onChange({
                ...transition,
                material: id ? { $ref: { collection: 'materials', id } } : null,
              })
            }
          >
            <SelectTrigger className={selectClass} aria-label={t('roomNavigation.material')}>
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              <SelectItem value="">{t('roomNavigation.selectMaterial')}</SelectItem>
              {Object.entries(project.materials)
                .filter(([id]) => resolveMaterialData(project, id).data?.role === 'transition')
                .map(([id, record]) => (
                  <SelectItem key={id} value={id}>
                    {record.label || id}
                  </SelectItem>
                ))}
            </SelectContent>
          </Select>
        </Label>
      )}
      {camera && (
        <Label className="grid min-w-0 gap-1">
          {t('roomNavigation.stage')}
          <Select
            value={transition.stage?.$ref.id ?? ''}
            onValueChange={(id) =>
              onChange({
                ...transition,
                stage: id ? { $ref: { collection: 'stages', id } } : null,
              })
            }
          >
            <SelectTrigger className={selectClass} aria-label={t('roomNavigation.stage')}>
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              <SelectItem value="">{t('roomNavigation.automaticStage')}</SelectItem>
              {Object.entries(project.stages ?? {})
                .filter(([, record]) => record.data.continuity === 'continuous')
                .map(([id, record]) => (
                  <SelectItem key={id} value={id}>
                    {record.label || id}
                  </SelectItem>
                ))}
            </SelectContent>
          </Select>
        </Label>
      )}
      {transition.kind === 'camera-track' && (
        <Label className="grid min-w-0 gap-1">
          {t('roomNavigation.track')}
          <Select
            value={transition.track?.$ref.id ?? ''}
            onValueChange={(id) =>
              onChange({
                ...transition,
                track: id ? { $ref: { collection: 'motion-tracks', id } } : null,
              })
            }
          >
            <SelectTrigger className={selectClass} aria-label={t('roomNavigation.track')}>
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              <SelectItem value="">{t('roomNavigation.selectTrack')}</SelectItem>
              {Object.entries(project['motion-tracks'] ?? {}).map(([id, record]) => (
                <SelectItem key={id} value={id}>
                  {record.label || id}
                </SelectItem>
              ))}
            </SelectContent>
          </Select>
        </Label>
      )}
      {transition.kind !== 'cut' && (
        <Label className="grid min-w-0 gap-1">
          {t('roomNavigation.easing')}
          <Select
            value={transition.easing ?? 'linear'}
            onValueChange={(value) =>
              value !== null &&
              onChange({
                ...transition,
                easing: value as RoomNavigationTransition['easing'],
              })
            }
          >
            <SelectTrigger className={selectClass} aria-label={t('roomNavigation.easing')}>
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              {roomNavigationTransitionEasingValues.map((value) => (
                <SelectItem key={value} value={value}>
                  {t(`roomNavigation.${value}`)}
                </SelectItem>
              ))}
            </SelectContent>
          </Select>
        </Label>
      )}
    </>
  );
}
