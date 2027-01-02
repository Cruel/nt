import {
  forwardRef,
  useCallback,
  useEffect,
  useImperativeHandle,
  useMemo,
  useRef,
  useState,
} from 'react';
import { useTranslation } from 'react-i18next';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { nextFocusedPreviewSampleSeq } from '@/preview/use-focused-preview-sample-time';
import type { AppliedPreviewDocumentResult } from '../../../shared/focused-preview-contracts';
import { resolveGameplayInstanceRecord } from '../../../shared/project-schema/authoring-archetypes';
import { parseCharacterData } from '../../../shared/project-schema/authoring-characters';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { VisemeTrack } from '../../../shared/project-schema/authoring-speech';
import type { SpeechWaveformPosition } from './SpeechWaveformEditor';
import { visemeSampleWindow } from './speech-waveform-model';

const NO_CHARACTER = '';

export interface CharacterAuditionTabState {
  characterId: string;
  profileId: string;
  poseId: string;
  expressionId: string;
  weight: number;
}

export interface CharacterAuditionPickerHandle {
  captureTabState(): CharacterAuditionTabState;
  restoreTabState(state: unknown): void;
}

export interface CharacterAuditionPickerProps {
  ownerTabId: string;
  project: AuthoringProject | null;
  position: SpeechWaveformPosition;
  track: VisemeTrack | undefined;
}

export const CharacterAuditionPicker = forwardRef<
  CharacterAuditionPickerHandle,
  CharacterAuditionPickerProps
>(function CharacterAuditionPicker({ ownerTabId, project, position, track }, ref) {
  const { t } = useTranslation('workspace', { keyPrefix: 'speechWaveform.audition' });
  const [characterId, setCharacterId] = useState(NO_CHARACTER);
  const [profileId, setProfileId] = useState('');
  const [poseId, setPoseId] = useState('');
  const [expressionId, setExpressionId] = useState('');
  const [weight, setWeight] = useState(1);
  const characters = useMemo(() => {
    if (!project) return [];
    return Object.entries(project.characters ?? {}).flatMap(([id, record]) => {
      const data = parseCharacterData(
        resolveGameplayInstanceRecord(project, 'character', record)?.data,
      );
      const profiles = data?.profiles.filter((profile) => profile.kind === 'model-3d');
      return data && profiles?.length ? [{ id, label: record.label, data, profiles }] : [];
    });
  }, [project]);
  const character = characters.find(({ id }) => id === characterId);
  const profiles = character?.profiles ?? [];
  const profile =
    profiles.find(({ id }) => id === profileId) ??
    profiles.find(({ id }) => id === character?.data.defaults.profileId) ??
    profiles[0];
  const poses = profile?.poses ?? [];
  const pose =
    poses.find(({ id }) => id === poseId) ??
    poses.find(({ id }) => id === profile?.defaultPoseId) ??
    poses[0];
  const expressions = character?.data.expressions ?? [];
  const expression =
    expressions.find(({ id }) => id === expressionId) ??
    expressions.find(({ id }) => id === character?.data.defaults.expressionId) ??
    expressions[0];

  useImperativeHandle(
    ref,
    () => ({
      captureTabState: () => ({
        characterId: character?.id ?? NO_CHARACTER,
        profileId: character ? (profile?.id ?? '') : '',
        poseId: character ? (pose?.id ?? '') : '',
        expressionId: character ? (expression?.id ?? '') : '',
        weight,
      }),
      restoreTabState: (value) => {
        if (!value || typeof value !== 'object' || Array.isArray(value)) return;
        const candidate = value as Record<string, unknown>;
        setCharacterId(
          typeof candidate.characterId === 'string' ? candidate.characterId : NO_CHARACTER,
        );
        setProfileId(typeof candidate.profileId === 'string' ? candidate.profileId : '');
        setPoseId(typeof candidate.poseId === 'string' ? candidate.poseId : '');
        setExpressionId(typeof candidate.expressionId === 'string' ? candidate.expressionId : '');
        if (typeof candidate.weight === 'number' && Number.isFinite(candidate.weight)) {
          setWeight(Math.min(1, Math.max(0, candidate.weight)));
        } else {
          setWeight(1);
        }
      },
    }),
    [character, expression?.id, pose?.id, profile?.id, weight],
  );

  return (
    <section className="space-y-2 rounded border p-2 text-xs" aria-label={t('title')}>
      <h4 className="font-medium">{t('title')}</h4>
      <div className="flex flex-wrap items-end gap-2">
        <Label>
          {t('character')}
          <Select
            value={character?.id ?? NO_CHARACTER}
            onValueChange={(value) => {
              setCharacterId(String(value ?? NO_CHARACTER));
              setProfileId('');
              setPoseId('');
              setExpressionId('');
            }}
          >
            <SelectItem value={NO_CHARACTER}>{t('none')}</SelectItem>
            {characters.map(({ id, label }) => (
              <SelectItem key={id} value={id}>
                {label}
              </SelectItem>
            ))}
          </Select>
        </Label>
        {character && profile && (
          <>
            <Label>
              {t('profile')}
              <Select
                value={profile.id}
                onValueChange={(value) => {
                  setProfileId(String(value));
                  setPoseId('');
                }}
              >
                {profiles.map(({ id, label }) => (
                  <SelectItem key={id} value={id}>
                    {label ?? id}
                  </SelectItem>
                ))}
              </Select>
            </Label>
            {pose && (
              <Label>
                {t('pose')}
                <Select value={pose.id} onValueChange={(value) => setPoseId(String(value))}>
                  {poses.map(({ id, label }) => (
                    <SelectItem key={id} value={id}>
                      {label ?? id}
                    </SelectItem>
                  ))}
                </Select>
              </Label>
            )}
            {expression && (
              <Label>
                {t('expression')}
                <Select
                  value={expression.id}
                  onValueChange={(value) => setExpressionId(String(value))}
                >
                  {expressions.map(({ id, label }) => (
                    <SelectItem key={id} value={id}>
                      {label ?? id}
                    </SelectItem>
                  ))}
                </Select>
              </Label>
            )}
            <Label>
              {t('weight')}
              <Input
                className="w-20"
                type="number"
                min={0}
                max={1}
                step={0.05}
                value={weight}
                onChange={(event) => {
                  const next = event.currentTarget.valueAsNumber;
                  if (Number.isFinite(next)) setWeight(Math.min(1, Math.max(0, next)));
                }}
              />
            </Label>
          </>
        )}
      </div>
      {character && profile && pose && expression && (
        <CharacterAuditionPreview
          key={character.id}
          ownerTabId={ownerTabId}
          characterId={character.id}
          profileId={profile.id}
          poseId={pose.id}
          expressionId={expression.id}
          weight={weight}
          position={position}
          track={track}
        />
      )}
    </section>
  );
});

function CharacterAuditionPreview({
  ownerTabId,
  characterId,
  profileId,
  poseId,
  expressionId,
  weight,
  position,
  track,
}: {
  ownerTabId: string;
  characterId: string;
  profileId: string;
  poseId: string;
  expressionId: string;
  weight: number;
  position: SpeechWaveformPosition;
  track: VisemeTrack | undefined;
}) {
  const { t } = useTranslation('workspace', { keyPrefix: 'speechWaveform.audition' });
  const [lease, setLease] = useState<PreviewHostLease | null>(null);
  const [admitted, setAdmitted] = useState<{
    inputs: object;
    generation: number | undefined;
  }>();
  const [failed, setFailed] = useState(false);
  const handleLease = useCallback((next: PreviewHostLease | null) => {
    setLease(next);
    setAdmitted(undefined);
  }, []);
  const handleFailure = useCallback(() => setFailed(true), []);
  const root = useMemo(
    () => ({ kind: 'character-preview', recordId: characterId }) as const,
    [characterId],
  );
  const inputs = useMemo(
    () => ({
      characterId,
      profileId,
      poseId,
      expressionId,
      weight,
      framing: 'head' as const,
      sampleTimeMs: 0,
    }),
    [characterId, profileId, poseId, expressionId, weight],
  );
  const handleApplied = useCallback(
    (result: AppliedPreviewDocumentResult) => {
      if (result.disposition === 'superseded') return;
      setAdmitted({ inputs, generation: result.sampleGeneration });
      setFailed(false);
    },
    [inputs],
  );
  const generation = admitted?.inputs === inputs ? admitted.generation : undefined;
  const { timeMs, rms, playing } = position;
  const sample = useMemo(
    () => ({
      timeMs,
      rms,
      keyframes: visemeSampleWindow(track?.keyframes ?? [], timeMs),
      continuous: playing,
    }),
    [timeMs, rms, playing, track],
  );
  const latest = useRef(sample);
  latest.current = sample;
  const flush = useRef<(() => void) | null>(null);

  useEffect(() => {
    if (!lease || !generation) return;
    let live = true;
    let sending = false;
    let sent: typeof sample | undefined;
    const sendLatest = () => {
      if (!live || sending || sent === latest.current) return;
      const { timeMs, ...speechAudition } = latest.current;
      sent = latest.current;
      sending = true;
      void lease
        .send((controller) =>
          controller.setFocusedPreviewSampleTime(
            generation,
            nextFocusedPreviewSampleSeq(),
            timeMs,
            undefined,
            undefined,
            undefined,
            speechAudition,
          ),
        )
        .then(
          () => {
            if (live) setFailed(false);
          },
          () => {
            if (live) setFailed(true);
          },
        )
        .finally(() => {
          sending = false;
          sendLatest();
        });
    };
    flush.current = sendLatest;
    sendLatest();
    return () => {
      live = false;
      flush.current = null;
    };
  }, [lease, generation]);

  useEffect(() => flush.current?.(), [sample]);

  return (
    <>
      <div className="flex h-64 overflow-hidden rounded border bg-background">
        <DerivedPreviewPane
          ownerTabId={ownerTabId}
          paneId="speech-audition"
          previewMode="character"
          hostPolicy="dedicated-while-active"
          shortcutFrameMode="passive-preview"
          root={root}
          inputs={inputs}
          onLease={handleLease}
          onFocusedDocumentApplied={handleApplied}
          onFocusedDocumentFailure={handleFailure}
        />
      </div>
      {failed && (
        <p className="text-destructive" role="alert">
          {t('failed')}
        </p>
      )}
    </>
  );
}
