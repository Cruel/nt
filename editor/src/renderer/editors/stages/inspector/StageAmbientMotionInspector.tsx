import { useContext } from 'react';
import { Plus, X } from 'lucide-react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Switch } from '@/components/ui/switch';
import {
  ambientMotionBindingTarget,
  MAX_AMBIENT_MOTION_ENTRIES,
  type StageNodeData,
} from '../../../../shared/project-schema/authoring-spatial';
import {
  addAmbientEntry,
  ambientTrackKey,
  removeAmbientEntry,
  type AmbientTrackOption,
} from '../ambient-motion-editing';
import { ScrubNumberField } from './ScrubNumberField';
import { planLocalCopy, planSaveReusable, type ConvertPlan } from '../motion-animate';
import { StageParameterContext, StageParameterControl } from './StageParameterControl';

export function StageAmbientMotionInspector({
  node,
  tracks,
  disabled,
  onPatch,
  onConvert,
}: {
  node: StageNodeData;
  tracks: readonly AmbientTrackOption[];
  disabled: boolean;
  onPatch: (patch: Partial<StageNodeData>) => void;
  /** Saves a conversion between an inline and a catalog track. */
  onConvert?: (plan: ConvertPlan, label: string) => void;
}) {
  const { t } = useTranslation('workspace');
  const entries = node.motion ?? [];
  return (
    <div className="space-y-2">
      <ul aria-label={t('ambientMotion.entries')} className="space-y-1.5">
        {entries.map((entry) => {
          const edit = (next: Partial<typeof entry>) =>
            onPatch({
              motion: entries.map((item) => (item.id === entry.id ? { ...item, ...next } : item)),
            });
          return (
            <li key={entry.id} className="space-y-1">
              <div className="flex items-end gap-2">
                <span className="min-w-0 flex-1 truncate font-mono text-[11px]" title={entry.id}>
                  {entry.id}
                </span>
                <StageParameterControl
                  path={ambientMotionBindingTarget(entry.id, 'enabled')}
                  label={t('ambientMotion.enabledField', { id: entry.id })}
                  value={entry.enabled ?? true}
                  compact
                >
                  {({ value, readOnly }) => (
                    <div className="flex h-6 items-center">
                      <Switch
                        aria-label={t('ambientMotion.enabled', { id: entry.id })}
                        checked={value}
                        disabled={disabled || readOnly}
                        onCheckedChange={(enabled) => edit({ enabled })}
                      />
                    </div>
                  )}
                </StageParameterControl>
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
              </div>
              <StageParameterControl
                path={ambientMotionBindingTarget(entry.id, 'track')}
                label={t('ambientMotion.trackField', { id: entry.id })}
                value={entry.track}
              >
                {({ value, readOnly }) => {
                  const current = value ? ambientTrackKey(value) : '';
                  return (
                    <select
                      aria-label={t('ambientMotion.track', { id: entry.id })}
                      value={current}
                      disabled={disabled || readOnly}
                      onChange={(event) => {
                        const next = tracks.find(
                          (option) => option.key === event.currentTarget.value,
                        );
                        if (next) edit({ track: next.ref });
                      }}
                      className="h-6 w-full min-w-0 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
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
                  );
                }}
              </StageParameterControl>
              <StageParameterControl
                path={ambientMotionBindingTarget(entry.id, 'playbackRate')}
                label={t('ambientMotion.playbackRate', { id: entry.id })}
                value={entry.playbackRate ?? 1}
              >
                {({ value, readOnly }) => (
                  <ScrubNumberField
                    label={t('ambientMotion.playbackRate', { id: entry.id })}
                    value={value}
                    min={0.01}
                    max={64}
                    step={0.05}
                    disabled={disabled}
                    readOnly={readOnly}
                    onCommit={(playbackRate) => edit({ playbackRate })}
                  />
                )}
              </StageParameterControl>
              {onConvert && !disabled && <ConvertTrack entry={entry} onConvert={onConvert} />}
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

function ConvertTrack({
  entry,
  onConvert,
}: {
  entry: NonNullable<StageNodeData['motion']>[number];
  onConvert: (plan: ConvertPlan, label: string) => void;
}) {
  const { t } = useTranslation('workspace');
  const owner = useContext(StageParameterContext)?.owner;
  const bound = owner?.node.bindings?.[ambientMotionBindingTarget(entry.id, 'track')];
  if (!owner || !entry.track || bound !== undefined) return null;
  const inline = entry.track.kind === 'inline';
  const plan = inline ? planSaveReusable(owner, entry.id) : planLocalCopy(owner, entry.id);
  // The track field already shows a missing track.
  if (plan === 'missing') return null;
  const label = t(inline ? 'ambientMotion.saveReusable' : 'ambientMotion.makeLocal');
  return (
    <div className="space-y-0.5">
      <Button
        type="button"
        variant="outline"
        size="xs"
        aria-label={`${label}: ${entry.id}`}
        disabled={typeof plan === 'string'}
        onClick={() => typeof plan !== 'string' && onConvert(plan, label)}
      >
        {label}
      </Button>
      {typeof plan === 'string' && (
        <p className="text-[11px] text-muted-foreground">
          {t(`ambientMotion.convertProblem.${plan}`)}
        </p>
      )}
    </div>
  );
}
