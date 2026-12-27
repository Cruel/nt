import { useTranslation } from 'react-i18next';
import { Switch } from '@/components/ui/switch';
import {
  STAGE_OUTPUT_INSPECTION_MODES,
  type StageOutputInspectionMode,
  type StageOutputInspectionReport,
  type StageOutputInspectionTarget,
} from '../../../../shared/preview-protocol';
import { formatBytes } from '../format-bytes';

/** Preview-only state. It never reaches the Project or its history. */
export interface StageOutputInspectionControl {
  target: StageOutputInspectionTarget | null;
  report: StageOutputInspectionReport | null;
  onChange: (next: StageOutputInspectionTarget | null) => void;
}

export function StageOutputInspection({
  index,
  control,
}: {
  index: number;
  control: StageOutputInspectionControl;
}) {
  const { t } = useTranslation('workspace');
  const key = 'stageInspector.outputs.inspection';
  const mode = control.target?.index === index ? control.target.mode : null;
  // An answer for another output or mode is still on its way.
  const report = mode && control.report?.index === index ? control.report : null;
  const block = report && mode ? report.unavailable[mode] : null;

  return (
    <div className="space-y-1">
      <label className="flex items-center justify-between gap-2 text-[11px]">
        <span className="text-muted-foreground">{t(`${key}.toggle`)}</span>
        <Switch
          size="sm"
          aria-label={t(`${key}.toggleAria`, { index: index + 1 })}
          checked={mode !== null}
          onCheckedChange={(checked) => control.onChange(checked ? { index, mode: 'final' } : null)}
        />
      </label>
      {mode !== null && (
        <div className="space-y-1 rounded border border-border/60 p-1.5 text-[11px]">
          <select
            aria-label={t(`${key}.modeAria`, { index: index + 1 })}
            value={mode}
            onChange={(event) =>
              control.onChange({
                index,
                mode: event.currentTarget.value as StageOutputInspectionMode,
              })
            }
            className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs"
          >
            {STAGE_OUTPUT_INSPECTION_MODES.map((entry) => (
              <option
                key={entry}
                value={entry}
                disabled={entry !== mode && Boolean(report?.unavailable[entry])}
              >
                {t(`${key}.modes.${entry}`)}
              </option>
            ))}
          </select>
          {mode === 'hdr-intensity' && !block && (
            <p className="text-muted-foreground">{t(`${key}.intensityScale`)}</p>
          )}
          {block && <p role="status">{t(`${key}.unavailable.${block}`)}</p>}
          {report?.failure && (
            <p role="status" className="text-destructive">
              {t(`${key}.failure`, { reason: report.failure })}
            </p>
          )}
          {report?.resolved && (
            <>
              <dl className="grid grid-cols-[auto_1fr] gap-x-2 text-muted-foreground">
                <dt>{t(`${key}.size`)}</dt>
                <dd>
                  {report.width} × {report.height}
                </dd>
                <dt>{t(`${key}.pipeline`)}</dt>
                <dd>
                  {t(`${key}.pipelineValue`, {
                    requested: report.requestedPipeline.toUpperCase(),
                    effective: report.effectivePipeline.toUpperCase(),
                  })}
                </dd>
                <dt>{t(`${key}.format`)}</dt>
                <dd>{report.format.toUpperCase()}</dd>
                <dt>{t(`${key}.passes`)}</dt>
                <dd>{report.passes || t(`${key}.direct`)}</dd>
                <dt>{t(`${key}.memory`)}</dt>
                <dd>{formatBytes(report.bytes)}</dd>
              </dl>
              {report.fallbackReason && (
                <p>{t(`${key}.fallback`, { reason: report.fallbackReason })}</p>
              )}
              {STAGE_OUTPUT_INSPECTION_MODES.some(
                (entry) => entry !== mode && report.unavailable[entry],
              ) && (
                <ul className="text-muted-foreground">
                  {STAGE_OUTPUT_INSPECTION_MODES.map((entry) => {
                    const reason = report.unavailable[entry];
                    return reason && entry !== mode ? (
                      <li key={entry}>
                        {t(`${key}.modes.${entry}`)}: {t(`${key}.unavailable.${reason}`)}
                      </li>
                    ) : null;
                  })}
                </ul>
              )}
            </>
          )}
        </div>
      )}
    </div>
  );
}
