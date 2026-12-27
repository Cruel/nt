import { useTranslation } from 'react-i18next';
import type { z } from 'zod';
import type { audioLoopOverrideSchema } from '../../shared/project-schema/authoring-audio';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { SemanticNumberInput } from './scene-dialogue-fields';

export type AudioLoopOverride = z.infer<typeof audioLoopOverrideSchema>;

/** Loop range of a cue or an Audio Source. With `clearLabel`, null is a value of its own. */
export function AudioLoopRangeFields({
  collection,
  recordId,
  pathParts,
  value,
  clearLabel,
  disabled = false,
  onChange,
}: {
  collection: 'scenes' | 'stages' | 'compositions' | 'rooms';
  recordId: string;
  pathParts: readonly string[];
  value: AudioLoopOverride | null;
  clearLabel?: string;
  disabled?: boolean;
  onChange: (value: AudioLoopOverride | null) => void;
}) {
  const { t } = useTranslation('workspace');
  const range = value !== null && typeof value === 'object' ? value : null;
  return (
    <>
      <Label>
        {t('audioPlayback.loopRange')}
        <Select
          aria-label={t('audioPlayback.loopRange')}
          value={range ? 'custom' : ((value as 'inherit' | 'full' | null) ?? 'clear')}
          disabled={disabled}
          onValueChange={(mode) => {
            if (mode === 'clear') onChange(null);
            else if (mode === 'inherit' || mode === 'full') onChange(mode);
            else if (mode === 'custom') onChange({ startMs: 0, endMs: 1000 });
          }}
        >
          {clearLabel ? <SelectItem value="clear">{clearLabel}</SelectItem> : null}
          <SelectItem value="inherit">{t('audioPlayback.inherit')}</SelectItem>
          <SelectItem value="full">{t('audioPlayback.full')}</SelectItem>
          <SelectItem value="custom">{t('audioPlayback.custom')}</SelectItem>
        </Select>
      </Label>
      {range &&
        (['startMs', 'endMs'] as const).map((key) => (
          <Label key={key}>
            {t(key === 'startMs' ? 'audioPlayback.loopStart' : 'audioPlayback.loopEnd')}
            <SemanticNumberInput
              collection={collection}
              recordId={recordId}
              pathParts={[...pathParts, key]}
              mode="integer"
              min={key === 'startMs' ? 0 : range.startMs + 1}
              max={key === 'startMs' ? range.endMs - 1 : Number.MAX_SAFE_INTEGER}
              disabled={disabled}
              value={range[key]}
              onChange={(event) => onChange({ ...range, [key]: Number(event.currentTarget.value) })}
            />
          </Label>
        ))}
    </>
  );
}
