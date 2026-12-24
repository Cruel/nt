import { useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { ColorField } from '@/components/ui/color-field';
import {
  identityColorMatrix,
  isIdentityColorMatrix,
} from '../../../../shared/project-schema/stage-node-attachments';
import {
  bakeColorAdjustments,
  neutralColorAdjustments,
  type ColorAdjustments,
} from '../color-adjustments';
import { ScrubNumberField } from './ScrubNumberField';

const SCALES = ['brightness', 'contrast', 'saturation'] as const;
const ROWS = ['R', 'G', 'B', 'A'] as const;
const COLUMNS = ['R', 'G', 'B', 'A', '+'] as const;

const matrixKey = (matrix: readonly number[]) => JSON.stringify(matrix);

export function StageColorMatrixField({
  value,
  disabled,
  onCommit,
}: {
  value: readonly number[] | undefined;
  disabled: boolean;
  onCommit: (next: number[] | undefined) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const matrix = value ?? identityColorMatrix;
  // The adjustments apply to the matrix found when they were last neutral. They stay usable until
  // something else changes the stored matrix.
  const [session, setSession] = useState({
    base: matrix,
    adjustments: neutralColorAdjustments,
    baked: matrixKey(matrix),
  });
  const pending = useRef(0);
  const [, settle] = useState(0);
  const foreign = pending.current === 0 && session.baked !== matrixKey(matrix);
  const { base, adjustments } = foreign
    ? { base: matrix, adjustments: neutralColorAdjustments }
    : session;

  const commit = async (next: number[], nextSession: Omit<typeof session, 'baked'>) => {
    pending.current += 1;
    setSession({ ...nextSession, baked: matrixKey(next) });
    try {
      return await onCommit(isIdentityColorMatrix(next) ? undefined : next);
    } finally {
      pending.current -= 1;
      settle((count) => count + 1);
    }
  };
  const adjust = (patch: Partial<ColorAdjustments>) => {
    const next = { ...adjustments, ...patch };
    return commit(bakeColorAdjustments(base, next), { base, adjustments: next });
  };
  const replace = (next: number[]) =>
    commit(next, { base: next, adjustments: neutralColorAdjustments });

  return (
    <div className="space-y-1">
      <div className="flex items-center justify-between">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.compositing.color')}
        </span>
        <Button
          type="button"
          size="xs"
          variant="ghost"
          disabled={disabled || isIdentityColorMatrix(matrix)}
          onClick={() => void replace([...identityColorMatrix])}
        >
          {t('stageInspector.compositing.resetColor')}
        </Button>
      </div>
      {SCALES.map((key) => (
        <ScrubNumberField
          key={key}
          label={t(`stageInspector.compositing.${key}`)}
          ariaLabel={t(`stageInspector.compositing.${key}`)}
          value={adjustments[key]}
          min={0}
          max={4}
          step={0.01}
          disabled={disabled}
          onCommit={(next) => adjust({ [key]: next })}
        />
      ))}
      <ScrubNumberField
        label={t('stageInspector.compositing.hue')}
        ariaLabel={t('stageInspector.compositing.hue')}
        value={adjustments.hueDeg}
        min={-180}
        max={180}
        step={1}
        suffix="°"
        disabled={disabled}
        onCommit={(hueDeg) => adjust({ hueDeg })}
      />
      <div className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.compositing.tint')}
        </span>
        <ColorField
          ariaLabel={t('stageInspector.compositing.tint')}
          value={adjustments.tint}
          disabled={disabled}
          clearable={false}
          compact
          onValueChange={(tint) => {
            if (tint) void adjust({ tint });
          }}
        />
      </div>
      <details>
        <summary className="cursor-pointer text-[11px] text-muted-foreground">
          {t('stageInspector.compositing.matrix')}
        </summary>
        <div
          role="group"
          aria-label={t('stageInspector.compositing.matrix')}
          className="mt-1 grid grid-cols-5 gap-0.5"
        >
          {matrix.map((entry, index) => {
            const label = `${ROWS[Math.floor(index / 5)]} ← ${COLUMNS[index % 5]}`;
            return (
              <ScrubNumberField
                key={label}
                ariaLabel={label}
                value={entry}
                step={0.01}
                precision={6}
                disabled={disabled}
                onCommit={(next) =>
                  replace(matrix.map((current, position) => (position === index ? next : current)))
                }
              />
            );
          })}
        </div>
      </details>
    </div>
  );
}
