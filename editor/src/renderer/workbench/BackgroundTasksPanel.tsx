import { useEffect, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { resolveProjectDiagnosticTarget } from '@/diagnostics/diagnostic-navigation';
import { useProjectStore } from '@/project/project-store';
import { usePreferencesStore } from '@/stores/preferences-store';
import { useBackgroundProcessingStore } from '@/video/background-processing-store';
import { navigateToWorkbenchTarget } from './workbench-navigation';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';
import {
  BACKGROUND_RESOURCE_PRESETS,
  type BackgroundResourcePreset,
  type BackgroundTaskItem,
} from '../../shared/background-processing';

function formatElapsed(elapsedMs: number): string {
  const totalSeconds = Math.max(0, Math.floor(elapsedMs / 1000));
  const minutes = Math.floor(totalSeconds / 60);
  const seconds = totalSeconds % 60;
  return minutes > 0 ? `${minutes}m ${seconds}s` : `${seconds}s`;
}

function taskBadgeVariant(
  state: BackgroundTaskItem['state'],
): 'default' | 'secondary' | 'outline' | 'destructive' {
  switch (state) {
    case 'preparing':
      return 'default';
    case 'failed':
      return 'destructive';
    case 'cancelled':
    case 'paused':
      return 'outline';
    default:
      return 'secondary';
  }
}

export function BackgroundTasksPanel() {
  const { t } = useTranslation('workspace');
  const snapshot = useBackgroundProcessingStore((state) => state.snapshot);
  const refresh = useBackgroundProcessingStore((state) => state.refresh);
  const projectDocument = useProjectStore((state) => state.document);
  const project = isAuthoringProjectView(projectDocument) ? projectDocument : null;
  const projectSessionId = useProjectStore((state) => state.projectSessionId);
  const backgroundProcessing = usePreferencesStore((state) => state.backgroundProcessing);
  const setBackgroundProcessingPreferences = usePreferencesStore(
    (state) => state.setBackgroundProcessingPreferences,
  );
  const [now, setNow] = useState(() => Date.now());

  useEffect(() => {
    void refresh(projectSessionId);
  }, [projectSessionId, refresh]);

  useEffect(() => {
    if (snapshot.activeCount === 0) return;
    const timer = setInterval(() => setNow(Date.now()), 1000);
    return () => clearInterval(timer);
  }, [snapshot.activeCount]);

  async function togglePaused() {
    const nextPaused = !snapshot.paused;
    setBackgroundProcessingPreferences({ paused: nextPaused });
    try {
      await window.noveltea.setBackgroundProcessingPaused(nextPaused);
    } catch {
      /* Preference sync will reconcile on next snapshot. */
    }
  }

  function changePreset(value: string | null) {
    if (!value || !(BACKGROUND_RESOURCE_PRESETS as readonly string[]).includes(value)) return;
    setBackgroundProcessingPreferences({ resourcePreset: value as BackgroundResourcePreset });
  }

  async function handleCancel(task: BackgroundTaskItem) {
    if (!projectSessionId || !task.assetId) return;
    await window.noveltea.cancelVideoPreparation(projectSessionId, task.assetId);
    await refresh(projectSessionId);
  }

  async function handleResume(task: BackgroundTaskItem) {
    if (!projectSessionId || !task.assetId) return;
    await window.noveltea.resumeVideoPreparation(projectSessionId, task.assetId);
    await refresh(projectSessionId);
  }

  async function handleRetry(task: BackgroundTaskItem) {
    if (!projectSessionId || !task.assetId) return;
    await window.noveltea.retryVideoPreparation(projectSessionId, task.assetId);
    await refresh(projectSessionId);
  }

  function openAsset(task: BackgroundTaskItem) {
    if (!task.assetId || !project) return;
    const target = resolveProjectDiagnosticTarget(project, `/assets/${task.assetId}`);
    if (target) navigateToWorkbenchTarget(target);
  }

  return (
    <div className="space-y-3 p-3 text-xs" data-testid="background-tasks-panel">
      <div className="flex flex-wrap items-center justify-between gap-2">
        <div className="flex flex-wrap items-center gap-2">
          <Button size="sm" variant="outline" onClick={() => void togglePaused()}>
            {snapshot.paused
              ? t('backgroundTasks.resumeProcessing')
              : t('backgroundTasks.pauseProcessing')}
          </Button>
          <Select
            items={BACKGROUND_RESOURCE_PRESETS.map((value) => ({
              value,
              label: t(`backgroundTasks.presets.${value}`),
            }))}
            value={backgroundProcessing.resourcePreset}
            onValueChange={changePreset}
          >
            <SelectTrigger
              className="h-7 w-36 text-xs"
              aria-label={t('backgroundTasks.resourcePreset')}
            >
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              {BACKGROUND_RESOURCE_PRESETS.map((preset) => (
                <SelectItem key={preset} value={preset}>
                  {t(`backgroundTasks.presets.${preset}`)}
                </SelectItem>
              ))}
            </SelectContent>
          </Select>
          {snapshot.paused ? (
            <Badge variant="outline">{t('backgroundTasks.pausedBadge')}</Badge>
          ) : null}
        </div>
        <div className="text-muted-foreground">
          {snapshot.activeCount > 0 || snapshot.queuedCount > 0
            ? t('backgroundTasks.summaryActive', {
                active: snapshot.activeCount,
                queued: snapshot.queuedCount,
              })
            : t('backgroundTasks.summaryIdle')}
        </div>
      </div>

      {snapshot.tasks.length === 0 ? (
        <p className="text-muted-foreground">{t('bottomPanel.empty.backgroundTasks')}</p>
      ) : (
        <div className="space-y-2">
          {snapshot.tasks.map((task) => {
            const elapsedMs =
              task.state === 'preparing' && task.startedAtMs !== null
                ? Math.max(task.elapsedMs, now - task.startedAtMs)
                : task.elapsedMs;
            const progressPercent = task.progress !== null ? Math.round(task.progress * 100) : null;
            return (
              <div
                key={task.id}
                data-background-task-id={task.id}
                className="flex flex-wrap items-center justify-between gap-2 rounded border p-2"
              >
                <div className="min-w-0 flex-1 space-y-1">
                  <div className="flex flex-wrap items-center gap-2">
                    {task.assetId ? (
                      <button
                        type="button"
                        className="truncate font-medium underline-offset-2 hover:underline"
                        onClick={() => openAsset(task)}
                      >
                        {task.clipLabel}
                      </button>
                    ) : (
                      <span className="truncate font-medium">{task.clipLabel}</span>
                    )}
                    <Badge variant={taskBadgeVariant(task.state)}>
                      {t(`videoPreparation.${task.state}`)}
                    </Badge>
                    <span className="text-muted-foreground">
                      {t(`backgroundTasks.operations.${task.operation}`)}
                    </span>
                    {task.phase ? (
                      <span className="text-muted-foreground">
                        {t(`backgroundTasks.phases.${task.phase}`)}
                      </span>
                    ) : null}
                    {progressPercent !== null ? (
                      <span className="font-mono text-muted-foreground">{progressPercent}%</span>
                    ) : null}
                    {elapsedMs > 0 || task.state === 'preparing' ? (
                      <span className="font-mono text-muted-foreground">
                        {formatElapsed(elapsedMs)}
                      </span>
                    ) : null}
                  </div>
                  {task.state === 'preparing' && progressPercent !== null ? (
                    <div className="h-1.5 w-full max-w-xs overflow-hidden rounded bg-muted">
                      <div
                        className="h-full bg-primary transition-all"
                        style={{ width: `${progressPercent}%` }}
                      />
                    </div>
                  ) : null}
                  {task.message ? (
                    <p className="text-destructive" role="alert">
                      {task.failureKind
                        ? `${t(`backgroundTasks.failureKinds.${task.failureKind}`)}: `
                        : ''}
                      {task.message}
                    </p>
                  ) : null}
                </div>
                <div className="flex shrink-0 items-center gap-1">
                  {(task.state === 'queued' ||
                    task.state === 'preparing' ||
                    task.state === 'paused') &&
                  task.assetId ? (
                    <Button size="sm" variant="outline" onClick={() => void handleCancel(task)}>
                      {t('backgroundTasks.cancel')}
                    </Button>
                  ) : null}
                  {task.state === 'cancelled' && task.assetId ? (
                    <Button size="sm" variant="outline" onClick={() => void handleResume(task)}>
                      {t('backgroundTasks.resume')}
                    </Button>
                  ) : null}
                  {task.state === 'failed' && task.assetId ? (
                    <Button size="sm" variant="outline" onClick={() => void handleRetry(task)}>
                      {t('backgroundTasks.retry')}
                    </Button>
                  ) : null}
                </div>
              </div>
            );
          })}
        </div>
      )}
    </div>
  );
}
