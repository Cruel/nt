import { useMemo, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import type {
  VideoMarkerLocaleOverride,
  VideoPlaybackMarker,
} from '../../../shared/project-schema/authoring-assets';
import {
  diagnoseVideoAssetTimelines,
  resolveVideoMarkersForLocale,
  type VideoTimelineDiagnosisProject,
} from '../../../shared/project-schema/authoring-video';
import { entityIdSchema } from '../../../shared/project-schema/authoring-common';

interface VideoMarkersInspectorProps {
  assetId: string;
  project: VideoTimelineDiagnosisProject | null;
  markers: readonly VideoPlaybackMarker[] | undefined;
  markerOverrides: readonly VideoMarkerLocaleOverride[] | undefined;
  durationMs: number | null;
  onCommitMarkers: (next: VideoPlaybackMarker[] | undefined) => Promise<boolean> | boolean;
  onCommitOverrides: (next: VideoMarkerLocaleOverride[] | undefined) => Promise<boolean> | boolean;
}

const BASE_LOCALE_VALUE = '__base__';

function nextUniqueMarkerId(existing: readonly VideoPlaybackMarker[]): string {
  const taken = new Set(['start', 'end', ...existing.map((marker) => marker.id)]);
  let suffix = 1;
  while (taken.has(`cue-${suffix}`)) suffix += 1;
  return `cue-${suffix}`;
}

export function VideoMarkersInspector({
  assetId,
  project,
  markers,
  markerOverrides,
  durationMs,
  onCommitMarkers,
  onCommitOverrides,
}: VideoMarkersInspectorProps) {
  const { t } = useTranslation('workspace');
  const [selectedLocale, setSelectedLocale] = useState<string>(BASE_LOCALE_VALUE);
  const [draftId, setDraftId] = useState('');
  const [draftTimeMs, setDraftTimeMs] = useState('0');
  const [formError, setFormError] = useState<string | null>(null);

  const baseMarkers = useMemo(() => markers ?? [], [markers]);
  const overrides = useMemo(() => markerOverrides ?? [], [markerOverrides]);

  const targetLocales = useMemo(() => {
    const sourceLocale = project?.localization?.sourceLocale;
    const declared = Object.keys(project?.localization?.locales ?? {});
    const extraFromOverrides = overrides.map((entry) => entry.locale);
    const all = [...new Set([...declared, ...extraFromOverrides])].filter(
      (locale) => locale !== sourceLocale,
    );
    all.sort((left, right) => left.localeCompare(right));
    return all;
  }, [project?.localization?.locales, project?.localization?.sourceLocale, overrides]);

  const activeLocale =
    selectedLocale === BASE_LOCALE_VALUE || !targetLocales.includes(selectedLocale)
      ? null
      : selectedLocale;

  const resolvedForLocale = useMemo(() => {
    if (!activeLocale) return [];
    const resolved = resolveVideoMarkersForLocale(
      baseMarkers,
      overrides,
      activeLocale,
      project?.localization,
    );
    // Keep orphaned overrides reachable for reset after a shared cue is removed.
    const orphaned =
      overrides
        .find((entry) => entry.locale === activeLocale)
        ?.markers.filter((marker) => !baseMarkers.some((base) => base.id === marker.id))
        .map((marker) => ({ ...marker, overrideLocale: activeLocale })) ?? [];
    return [...resolved, ...orphaned];
  }, [activeLocale, baseMarkers, overrides, project?.localization]);

  const diagnostics = useMemo(() => {
    if (!project) return [];
    return diagnoseVideoAssetTimelines(
      project,
      assetId,
      durationMs !== null ? { [assetId]: durationMs } : undefined,
    );
  }, [project, assetId, durationMs]);

  async function addMarker() {
    const candidateId = draftId.trim() || nextUniqueMarkerId(baseMarkers);
    if (!entityIdSchema.safeParse(candidateId).success) {
      setFormError(t('videoMarkers.invalidId'));
      return;
    }
    if (
      candidateId === 'start' ||
      candidateId === 'end' ||
      baseMarkers.some((marker) => marker.id === candidateId)
    ) {
      setFormError(t('videoMarkers.duplicateOrReservedId', { id: candidateId }));
      return;
    }
    const parsedTime = Number(draftTimeMs);
    if (!draftTimeMs.trim() || !Number.isSafeInteger(parsedTime) || parsedTime < 0) {
      setFormError(t('videoMarkers.invalidTime'));
      return;
    }
    setFormError(null);
    const next = [...baseMarkers, { id: candidateId, timeMs: parsedTime }].sort(
      (left, right) => left.timeMs - right.timeMs,
    );
    if (await onCommitMarkers(next)) {
      setDraftId('');
      setDraftTimeMs('0');
    }
  }

  function commitTime(input: HTMLInputElement, marker: VideoPlaybackMarker, locale?: string) {
    if (!input.validity.valid || !Number.isSafeInteger(input.valueAsNumber)) {
      input.value = String(marker.timeMs);
      return;
    }
    const parsedTime = input.valueAsNumber;
    if (parsedTime === marker.timeMs) return;
    if (locale) {
      void setLocaleOverride(locale, marker.id, parsedTime);
      return;
    }
    const markerId = marker.id;
    const next = baseMarkers.map((marker) =>
      marker.id === markerId ? { ...marker, timeMs: parsedTime } : marker,
    );
    void onCommitMarkers(next);
  }

  async function removeBaseMarker(markerId: string) {
    const nextMarkers = baseMarkers.filter((marker) => marker.id !== markerId);
    await onCommitMarkers(nextMarkers.length > 0 ? nextMarkers : undefined);
  }

  async function setLocaleOverride(locale: string, markerId: string, parsedTime: number) {
    const existing = overrides.find((entry) => entry.locale === locale);
    const nextOverrides = existing
      ? overrides.map((entry) =>
          entry.locale === locale
            ? {
                ...entry,
                markers: entry.markers.some((marker) => marker.id === markerId)
                  ? entry.markers.map((marker) =>
                      marker.id === markerId ? { ...marker, timeMs: parsedTime } : marker,
                    )
                  : [...entry.markers, { id: markerId, timeMs: parsedTime }],
              }
            : entry,
        )
      : [...overrides, { locale, markers: [{ id: markerId, timeMs: parsedTime }] }];
    await onCommitOverrides(nextOverrides);
  }

  async function clearLocaleOverride(locale: string, markerId: string) {
    const nextOverrides = overrides
      .map((entry) =>
        entry.locale === locale
          ? { ...entry, markers: entry.markers.filter((marker) => marker.id !== markerId) }
          : entry,
      )
      .filter((entry) => entry.markers.length > 0);
    await onCommitOverrides(nextOverrides.length > 0 ? nextOverrides : undefined);
  }

  return (
    <section
      className="space-y-3 rounded border p-3"
      data-workbench-anchor="asset.video-markers"
      data-testid="video-markers-inspector"
    >
      <div className="flex flex-wrap items-center justify-between gap-2">
        <div>
          <h3 className="text-sm font-medium">{t('videoMarkers.title')}</h3>
          <p className="mt-0.5 text-xs text-muted-foreground">{t('videoMarkers.description')}</p>
        </div>
        {durationMs !== null ? (
          <Badge variant="outline" data-testid="video-markers-duration">
            {t('videoMarkers.sourceDuration', { durationMs })}
          </Badge>
        ) : null}
      </div>

      {targetLocales.length > 0 ? (
        <div className="max-w-xs space-y-1">
          <Label htmlFor={`video-markers-locale-${assetId}`}>{t('videoMarkers.localeLabel')}</Label>
          <Select
            id={`video-markers-locale-${assetId}`}
            value={activeLocale ?? BASE_LOCALE_VALUE}
            onValueChange={(value) => {
              if (value !== null) setSelectedLocale(value);
            }}
          >
            <SelectItem value={BASE_LOCALE_VALUE}>{t('videoMarkers.baseLocale')}</SelectItem>
            {targetLocales.map((locale) => (
              <SelectItem key={locale} value={locale}>
                {locale}
              </SelectItem>
            ))}
          </Select>
        </div>
      ) : null}

      {diagnostics.length > 0 ? (
        <div
          role="alert"
          data-testid="video-timeline-diagnostics"
          className="space-y-1 rounded border border-destructive/50 bg-destructive/10 p-2 text-xs text-destructive"
        >
          <div className="font-medium">{t('videoMarkers.diagnosticsHeading')}</div>
          {diagnostics.map((item, index) => (
            <div key={`${item.code}-${item.path}-${index}`}>{item.message}</div>
          ))}
        </div>
      ) : null}

      {!activeLocale ? (
        <div className="space-y-2">
          {baseMarkers.length === 0 ? (
            <p className="text-xs text-muted-foreground">{t('videoMarkers.empty')}</p>
          ) : (
            <div className="space-y-1.5">
              {baseMarkers.map((marker) => (
                <div
                  key={marker.id}
                  className="flex flex-wrap items-center gap-2 rounded border px-2 py-1.5 text-xs"
                  data-testid={`video-marker-row-${marker.id}`}
                >
                  <Badge variant="secondary" className="font-mono">
                    {marker.id}
                  </Badge>
                  <Input
                    id={`marker-time-${marker.id}`}
                    aria-label={`${marker.id} ${t('videoMarkers.timeMsLabel')}`}
                    type="number"
                    min={0}
                    step={1}
                    className="h-7 w-28"
                    defaultValue={String(marker.timeMs)}
                    key={`${marker.id}:${marker.timeMs}`}
                    onBlur={(event) => commitTime(event.currentTarget, marker)}
                  />
                  <span className="text-muted-foreground">ms</span>
                  <Button
                    size="sm"
                    variant="ghost"
                    className="ml-auto h-7 px-2 text-xs"
                    onClick={() => void removeBaseMarker(marker.id)}
                  >
                    {t('videoMarkers.remove')}
                  </Button>
                </div>
              ))}
            </div>
          )}

          <div className="flex flex-wrap items-end gap-2 pt-1">
            <div className="space-y-1">
              <Label htmlFor={`new-marker-id-${assetId}`}>{t('videoMarkers.markerIdLabel')}</Label>
              <Input
                id={`new-marker-id-${assetId}`}
                className="h-8 w-40"
                value={draftId}
                placeholder={nextUniqueMarkerId(baseMarkers)}
                onChange={(event) => setDraftId(event.currentTarget.value)}
              />
            </div>
            <div className="space-y-1">
              <Label htmlFor={`new-marker-time-${assetId}`}>{t('videoMarkers.timeMsLabel')}</Label>
              <Input
                id={`new-marker-time-${assetId}`}
                type="number"
                min={0}
                step={1}
                className="h-8 w-28"
                value={draftTimeMs}
                onChange={(event) => setDraftTimeMs(event.currentTarget.value)}
              />
            </div>
            <Button size="sm" variant="outline" onClick={() => void addMarker()}>
              {t('videoMarkers.addMarker')}
            </Button>
          </div>
          {formError ? (
            <p role="alert" className="text-xs text-destructive">
              {formError}
            </p>
          ) : null}
        </div>
      ) : (
        <div className="space-y-2" data-testid={`video-marker-overrides-${activeLocale}`}>
          {resolvedForLocale.length === 0 ? (
            <p className="text-xs text-muted-foreground">{t('videoMarkers.empty')}</p>
          ) : (
            resolvedForLocale.map((marker) => {
              const directOverride = overrides
                .find((entry) => entry.locale === activeLocale)
                ?.markers.find((item) => item.id === marker.id);
              return (
                <div
                  key={marker.id}
                  className="flex flex-wrap items-center gap-2 rounded border px-2 py-1.5 text-xs"
                >
                  <Badge variant="secondary" className="font-mono">
                    {marker.id}
                  </Badge>
                  <Input
                    aria-label={`${activeLocale} ${marker.id} ${t('videoMarkers.timeMsLabel')}`}
                    type="number"
                    min={0}
                    step={1}
                    className="h-7 w-28"
                    defaultValue={String(marker.timeMs)}
                    key={`${activeLocale}:${marker.id}:${marker.timeMs}`}
                    onBlur={(event) => commitTime(event.currentTarget, marker, activeLocale)}
                  />
                  <span className="text-muted-foreground">ms</span>
                  <Badge variant={directOverride ? 'default' : 'outline'}>
                    {directOverride
                      ? t('videoMarkers.overridden')
                      : marker.overrideLocale
                        ? t('videoMarkers.inheritedFrom', { locale: marker.overrideLocale })
                        : t('videoMarkers.inheritedBase')}
                  </Badge>
                  {directOverride ? (
                    <Button
                      size="sm"
                      variant="ghost"
                      className="ml-auto h-7 px-2 text-xs"
                      onClick={() => void clearLocaleOverride(activeLocale, marker.id)}
                    >
                      {t('videoMarkers.resetOverride')}
                    </Button>
                  ) : null}
                </div>
              );
            })
          )}
        </div>
      )}
    </section>
  );
}
