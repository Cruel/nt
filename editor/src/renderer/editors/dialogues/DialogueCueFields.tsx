import { useTranslation } from 'react-i18next';

import { ExpressionWeightField, withExpressionWeight } from '@/components/ExpressionWeightField';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import {
  expressionFadeEasingValues,
  maxExpressionFadeMs,
  type DialogueLineCue,
} from '../../../shared/project-schema/authoring-dialogues';
import type { CuePosition } from '../../../shared/project-schema/displayed-text';
import { SemanticNumberInput } from '../scene-dialogue-fields';

type SpeakerExpressionCue = Extract<DialogueLineCue, { kind: 'speaker-expression' }>;

/** A cue that becomes a point is durable, so it drops the fades only a span can have. */
export function withCuePosition(cue: DialogueLineCue, position: CuePosition): DialogueLineCue {
  if (cue.kind !== 'speaker-expression' || position.end !== undefined) return { ...cue, position };
  const { fadeInMs: _in, fadeOutMs: _out, easing: _easing, ...point } = cue;
  return { ...point, position };
}

function withSparse<K extends 'fadeInMs' | 'fadeOutMs' | 'easing'>(
  cue: SpeakerExpressionCue,
  key: K,
  value: SpeakerExpressionCue[K],
): SpeakerExpressionCue {
  const next = { ...cue };
  delete next[key];
  return value === undefined || value === 0 || value === 'linear'
    ? next
    : { ...next, [key]: value };
}

export function SpeakerExpressionCueFields({
  cue,
  recordId,
  pathParts,
  expressions,
  onChange,
}: {
  cue: SpeakerExpressionCue;
  recordId: string;
  pathParts: readonly string[];
  /** Expressions of the resolved speaker. Empty when the Line has none. */
  expressions: readonly { id: string; label: string }[];
  onChange: (cue: SpeakerExpressionCue) => void;
}) {
  const { t } = useTranslation('workspace');
  const span = cue.position.end !== undefined;
  const missing = !expressions.some((expression) => expression.id === cue.expressionId);
  return (
    <div className="space-y-2">
      <p className="text-xs text-muted-foreground">
        {t(span ? 'cueText.expression.spanHint' : 'cueText.expression.pointHint')}
      </p>
      <div className="grid gap-2 @3xl:grid-cols-2">
        <Label>
          {t('cueText.expression.expression')}
          <Select
            value={cue.expressionId}
            onValueChange={(value) => onChange({ ...cue, expressionId: String(value) })}
          >
            {missing && <SelectItem value={cue.expressionId}>{cue.expressionId}</SelectItem>}
            {expressions.map((expression) => (
              <SelectItem key={expression.id} value={expression.id}>
                {expression.label}
              </SelectItem>
            ))}
          </Select>
        </Label>
        <ExpressionWeightField
          value={cue.weight}
          onChange={(weight) => onChange(withExpressionWeight(cue, weight))}
        />
      </div>
      {span && (
        <div className="grid gap-2 @3xl:grid-cols-3">
          {(['fadeInMs', 'fadeOutMs'] as const).map((field) => (
            <Label key={field}>
              {t(`cueText.expression.${field}`)}
              <SemanticNumberInput
                collection="dialogues"
                recordId={recordId}
                pathParts={[...pathParts, field]}
                mode="integer"
                min="0"
                max={String(maxExpressionFadeMs)}
                value={cue[field] ?? 0}
                onChange={(event) => {
                  const value = Number(event.currentTarget.value);
                  if (Number.isInteger(value) && value >= 0 && value <= maxExpressionFadeMs)
                    onChange(withSparse(cue, field, value));
                }}
              />
            </Label>
          ))}
          <Label>
            {t('cueText.expression.easing')}
            <Select
              value={cue.easing ?? 'linear'}
              onValueChange={(value) =>
                onChange(withSparse(cue, 'easing', value as SpeakerExpressionCue['easing']))
              }
            >
              {expressionFadeEasingValues.map((easing) => (
                <SelectItem key={easing} value={easing}>
                  {t(`cueText.expression.easings.${easing}`)}
                </SelectItem>
              ))}
            </Select>
          </Label>
        </div>
      )}
    </div>
  );
}
