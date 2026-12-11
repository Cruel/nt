import { useEffect, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { formatNumber } from '@/i18n/formatting';
import { Button } from '@/components/ui/button';
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogHeader,
  DialogTitle,
  DialogTrigger,
} from '@/components/ui/dialog';
import { Label } from '@/components/ui/label';
import { Switch } from '@/components/ui/switch';
import type { EnginePreviewController } from '@/hooks/use-engine-preview';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  previewPlayerSeedSchema,
  type PreviewPlayerHandle,
  type PreviewPlayerOperation,
  type PreviewPlayerSeed,
  type PreviewRollbackInspection,
} from '../../../shared/preview-player-protocol';
import { seenTargetOptions } from '../tests/ProfileTestFields';

const selectClass = 'w-full rounded border bg-background p-1.5';
const emptySeed = '{}';
function parseSeed(text: string): PreviewPlayerSeed | null {
  try {
    const result = previewPlayerSeedSchema.safeParse(JSON.parse(text));
    return result.success ? result.data : null;
  } catch {
    return null;
  }
}

export function PreviewPlayerControls({
  controller,
  project,
  disabled,
}: {
  controller: Pick<EnginePreviewController, 'requestPreviewPlayerHandle' | 'requestPreviewPlayer'>;
  project: AuthoringProject;
  disabled: boolean;
}) {
  const { t, i18n } = useTranslation('workspace');
  const [open, setOpen] = useState(false);
  const [busy, setBusy] = useState(false);
  const [handle, setHandle] = useState<PreviewPlayerHandle | null>(null);
  const [rollback, setRollback] = useState<PreviewRollbackInspection | null>(null);
  const [seedText, setSeedText] = useState(emptySeed);
  const [voice, setVoice] = useState('');
  const [error, setError] = useState<string | null>(null);
  const [status, setStatus] = useState('');
  const epoch = useRef(0);
  const inFlight = useRef(false);
  const seed = parseSeed(seedText);
  const seen = useMemo(() => seenTargetOptions(project, t), [project, t]);
  const locales = useMemo(
    () =>
      [
        ...new Set([
          ...Object.keys(project.localization.locales),
          ...(project.localization.audioLocales ?? []),
        ]),
      ].sort(),
    [project.localization],
  );
  useEffect(
    () => () => {
      epoch.current++;
    },
    [],
  );
  useEffect(() => {
    if (disabled) {
      epoch.current++;
      inFlight.current = false;
      setOpen(false);
      setBusy(false);
      setHandle(null);
      setRollback(null);
    }
  }, [disabled]);

  async function refresh() {
    if (inFlight.current || disabled) return;
    inFlight.current = true;
    const request = ++epoch.current;
    setBusy(true);
    setError(null);
    setStatus('');
    setHandle(null);
    setRollback(null);
    try {
      const next = await controller.requestPreviewPlayerHandle();
      if (epoch.current !== request) return;
      const result = await controller.requestPreviewPlayer(next, {
        type: 'preview.rollback.inspect',
      });
      if (epoch.current !== request) return;
      setHandle(result.handle);
      setRollback(result.rollback ?? null);
    } catch (reason) {
      if (epoch.current === request)
        setError(reason instanceof Error ? reason.message : String(reason));
    } finally {
      if (epoch.current === request) {
        inFlight.current = false;
        setBusy(false);
      }
    }
  }

  async function run(operation: PreviewPlayerOperation, label: string) {
    if (!handle || inFlight.current || disabled) return;
    inFlight.current = true;
    const request = ++epoch.current;
    setBusy(true);
    setError(null);
    setStatus('');
    try {
      const result = await controller.requestPreviewPlayer(handle, operation);
      if (epoch.current !== request) return;
      setHandle(result.handle);
      if (result.rollback) setRollback(result.rollback);
      if (operation.type === 'preview.profile.reset') {
        setSeedText(emptySeed);
        setVoice('');
        setRollback(null);
        const inspection = await controller.requestPreviewPlayer(result.handle, {
          type: 'preview.rollback.inspect',
        });
        if (epoch.current !== request) return;
        setHandle(inspection.handle);
        setRollback(inspection.rollback ?? null);
      }
      setStatus(label);
    } catch (reason) {
      if (epoch.current !== request) return;
      setError(reason instanceof Error ? reason.message : String(reason));
      if (
        typeof reason === 'object' &&
        reason !== null &&
        'code' in reason &&
        reason.code === 'preview.runtime.stale_handle'
      ) {
        setHandle(null);
        setRollback(null);
      }
    } finally {
      if (epoch.current === request) {
        inFlight.current = false;
        setBusy(false);
      }
    }
  }

  function changeOpen(value: boolean) {
    if (!value) {
      epoch.current++;
      inFlight.current = false;
      setBusy(false);
      setHandle(null);
      setRollback(null);
    }
    setOpen(value);
    if (value) void refresh();
  }

  function updateSeed(next: PreviewPlayerSeed) {
    setSeedText(JSON.stringify(next, null, 2));
  }
  const inactive = busy || !handle || disabled;
  return (
    <Dialog open={open} onOpenChange={changeOpen}>
      <DialogTrigger
        render={
          <Button
            size="sm"
            variant="outline"
            disabled={disabled}
            title={t('preview.playerControls.triggerTitle')}
          />
        }
      >
        {t('preview.playerControls.triggerLabel')}
      </DialogTrigger>
      <DialogContent className="max-h-[90vh] overflow-y-auto sm:max-w-lg">
        <DialogHeader>
          <DialogTitle>{t('preview.playerControls.dialogTitle')}</DialogTitle>
          <DialogDescription>{t('preview.playerControls.dialogDescription')}</DialogDescription>
        </DialogHeader>
        <div className="space-y-2">
          <div className="flex items-center justify-between">
            <h3 className="font-medium">{t('preview.playerControls.rollbackHistoryTitle')}</h3>
            <Button
              size="sm"
              variant="ghost"
              disabled={busy || disabled}
              onClick={() => void refresh()}
            >
              {t('preview.playerControls.refresh')}
            </Button>
          </div>
          {rollback ? (
            <>
              <Label className="flex items-center justify-between">
                {t('preview.playerControls.captureRollback')}
                <Switch
                  checked={rollback.enabled}
                  disabled={
                    inactive || (!rollback.enabled && project.settings.rollback?.enabled === false)
                  }
                  onCheckedChange={(enabled) =>
                    void run(
                      { type: 'preview.rollback.setEnabled', enabled },
                      enabled
                        ? t('preview.playerControls.rollbackEnabledStatus')
                        : t('preview.playerControls.rollbackClearedStatus'),
                    )
                  }
                />
              </Label>
              <div className="grid grid-cols-2 gap-1 tabular-nums text-muted-foreground">
                <span>
                  {t('preview.playerControls.rollbackSummary', {
                    depth: rollback.rollbackDepth,
                    status: rollback.canRollback
                      ? t('preview.playerControls.available')
                      : t('preview.playerControls.unavailable'),
                  })}
                </span>
                <span>
                  {t('preview.playerControls.rollforwardSummary', {
                    depth: rollback.rollforwardDepth,
                    status: rollback.canRollforward
                      ? t('preview.playerControls.available')
                      : t('preview.playerControls.unavailable'),
                  })}
                </span>
                <span className="col-span-2">
                  {t('preview.playerControls.memorySummary', {
                    retained: formatNumber(rollback.retainedBytes, i18n.resolvedLanguage),
                    budget: formatNumber(rollback.memoryBudgetBytes, i18n.resolvedLanguage),
                  })}
                </span>
              </div>
            </>
          ) : (
            <p className="text-muted-foreground">
              {busy
                ? t('preview.playerControls.inspecting')
                : t('preview.playerControls.refreshPrompt')}
            </p>
          )}
        </div>
        <div className="space-y-2 border-t pt-3">
          <h3 className="font-medium">{t('preview.playerControls.seedProgressionTitle')}</h3>
          <div className="grid grid-cols-2 gap-2">
            <Label>
              {t('preview.playerControls.unlockLabel')}
              <select
                className={selectClass}
                value=""
                disabled={inactive || !seed}
                onChange={(event) => {
                  if (seed && event.target.value)
                    updateSeed({ ...seed, unlocks: [...(seed.unlocks ?? []), event.target.value] });
                }}
              >
                <option value="">{t('preview.playerControls.addUnlock')}</option>
                {Object.keys(project.unlocks ?? {})
                  .filter((id) => !seed?.unlocks?.includes(id))
                  .map((id) => (
                    <option key={id}>{id}</option>
                  ))}
              </select>
            </Label>
            <Label>
              {t('preview.playerControls.propertyLabel')}
              <select
                className={selectClass}
                value=""
                disabled={inactive || !seed}
                onChange={(event) => {
                  const id = event.target.value;
                  const shape = project.profileProperties?.[id];
                  if (seed && shape)
                    updateSeed({
                      ...seed,
                      properties: { ...seed.properties, [id]: shape.defaultValue ?? null },
                    });
                }}
              >
                <option value="">{t('preview.playerControls.addProperty')}</option>
                {Object.keys(project.profileProperties ?? {})
                  .filter((id) => !Object.hasOwn(seed?.properties ?? {}, id))
                  .map((id) => (
                    <option key={id}>{id}</option>
                  ))}
              </select>
            </Label>
          </div>
          <Label>
            {t('preview.playerControls.seenContentLabel')}
            <select
              className={selectClass}
              value=""
              disabled={inactive || !seed}
              onChange={(event) => {
                const item = seen.find(
                  (option) => JSON.stringify(option.target) === event.target.value,
                );
                if (seed && item)
                  updateSeed({ ...seed, seen: [...(seed.seen ?? []), item.target] });
              }}
            >
              <option value="">{t('preview.playerControls.addTrackedContent')}</option>
              {seen
                .filter(
                  (item) =>
                    !seed?.seen?.some(
                      (target) => JSON.stringify(target) === JSON.stringify(item.target),
                    ),
                )
                .map((item) => (
                  <option key={JSON.stringify(item.target)} value={JSON.stringify(item.target)}>
                    {item.label}
                  </option>
                ))}
            </select>
          </Label>
          <Label>
            {t('preview.playerControls.seedJsonLabel')}
            <textarea
              className="min-h-28 w-full resize-y rounded border bg-background p-2 font-mono"
              value={seedText}
              onChange={(event) => setSeedText(event.target.value)}
              aria-invalid={!seed}
              disabled={inactive}
            />
          </Label>
          {!seed && <p className="text-destructive">{t('preview.playerControls.invalidSeed')}</p>}
          <Button
            size="sm"
            disabled={inactive || !seed}
            onClick={() => {
              if (seed)
                void run(
                  { type: 'preview.profile.seed', ...seed },
                  t('preview.playerControls.seededStatus'),
                );
            }}
          >
            {t('preview.playerControls.applySeed')}
          </Button>
        </div>
        <div className="space-y-2 border-t pt-3">
          <Label>
            {t('preview.playerControls.voiceLocaleLabel')}
            <select
              className={selectClass}
              value={voice}
              disabled={inactive}
              onChange={(event) => setVoice(event.target.value)}
            >
              <option value="">{t('preview.playerControls.followTextLocale')}</option>
              {locales.map((locale) => (
                <option key={locale}>{locale}</option>
              ))}
            </select>
          </Label>
          <Button
            size="sm"
            variant="outline"
            disabled={inactive}
            onClick={() =>
              void run(
                { type: 'preview.settings.setVoiceLocale', locale: voice || null },
                t('preview.playerControls.voiceLocaleAppliedStatus'),
              )
            }
          >
            {t('preview.playerControls.applyVoiceLocale')}
          </Button>
        </div>
        <div className="space-y-2 border-t pt-3">
          <p className="text-muted-foreground">{t('preview.playerControls.resetDescription')}</p>
          <Button
            size="sm"
            variant="outline"
            disabled={inactive}
            onClick={() =>
              void run({ type: 'preview.profile.reset' }, t('preview.playerControls.resetStatus'))
            }
          >
            {t('preview.playerControls.resetButton')}
          </Button>
        </div>
        {error && (
          <p role="alert" className="text-destructive">
            {t('preview.playerControls.errorWithRefresh', { error })}
          </p>
        )}
        {status && <p role="status">{status}</p>}
      </DialogContent>
    </Dialog>
  );
}
