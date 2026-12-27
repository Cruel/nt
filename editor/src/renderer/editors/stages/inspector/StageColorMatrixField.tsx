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

const MAX_HISTORY_ENTRIES = 64;

interface ColorSession {
  base: readonly number[];
  adjustments: ColorAdjustments;
}

const matrixKey = (matrix: readonly number[]) => JSON.stringify(matrix);

export function StageColorMatrixField({
  value,
  disabled,
  onScrub,
  onScrubCancel,
  onCommit,
}: {
  value: readonly number[] | undefined;
  disabled: boolean;
  onScrub?: (next: number[] | undefined) => void;
  onScrubCancel?: () => void;
  onCommit: (next: number[] | undefined) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const matrix = value ?? identityColorMatrix;
  const currentKey = matrixKey(matrix);
  // The adjustments apply to the matrix found when they were last neutral. Remember
  // baked matrices in this session so Reset + Undo / Redo restores the slider values.
  const historyRef = useRef<Map<string, ColorSession> | null>(null);
  if (!historyRef.current) {
    historyRef.current = new Map([
      [currentKey, { base: matrix, adjustments: neutralColorAdjustments }],
    ]);
  }
  const [session, setSession] = useState<ColorSession & { baked: string }>({
    base: matrix,
    adjustments: neutralColorAdjustments,
    baked: currentKey,
  });
  const pending = useRef(0);
  const [, settle] = useState(0);
  const foreign = pending.current === 0 && session.baked !== currentKey;
  const { base, adjustments } = foreign
    ? (historyRef.current.get(currentKey) ?? {
        base: matrix,
        adjustments: neutralColorAdjustments,
      })
    : session;

  const remember = (key: string, entry: ColorSession) => {
    const history = historyRef.current!;
    history.delete(key);
    history.set(key, entry);
    if (history.size > MAX_HISTORY_ENTRIES) {
      const oldest = history.keys().next().value;
      if (oldest !== undefined) history.delete(oldest);
    }
  };

  const commit = async (next: number[], nextSession: ColorSession) => {
    const nextKey = matrixKey(next);
    pending.current += 1;
    setSession({ ...nextSession, baked: nextKey });
    try {
      const ok = await onCommit(isIdentityColorMatrix(next) ? undefined : next);
      if (ok) {
        remember(nextKey, nextSession);
      }
      return ok;
    } finally {
      pending.current -= 1;
      settle((count) => count + 1);
    }
  };
  const adjust = (patch: Partial<ColorAdjustments>) => {
    const next = { ...adjustments, ...patch };
    return commit(bakeColorAdjustments(base, next), { base, adjustments: next });
  };
  const scrubAdjust = (patch: Partial<ColorAdjustments>) => {
    if (!onScrub) return;
    const baked = bakeColorAdjustments(base, { ...adjustments, ...patch });
    onScrub(isIdentityColorMatrix(baked) ? undefined : baked);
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
          onScrub={onScrub ? (next) => scrubAdjust({ [key]: next }) : undefined}
          onScrubCancel={onScrubCancel}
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
        onScrub={onScrub ? (hueDeg) => scrubAdjust({ hueDeg }) : undefined}
        onScrubCancel={onScrubCancel}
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
          onScrub={onScrub ? (tint) => scrubAdjust({ tint }) : undefined}
          onScrubCancel={onScrubCancel}
          onValueChange={(tint) => (tint ? adjust({ tint }) : undefined)}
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
                onScrub={
                  onScrub
                    ? (next) => {
                        const nextMatrix = matrix.map((current, position) =>
                          position === index ? next : current,
                        );
                        onScrub(isIdentityColorMatrix(nextMatrix) ? undefined : nextMatrix);
                      }
                    : undefined
                }
                onScrubCancel={onScrubCancel}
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
