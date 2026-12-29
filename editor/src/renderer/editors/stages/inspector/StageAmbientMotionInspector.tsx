import { Plus, X } from 'lucide-react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Switch } from '@/components/ui/switch';
import {
  MAX_AMBIENT_MOTION_ENTRIES,
  type StageNodeData,
} from '../../../../shared/project-schema/authoring-spatial';
import {
  addAmbientEntry,
  ambientTrackKey,
  removeAmbientEntry,
  type AmbientTrackOption,
} from '../ambient-motion-editing';

export function StageAmbientMotionInspector({
  node,
  tracks,
  disabled,
  onPatch,
}: {
  node: StageNodeData;
  tracks: readonly AmbientTrackOption[];
  disabled: boolean;
  onPatch: (patch: Partial<StageNodeData>) => void;
}) {
  const { t } = useTranslation('workspace');
  const entries = node.motion ?? [];
  return (
    <div className="space-y-2">
      <ul aria-label={t('ambientMotion.entries')} className="space-y-1.5">
        {entries.map((entry) => {
          const current = entry.track ? ambientTrackKey(entry.track) : '';
          const edit = (next: Partial<typeof entry>) =>
            onPatch({
              motion: entries.map((item) => (item.id === entry.id ? { ...item, ...next } : item)),
            });
          return (
            <li key={entry.id} className="flex items-center gap-2">
              <span className="min-w-0 flex-1 truncate font-mono text-[11px]" title={entry.id}>
                {entry.id}
              </span>
              <select
                aria-label={t('ambientMotion.track', { id: entry.id })}
                value={current}
                disabled={disabled}
                onChange={(event) => {
                  const next = tracks.find((option) => option.key === event.currentTarget.value);
                  if (next) edit({ track: next.ref });
                }}
                className="h-6 min-w-0 flex-1 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
              >
                {!tracks.some((option) => option.key === current) && (
                  <option value={current} disabled>
                    {current
                      ? t('ambientMotion.missingTrack', { id: current.slice(7) })
                      : t('ambientMotion.boundTrack')}
                  </option>
                )}
                {tracks.map((option) => (
                  <option key={option.key} value={option.key}>
                    {option.ref.kind === 'inline'
                      ? t('ambientMotion.inlineTrack', { label: option.label })
                      : option.label}
                  </option>
                ))}
              </select>
              <Switch
                aria-label={t('ambientMotion.enabled', { id: entry.id })}
                checked={entry.enabled ?? true}
                disabled={disabled}
                onCheckedChange={(enabled) => edit({ enabled })}
              />
              <Button
                type="button"
                variant="ghost"
                size="icon"
                className="size-6"
                aria-label={t('ambientMotion.remove', { id: entry.id })}
                disabled={disabled}
                onClick={() => onPatch(removeAmbientEntry(node, entry.id))}
              >
                <X className="size-3.5" aria-hidden="true" />
              </Button>
            </li>
          );
        })}
      </ul>
      <Button
        type="button"
        variant="outline"
        size="sm"
        disabled={disabled || !tracks.length || entries.length >= MAX_AMBIENT_MOTION_ENTRIES}
        onClick={() => onPatch({ motion: addAmbientEntry(entries, tracks[0]!) })}
      >
        <Plus className="size-3.5" aria-hidden="true" />
        {t('ambientMotion.add')}
      </Button>
    </div>
  );
}
