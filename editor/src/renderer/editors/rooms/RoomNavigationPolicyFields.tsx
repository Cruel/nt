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
  const materialItems = [
    { value: '', label: t('roomNavigation.selectMaterial') },
    ...Object.entries(project.materials)
      .filter(([id]) => resolveMaterialData(project, id).data?.role === 'transition')
      .map(([value, record]) => ({ value, label: record.label || value })),
  ];
  const stageItems = [
    { value: '', label: t('roomNavigation.automaticStage') },
    ...Object.entries(project.stages ?? {})
      .filter(([, record]) => record.data.continuity === 'continuous')
      .map(([value, record]) => ({ value, label: record.label || value })),
  ];
  const trackItems = [
    { value: '', label: t('roomNavigation.selectTrack') },
    ...Object.entries(project['motion-tracks'] ?? {}).map(([value, record]) => ({
      value,
      label: record.label || value,
    })),
  ];
  const easingItems = roomNavigationTransitionEasingValues.map((value) => ({
    value,
    label: t(`roomNavigation.${value}`),
  }));
  return (
    <>
      {transition.kind === 'material' && (
        <Label className="grid min-w-0 gap-1">
          {t('roomNavigation.material')}
          <Select
            items={materialItems}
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
              {materialItems.map(({ value, label }) => (
                <SelectItem key={value} value={value}>
                  {label}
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
            items={stageItems}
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
              {stageItems.map(({ value, label }) => (
                <SelectItem key={value} value={value}>
                  {label}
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
            items={trackItems}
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
              {trackItems.map(({ value, label }) => (
                <SelectItem key={value} value={value}>
                  {label}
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
            items={easingItems}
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
              {easingItems.map(({ value, label }) => (
                <SelectItem key={value} value={value}>
                  {label}
                </SelectItem>
              ))}
            </SelectContent>
          </Select>
        </Label>
      )}
    </>
  );
}
