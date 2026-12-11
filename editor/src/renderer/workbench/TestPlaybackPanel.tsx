import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { DiagnosticList, type EditorDiagnosticItem } from '@/diagnostics/DiagnosticList';
import { resolveProjectDiagnosticTarget } from '@/diagnostics/diagnostic-navigation';
import { useProjectStore } from '@/project/project-store';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { type AuthoringProject } from '../../shared/project-schema/authoring-project';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function getArray(value: unknown): unknown[] {
  return Array.isArray(value) ? value : [];
}

function getString(value: unknown, fallback = ''): string {
  return typeof value === 'string' ? value : fallback;
}

function getBoolean(value: unknown): boolean | null {
  return typeof value === 'boolean' ? value : null;
}

function getNumber(value: unknown): number | null {
  return typeof value === 'number' ? value : null;
}

function getText(value: unknown, fallback = ''): string {
  return typeof value === 'string' || typeof value === 'number' || typeof value === 'boolean'
    ? String(value)
    : fallback;
}

function JsonBlock({ value }: { value: unknown }) {
  return (
    <pre className="overflow-auto rounded border bg-muted/20 p-3 font-mono text-[11px] leading-relaxed">
      {JSON.stringify(value, null, 2)}
    </pre>
  );
}

function SpatialWarning({ value }: { value: unknown }) {
  const { t } = useTranslation('workspace');
  if (!isRecord(value) || !isRecord(value.warning)) return null;
  const warning = value.warning;
  const code = getString(warning.code);
  if (code !== 'test.spatial.inconclusive' && code !== 'test.spatial.provisional') return null;
  return (
    <div className="space-y-1 rounded bg-amber-500/10 p-2 text-amber-700 dark:text-amber-300">
      <div className="font-medium">
        {t(
          code === 'test.spatial.inconclusive'
            ? 'tests.spatialInconclusive'
            : 'tests.spatialProvisional',
        )}
      </div>
      <div>{getString(warning.message)}</div>
    </div>
  );
}

function normalizedSeverity(value: unknown): EditorDiagnosticItem['severity'] {
  return value === 'error' || value === 'warning' || value === 'info' ? value : 'warning';
}

function playbackDiagnosticItems(
  diagnostics: unknown[],
  project: AuthoringProject | null,
): EditorDiagnosticItem[] {
  return diagnostics.map((diagnostic) => {
    const item = isRecord(diagnostic) ? diagnostic : {};
    const path = getString(item.path) || getString(item.sourcePath) || undefined;
    return {
      severity: normalizedSeverity(item.severity),
      message: getString(item.message, JSON.stringify(diagnostic)),
      path: path
        ? `${path}${item.step_index !== undefined ? ` step ${getText(item.step_index)}` : ''}`
        : item.step_index !== undefined
          ? `step ${getText(item.step_index)}`
          : undefined,
      category: getString(item.category, 'diagnostic'),
      target: project && path ? resolveProjectDiagnosticTarget(project, path) : null,
    };
  });
}

export function TestPlaybackPanel() {
  const [showRaw, setShowRaw] = useState(false);
  const report = useWorkspaceStore((state) => state.lastPlaybackReport);
  const projectDocument = useProjectStore((state) => state.document);
  const project = isAuthoringProjectView(projectDocument) ? projectDocument : null;
  if (!report || !isRecord(report)) {
    return <p className="p-3 text-xs text-muted-foreground">No playback report yet.</p>;
  }

  const passed = getBoolean(report.passed);
  const failures = getArray(report.failures);
  const diagnostics = getArray(report.diagnostics);
  const observations = getArray(report.observations);
  const finalState = isRecord(report.final_state)
    ? report.final_state
    : isRecord(report.finalState)
      ? report.finalState
      : null;
  const steps = getArray(report.steps);
  const finalExpectations = getArray(report.finalExpectations);
  const finalPublication = isRecord(report.finalPublication) ? report.finalPublication : null;
  const events =
    steps.length > 0
      ? steps.flatMap((step) => (isRecord(step) ? getArray(step.events) : []))
      : getArray(report.events);

  return (
    <div className="space-y-3 p-3 text-xs">
      <div className="flex flex-wrap items-center gap-2">
        <Badge variant={passed === false ? 'destructive' : 'default'}>
          {passed === false ? 'failed' : 'passed'}
        </Badge>
        <span className="font-medium">{getString(report.id, 'Playback report')}</span>
        <span className="text-muted-foreground">
          {steps.length} step{steps.length === 1 ? '' : 's'}
        </span>
        <Button
          size="sm"
          variant="outline"
          className="ml-auto"
          onClick={() => setShowRaw(!showRaw)}
        >
          {showRaw ? 'Hide Raw' : 'Show Raw'}
        </Button>
      </div>

      {failures.length > 0 ? (
        <section className="space-y-2 rounded border p-3">
          <h3 className="text-sm font-medium">Failures</h3>
          {failures.map((failure, index) => (
            <div key={index} className="rounded bg-destructive/10 p-2 text-destructive">
              {String(failure)}
            </div>
          ))}
        </section>
      ) : null}

      {finalState ? (
        <section className="rounded border p-3">
          <h3 className="mb-2 text-sm font-medium">Final state</h3>
          <div className="grid gap-2 @3xl:grid-cols-5">
            <div>
              <span className="text-muted-foreground">Loaded</span>
              <div>{getText(finalState.loaded, 'false')}</div>
            </div>
            <div>
              <span className="text-muted-foreground">Running</span>
              <div>{getText(finalState.running, 'false')}</div>
            </div>
            <div>
              <span className="text-muted-foreground">Mode</span>
              <div>{getText(finalState.mode, 'none')}</div>
            </div>
            <div>
              <span className="text-muted-foreground">Title</span>
              <div>{getText(finalState.title)}</div>
            </div>
            <div>
              <span className="text-muted-foreground">Room</span>
              <div>{getText(finalState.current_room)}</div>
            </div>
          </div>
        </section>
      ) : null}

      <section className="space-y-2 rounded border p-3">
        <h3 className="text-sm font-medium">{steps.length > 0 ? 'Steps' : 'Observations'}</h3>
        {steps.length === 0 && observations.length === 0 ? (
          <div className="text-muted-foreground">No playback steps.</div>
        ) : null}
        {steps.map((step, index) => {
          const item = isRecord(step) ? step : {};
          const stepIndex = getNumber(item.index) ?? index;
          const handled = getBoolean(item.handled) === true;
          const expectations = getArray(item.expectations);
          const expectationFailed = expectations.some(
            (value) => isRecord(value) && getBoolean(value.passed) === false,
          );
          const stepDiagnostics = getArray(item.diagnostics);
          const failed =
            !handled ||
            expectationFailed ||
            stepDiagnostics.some((value) => {
              const diagnostic = isRecord(value) ? value : {};
              return getString(diagnostic.severity) === 'error';
            });
          return (
            <div key={index} className="space-y-2 rounded border p-2">
              <div className="flex items-center gap-2">
                <Badge variant="outline">{stepIndex + 1}</Badge>
                <span className="font-medium">Semantic input</span>
                <Badge variant={failed ? 'destructive' : 'secondary'}>
                  {failed ? 'failed' : 'passed'}
                </Badge>
                <span className="text-muted-foreground">
                  handled {getText(item.handled, 'false')}
                </span>
              </div>
              <SpatialWarning value={item.preActionSpatial} />
              {expectations.length > 0 ? (
                <div className="space-y-1">
                  {expectations.map((value, expectationIndex) => {
                    const expectation = isRecord(value) ? value : {};
                    const expectationPassed = getBoolean(expectation.passed) === true;
                    return (
                      <div
                        key={expectationIndex}
                        className="flex items-start gap-2 rounded bg-muted/20 p-2"
                      >
                        <Badge variant={expectationPassed ? 'secondary' : 'destructive'}>
                          {expectationPassed ? 'pass' : 'fail'}
                        </Badge>
                        <div>
                          <div className="font-medium">
                            {getString(expectation.id, 'expectation')}
                          </div>
                          <div className="text-muted-foreground">
                            {getString(expectation.message, 'No expectation message.')}
                          </div>
                          <SpatialWarning value={expectation.spatial} />
                          {isRecord(expectation.details) && (
                            <JsonBlock value={expectation.details} />
                          )}
                        </div>
                      </div>
                    );
                  })}
                </div>
              ) : null}
              <DiagnosticList items={playbackDiagnosticItems(stepDiagnostics, project)} />
            </div>
          );
        })}
        {steps.length === 0
          ? observations.map((observation, index) => {
              const item = isRecord(observation) ? observation : {};
              const stepIndex = getNumber(item.step_index) ?? index;
              const itemPassed = getBoolean(item.passed);
              const assertionFailures = getArray(item.assertion_failures);
              return (
                <div key={index} className="space-y-2 rounded border p-2">
                  <div className="flex items-center gap-2">
                    <Badge variant="outline">{stepIndex}</Badge>
                    <span className="font-medium">{getString(item.input, 'input')}</span>
                    <Badge variant={itemPassed === false ? 'destructive' : 'secondary'}>
                      {itemPassed === false ? 'failed' : 'passed'}
                    </Badge>
                  </div>
                  {assertionFailures.map((failure, failureIndex) => (
                    <div
                      key={failureIndex}
                      className="rounded bg-destructive/10 p-1 text-destructive"
                    >
                      {String(failure)}
                    </div>
                  ))}
                  <DiagnosticList
                    items={playbackDiagnosticItems(getArray(item.diagnostics), project)}
                  />
                </div>
              );
            })
          : null}
      </section>

      {diagnostics.length > 0 ? (
        <section className="space-y-2 rounded border p-3">
          <h3 className="text-sm font-medium">Report diagnostics</h3>
          <DiagnosticList items={playbackDiagnosticItems(diagnostics, project)} />
        </section>
      ) : null}

      {finalExpectations.length > 0 ? (
        <section className="space-y-2 rounded border p-3">
          <h3 className="text-sm font-medium">Final expectations</h3>
          {finalExpectations.map((value, index) => {
            const expectation = isRecord(value) ? value : {};
            const expectationPassed = getBoolean(expectation.passed) === true;
            return (
              <div key={index} className="flex items-start gap-2 rounded bg-muted/20 p-2">
                <Badge variant={expectationPassed ? 'secondary' : 'destructive'}>
                  {expectationPassed ? 'pass' : 'fail'}
                </Badge>
                <div>
                  <div className="font-medium">{getString(expectation.id, 'expectation')}</div>
                  <div className="text-muted-foreground">
                    {getString(expectation.message, 'No expectation message.')}
                  </div>
                  <SpatialWarning value={expectation.spatial} />
                  {isRecord(expectation.details) && <JsonBlock value={expectation.details} />}
                </div>
              </div>
            );
          })}
        </section>
      ) : null}

      {finalPublication ? (
        <section className="space-y-2 rounded border p-3">
          <h3 className="text-sm font-medium">Final publication</h3>
          <JsonBlock value={finalPublication} />
        </section>
      ) : null}

      {events.length > 0 ? (
        <section className="space-y-2 rounded border p-3">
          <h3 className="text-sm font-medium">Events</h3>
          <div className="grid gap-1 @3xl:grid-cols-2 @7xl:grid-cols-3">
            {events.slice(0, 60).map((event, index) => {
              const item = isRecord(event) ? event : {};
              return (
                <div key={index} className="rounded border p-2 font-mono text-[10px]">
                  {getText(item.type, 'event')}
                  {item.step_index !== undefined ? ` @${getText(item.step_index)}` : ''}
                </div>
              );
            })}
          </div>
        </section>
      ) : null}

      {showRaw ? <JsonBlock value={report} /> : null}
    </div>
  );
}
