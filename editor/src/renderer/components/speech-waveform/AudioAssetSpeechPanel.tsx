import { forwardRef, useImperativeHandle, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';

import { Badge } from '@/components/ui/badge';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { useCommandStore } from '@/commands/command-store';
import { jsonValuesEqual, type JsonValue } from '@/project/json-value';
import { useProjectStore } from '@/project/project-store';
import { speechSaveUnitId } from '@/project/save-unit-registry';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  CharacterAuditionPicker,
  type CharacterAuditionPickerHandle,
  type CharacterAuditionTabState,
} from './CharacterAuditionPicker';
import { VisemeLane, type VisemeLaneHandle, type VisemeLaneTabState } from './VisemeLane';
import type { SpeechRecording, VisemeTrack } from '../../../shared/project-schema/authoring-speech';
import {
  SpeechWaveformEditor,
  type SpeechWaveformEditorHandle,
  type SpeechWaveformTabState,
} from './SpeechWaveformEditor';
import {
  buildDiscardSpeechTrackPatches,
  buildReplaceSpeechSidecarPatches,
  buildUpsertSpeechTrackPatches,
  findLinkedDialogueUses,
  isTrackStale,
  sameSpeechTrackKey,
  withVisemeTrack,
} from './speech-waveform-model';

export interface AudioAssetSpeechTabState {
  selectedLocale: string;
  selectedUseKey: string;
  waveform?: SpeechWaveformTabState;
  visemeLane?: VisemeLaneTabState;
  audition?: CharacterAuditionTabState;
}

export interface AudioAssetSpeechPanelHandle {
  captureTabState(): AudioAssetSpeechTabState;
  restoreTabState(state: unknown): void;
}

export interface AudioAssetSpeechPanelProps {
  assetId: string;
  assetLabel: string;
  ownerTabId: string;
  authoredDurationSeconds?: number;
}

export const AudioAssetSpeechPanel = forwardRef<
  AudioAssetSpeechPanelHandle,
  AudioAssetSpeechPanelProps
>(function AudioAssetSpeechPanel(
  { assetId, assetLabel, ownerTabId, authoredDurationSeconds },
  ref,
) {
  const { t } = useTranslation('workspace');
  const projectSessionId = useProjectStore((state) => state.projectSessionId);
  const project = useProjectStore((state) => state.document) as AuthoringProject | null;
  const runCommand = useCommandStore((state) => state.executeCommandAsync);

  const sidecar = project?.speech?.[assetId];
  const assetData = project?.assets?.[assetId]?.data as
    | { kind?: string; speechSidecar?: boolean; contentHash?: string; source?: unknown }
    | undefined;
  const assetHasSidecarFlag = assetData?.speechSidecar === true;

  const locales = useMemo(() => {
    const set = new Set<string>();
    const defaultLocale = project?.localization?.defaultLocale;
    if (defaultLocale) set.add(defaultLocale);
    for (const locale of Object.keys(project?.localization?.locales ?? {})) set.add(locale);
    for (const track of sidecar?.revealTimingTracks ?? []) set.add(track.textLocale);
    if (set.size === 0) set.add('en');
    return [...set];
  }, [project?.localization?.defaultLocale, project?.localization?.locales, sidecar]);

  const linkedUses = useMemo(
    () => (project ? findLinkedDialogueUses(project, assetId) : []),
    [assetId, project],
  );

  const [selectedLocale, setSelectedLocale] = useState(locales[0] ?? 'en');
  const [selectedUseKey, setSelectedUseKey] = useState<string>('');
  const waveformStateRef = useRef<SpeechWaveformEditorHandle>(null);
  const visemeLaneStateRef = useRef<VisemeLaneHandle>(null);
  const auditionStateRef = useRef<CharacterAuditionPickerHandle>(null);

  const activeLocale = locales.includes(selectedLocale) ? selectedLocale : (locales[0] ?? 'en');
  const activeUse = useMemo(() => {
    if (linkedUses.length === 0) return null;
    const found = linkedUses.find(
      (u) => `${u.dialogueId}:${u.lineId}:${u.voiceCueId}` === selectedUseKey,
    );
    return found ?? linkedUses[0]!;
  }, [linkedUses, selectedUseKey]);

  useImperativeHandle(
    ref,
    () => ({
      captureTabState: () => {
        const waveform = waveformStateRef.current?.captureTabState();
        const visemeLane = visemeLaneStateRef.current?.captureTabState();
        const audition = auditionStateRef.current?.captureTabState();
        return {
          selectedLocale: activeLocale,
          selectedUseKey: activeUse
            ? `${activeUse.dialogueId}:${activeUse.lineId}:${activeUse.voiceCueId}`
            : selectedUseKey,
          ...(waveform ? { waveform } : {}),
          ...(visemeLane ? { visemeLane } : {}),
          ...(audition ? { audition } : {}),
        };
      },
      restoreTabState: (value) => {
        if (!value || typeof value !== 'object' || Array.isArray(value)) return;
        const candidate = value as Record<string, unknown>;
        if (typeof candidate.selectedLocale === 'string') {
          setSelectedLocale(candidate.selectedLocale);
        }
        if (typeof candidate.selectedUseKey === 'string') {
          setSelectedUseKey(candidate.selectedUseKey);
        }
        waveformStateRef.current?.restoreTabState(candidate.waveform);
        visemeLaneStateRef.current?.restoreTabState(candidate.visemeLane);
        auditionStateRef.current?.restoreTabState(candidate.audition);
      },
    }),
    [activeLocale, activeUse, selectedUseKey],
  );

  const activeTrackKey = activeUse
    ? {
        dialogue: activeUse.dialogueId,
        line: activeUse.lineId,
        voiceCue: activeUse.voiceCueId,
        textLocale: activeLocale,
      }
    : sidecar?.revealTimingTracks[0]
      ? {
          dialogue: sidecar.revealTimingTracks[0].dialogue,
          line: sidecar.revealTimingTracks[0].line,
          voiceCue: sidecar.revealTimingTracks[0].voiceCue,
          textLocale: activeLocale,
        }
      : {
          dialogue: assetId,
          line: 'line',
          voiceCue: 'voice',
          textLocale: activeLocale,
        };

  const activeTrack = sidecar?.revealTimingTracks.find((track) =>
    sameSpeechTrackKey(track, activeTrackKey),
  );

  const saveUnitId = speechSaveUnitId(assetId);
  const staleCount = sidecar
    ? sidecar.revealTimingTracks.filter((track) => isTrackStale(track, sidecar, null)).length
    : 0;

  async function commitVisemes(
    track: VisemeTrack | undefined,
    recording: SpeechRecording,
    trackRecording?: SpeechRecording,
  ) {
    const result = await runCommand(() => {
      const state = useProjectStore.getState();
      const live = state.document as AuthoringProject | null;
      const latestAsset = live?.assets?.[assetId]?.data as typeof assetData;
      const existing = live?.speech?.[assetId];
      if (
        state.projectSessionId !== projectSessionId ||
        latestAsset?.kind !== 'audio' ||
        latestAsset.contentHash !== assetData?.contentHash ||
        !jsonValuesEqual(latestAsset.source, assetData?.source) ||
        !jsonValuesEqual(existing?.visemeTrack, sidecar?.visemeTrack)
      )
        throw new Error(t('speechWaveform.visemes.failed'));
      const next = withVisemeTrack(existing, recording, track, trackRecording);
      const patches = buildReplaceSpeechSidecarPatches({
        assetId,
        existingSidecar: existing,
        assetHasSidecarFlag: latestAsset.speechSidecar === true,
        sidecar: next,
      });
      return {
        type: 'project.applyPatch',
        label: t('speechWaveform.visemes.edit'),
        payload: patches as unknown as JsonValue,
        originSaveUnitId: saveUnitId,
        persistencePolicy: 'manual-save',
      };
    });
    return result.ok;
  }

  async function generateVisemes(contentHash: string) {
    if (!projectSessionId) return false;
    const generated = await window.noveltea.generateProjectAudioVisemes(
      projectSessionId,
      assetId,
      contentHash,
      sidecar ? { ...sidecar, revealTimingTracks: [] } : null,
    );
    return generated?.visemeTrack
      ? commitVisemes(generated.visemeTrack, generated.recording)
      : false;
  }

  return (
    <div className="space-y-3" data-workbench-anchor="asset.speechTiming">
      <div className="flex flex-wrap items-end gap-3 rounded border bg-muted/20 p-3">
        <Label className="min-w-36">
          {t('speechWaveform.assetPanel.locale')}
          <Select value={activeLocale} onValueChange={(value) => setSelectedLocale(String(value))}>
            {locales.map((locale) => (
              <SelectItem key={locale} value={locale}>
                {locale}
              </SelectItem>
            ))}
          </Select>
        </Label>
        {linkedUses.length > 0 && (
          <Label className="min-w-56 flex-1">
            {t('speechWaveform.assetPanel.linkedUse')}
            <Select
              value={
                activeUse
                  ? `${activeUse.dialogueId}:${activeUse.lineId}:${activeUse.voiceCueId}`
                  : ''
              }
              onValueChange={(value) => setSelectedUseKey(String(value))}
            >
              {linkedUses.map((use) => {
                const key = `${use.dialogueId}:${use.lineId}:${use.voiceCueId}`;
                return (
                  <SelectItem key={key} value={key}>
                    {use.dialogueLabel} / {use.lineId} ({use.voiceCueId})
                  </SelectItem>
                );
              })}
            </Select>
          </Label>
        )}
        <div className="flex flex-wrap items-center gap-2 pb-1 text-xs">
          <Badge variant="outline">
            {t('speechWaveform.assetPanel.useCount', { count: linkedUses.length })}
          </Badge>
          {staleCount > 0 && (
            <Badge variant="destructive">
              {t('speechWaveform.assetPanel.staleCount', { count: staleCount })}
            </Badge>
          )}
        </div>
      </div>

      <SpeechWaveformEditor
        ref={waveformStateRef}
        sessionId={projectSessionId}
        assetId={assetId}
        assetLabel={assetLabel}
        sidecar={sidecar}
        trackKey={activeTrackKey}
        track={activeTrack}
        authoredDurationSeconds={authoredDurationSeconds}
        ownerTabId={ownerTabId}
        renderVisemes={(position) => (
          <>
            <VisemeLane
              ref={visemeLaneStateRef}
              position={position}
              sidecar={sidecar}
              actions={{ commit: commitVisemes, generate: generateVisemes }}
            />
            <CharacterAuditionPicker
              ref={auditionStateRef}
              ownerTabId={ownerTabId}
              project={project}
              position={position}
              track={sidecar?.visemeTrack}
            />
          </>
        )}
        onCommitTrack={async (nextTrack, label, recording) => {
          const patches = buildUpsertSpeechTrackPatches({
            assetId,
            existingSidecar: sidecar,
            assetHasSidecarFlag,
            recording,
            track: nextTrack,
          });
          const result = await runCommand({
            type: 'project.applyPatch',
            label,
            payload: patches as unknown as JsonValue,
            originSaveUnitId: saveUnitId,
            persistencePolicy: 'manual-save',
          });
          return result.ok;
        }}
        onImportSidecar={async (imported) => {
          const patches = buildReplaceSpeechSidecarPatches({
            assetId,
            existingSidecar: sidecar,
            assetHasSidecarFlag,
            sidecar: imported,
          });
          const result = await runCommand({
            type: 'project.applyPatch',
            label: t('speechWaveform.commands.import'),
            payload: patches as unknown as JsonValue,
            originSaveUnitId: saveUnitId,
            persistencePolicy: 'manual-save',
          });
          return result.ok;
        }}
        onDiscardTrack={
          sidecar && activeTrack
            ? async () => {
                const patches = buildDiscardSpeechTrackPatches(assetId, sidecar, activeTrackKey);
                const result = await runCommand({
                  type: 'project.applyPatch',
                  label: t('speechWaveform.commands.discard'),
                  payload: patches as unknown as JsonValue,
                  originSaveUnitId: saveUnitId,
                  persistencePolicy: 'manual-save',
                });
                return result.ok;
              }
            : undefined
        }
      />
    </div>
  );
});
