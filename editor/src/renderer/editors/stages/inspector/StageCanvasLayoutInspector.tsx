import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { RecursiveConditionEditor } from '@/components/conditions/ConditionEditor';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { ScrubNumberField } from './ScrubNumberField';

type CanvasLayoutData = NonNullable<StageNodeData['canvasLayout']>;

export interface StageCanvasLayoutInspectorProps {
  canvasLayout: CanvasLayoutData;
  project: AuthoringProject | null | undefined;
  disabled: boolean;
  onCommit: (next: CanvasLayoutData) => Promise<boolean>;
}

export function StageCanvasLayoutInspector({
  canvasLayout,
  project,
  disabled,
  onCommit,
}: StageCanvasLayoutInspectorProps) {
  const { t } = useTranslation('workspace');
  const layouts = project
    ? Object.values(project.layouts).sort(
        (a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id),
      )
    : [];

  return (
    <div className="space-y-2">
      <label className="block space-y-1">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.canvasLayout.layout')}
        </span>
        <select
          aria-label={t('stageInspector.canvasLayout.layout')}
          value={canvasLayout.layout.$ref.id}
          disabled={disabled}
          onChange={(event) => {
            const id = event.currentTarget.value;
            if (!id) return;
            void onCommit({
              ...canvasLayout,
              layout: { $ref: { collection: 'layouts', id } },
            });
          }}
          className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          {!layouts.some((record) => record.id === canvasLayout.layout.$ref.id) ? (
            <option value={canvasLayout.layout.$ref.id}>{canvasLayout.layout.$ref.id}</option>
          ) : null}
          {layouts.map((record) => (
            <option key={record.id} value={record.id}>
              {record.label}
            </option>
          ))}
        </select>
      </label>

      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.canvasLayout.mode')}
        </span>
        <select
          aria-label={t('stageInspector.canvasLayout.mode')}
          value={canvasLayout.mode}
          disabled={disabled}
          onChange={(event) =>
            void onCommit({
              ...canvasLayout,
              mode: event.currentTarget.value as CanvasLayoutData['mode'],
            })
          }
          className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          <option value="bounds">{t('stageInspector.canvasLayout.modeBounds')}</option>
          <option value="screen">{t('stageInspector.canvasLayout.modeScreen')}</option>
        </select>
      </label>

      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageMount.duringModalActivity')}
        </span>
        <select
          aria-label={t('stageMount.duringModalActivity')}
          value={canvasLayout.duringModalActivity ?? 'hide'}
          disabled={disabled}
          onChange={(event) => {
            const { duringModalActivity: _old, ...rest } = canvasLayout;
            void onCommit(
              event.currentTarget.value === 'visible'
                ? { ...rest, duringModalActivity: 'visible' }
                : rest,
            );
          }}
          className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          <option value="hide">{t('stageMount.hide')}</option>
          <option value="visible">{t('stageMount.displayOnly')}</option>
        </select>
      </label>

      <ScrubNumberField
        label={t('stageInspector.canvasLayout.order')}
        ariaLabel={t('stageInspector.canvasLayout.order')}
        value={canvasLayout.order ?? 0}
        min={-2147483648}
        max={2147483647}
        step={1}
        precision={0}
        disabled={disabled}
        onCommit={(order) => {
          const intOrder = Math.trunc(order);
          if (intOrder === 0) {
            const { order: _old, ...rest } = canvasLayout;
            return onCommit(rest);
          }
          return onCommit({ ...canvasLayout, order: intOrder });
        }}
      />

      {project ? (
        <div className="space-y-1.5">
          <div className="flex items-center justify-between">
            <span className="text-[11px] text-muted-foreground">
              {t('stageInspector.canvasLayout.condition')}
            </span>
            {canvasLayout.condition ? (
              <Button
                type="button"
                size="xs"
                variant="ghost"
                disabled={disabled}
                onClick={() => {
                  const { condition: _old, ...rest } = canvasLayout;
                  void onCommit(rest);
                }}
              >
                {t('stageInspector.layering2d.clear')}
              </Button>
            ) : (
              <Button
                type="button"
                size="xs"
                variant="outline"
                disabled={disabled}
                onClick={() =>
                  void onCommit({
                    ...canvasLayout,
                    condition: { kind: 'always' },
                  })
                }
              >
                {t('stageInspector.canvasLayout.addCondition')}
              </Button>
            )}
          </div>
          {canvasLayout.condition ? (
            <fieldset disabled={disabled} className="min-w-0 rounded border border-border/60 p-1.5">
              <RecursiveConditionEditor
                value={canvasLayout.condition}
                project={project}
                compact
                onChange={(condition) => {
                  if (!disabled) void onCommit({ ...canvasLayout, condition });
                }}
              />
            </fieldset>
          ) : null}
        </div>
      ) : null}
    </div>
  );
}
