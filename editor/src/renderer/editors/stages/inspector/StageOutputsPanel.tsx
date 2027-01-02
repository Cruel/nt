import { useId, useMemo, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { ArrowDown, ArrowUp, MonitorPlay, Plus, Trash2 } from 'lucide-react';
import { Button } from '@/components/ui/button';
import { Switch } from '@/components/ui/switch';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import { MaterialSelector } from '@/components/materials/MaterialSelector';
import { emptyMaterialApplication } from '../../../../shared/project-schema/authoring-material-applications';
import { parseVariableData } from '../../../../shared/project-schema/authoring-variables';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import {
  DEFAULT_STAGE_BLOOM,
  MAX_STAGE_BLOOM_INTENSITY,
  MAX_STAGE_BLOOM_THRESHOLD,
  MAX_STAGE_OUTPUT_POSTPROCESS_PASSES,
  MAX_STAGE_SURFACE_AXIS,
  MAX_STAGE_SURFACE_SCALE,
  stageOutputName,
  stageOutputPassSchema,
  stageSurfaceSizeError,
} from '../../../../shared/project-schema/authoring-spatial';
import type { StageData, StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { commitStageOutputs, uniqueSpatialId } from '../spatial-record-editing';
import { InspectorSection } from './InspectorSection';
import { StageOutputInspection, type StageOutputInspectionControl } from './StageOutputInspection';
import { ScrubNumberField } from './ScrubNumberField';

type StageOutput = NonNullable<StageData['outputs']>[number];
type SurfaceTarget = Extract<StageOutput['target'], { kind: 'surface' }>;

const ENTITY_ID_PATTERN = /^[a-z][a-z0-9]*(?:-[a-z0-9]+)*$/;

function collectCameraPaths(nodes: readonly StageNodeData[], prefix: string[] = []): string[][] {
  const result: string[][] = [];
  for (const node of nodes) {
    const path = [...prefix, node.id];
    if (node.camera) result.push(path);
    if (node.children?.length) {
      result.push(...collectCameraPaths(node.children, path));
    }
  }
  return result;
}

function collectNodePaths(nodes: readonly StageNodeData[], prefix: string[] = []): string[][] {
  return nodes.flatMap((node) => {
    const path = [...prefix, node.id];
    return [path, ...collectNodePaths(node.children ?? [], path)];
  });
}

function OutputNameField({
  label,
  ariaLabel,
  name,
  optional = false,
  placeholder,
  taken,
  disabled,
  onCommit,
}: {
  label: string;
  ariaLabel: string;
  name: string | undefined;
  optional?: boolean;
  placeholder?: string;
  taken: readonly string[];
  disabled: boolean;
  onCommit: (next: string | undefined) => void;
}) {
  const { t } = useTranslation('workspace');
  const errorId = useId();
  const [draft, setDraft] = useState<string | null>(null);
  const value = (draft ?? name ?? '').trim();
  const error = taken.includes(value)
    ? t('stageInspector.outputs.nameDuplicate', { name: value })
    : (value === '' ? optional : ENTITY_ID_PATTERN.test(value))
      ? null
      : t('stageInspector.outputs.nameInvalid');
  return (
    <div className="space-y-0.5">
      <label className="block space-y-0.5">
        <span className="text-[11px] text-muted-foreground">{label}</span>
        <input
          type="text"
          aria-label={ariaLabel}
          aria-invalid={error !== null}
          aria-describedby={error ? errorId : undefined}
          value={draft ?? name ?? ''}
          placeholder={placeholder}
          disabled={disabled}
          onChange={(event) => setDraft(event.currentTarget.value)}
          onBlur={() => {
            // A rejected name stays visible with its error until it is corrected.
            if (draft === null || error) return;
            setDraft(null);
            if (value !== (name ?? '')) onCommit(value || undefined);
          }}
          onKeyDown={(event) => {
            if (event.key === 'Escape') setDraft(null);
          }}
          className="block h-6 w-full rounded border border-input bg-background px-1.5 font-mono text-[11px] aria-invalid:border-destructive disabled:opacity-50"
        />
      </label>
      {error && (
        <p id={errorId} role="alert" className="text-[11px] text-destructive">
          {error}
        </p>
      )}
    </div>
  );
}

interface SurfaceOutputFieldsProps {
  index: number;
  target: SurfaceTarget;
  nodePaths: readonly string[][];
  disabled: boolean;
  onChange: (next: SurfaceTarget) => void;
  onError: (message: string) => void;
}

function SurfaceOutputFields({
  index,
  target,
  nodePaths,
  disabled,
  onChange,
  onError,
}: SurfaceOutputFieldsProps) {
  const { t } = useTranslation('workspace');
  const label = { index: index + 1 };
  const { scale, width, height, ...unsized } = target;
  const fixed = width !== undefined && height !== undefined;
  const excluded = target.exclude ?? [];
  const excludedKeys = excluded.map((address) =>
    [...address.compositionInstances, address.terminal].map((part) => part.join('/')).join(':'),
  );
  const setExcluded = (next: typeof excluded) => {
    const { exclude: _old, ...rest } = target;
    onChange(next.length > 0 ? { ...rest, exclude: next } : rest);
  };
  const setFixed = (next: { width: number; height: number }) => {
    if (stageSurfaceSizeError(next)) onError(t('stageInspector.outputs.pixelLimit'));
    else onChange({ ...unsized, ...next });
  };
  const available = nodePaths.filter((path) => !excludedKeys.includes(path.join('/')));
  return (
    <div className="space-y-1.5">
      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.outputs.size')}
        </span>
        <select
          aria-label={t('stageInspector.outputs.sizeAria', label)}
          value={fixed ? 'fixed' : 'scale'}
          disabled={disabled}
          onChange={(event) =>
            onChange(
              event.currentTarget.value === 'fixed'
                ? { ...unsized, width: 1024, height: 576 }
                : unsized,
            )
          }
          className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          <option value="scale">{t('stageInspector.outputs.sizeScale')}</option>
          <option value="fixed">{t('stageInspector.outputs.sizeFixed')}</option>
        </select>
      </label>
      {fixed ? (
        <div className="grid grid-cols-2 gap-1">
          <ScrubNumberField
            label="W"
            ariaLabel={t('stageInspector.outputs.surfaceWidth', label)}
            value={width}
            min={1}
            max={MAX_STAGE_SURFACE_AXIS}
            step={1}
            precision={0}
            disabled={disabled}
            onCommit={(next) => setFixed({ width: next, height })}
          />
          <ScrubNumberField
            label="H"
            ariaLabel={t('stageInspector.outputs.surfaceHeight', label)}
            value={height}
            min={1}
            max={MAX_STAGE_SURFACE_AXIS}
            step={1}
            precision={0}
            disabled={disabled}
            onCommit={(next) => setFixed({ width, height: next })}
          />
        </div>
      ) : (
        <ScrubNumberField
          label="×"
          ariaLabel={t('stageInspector.outputs.surfaceScale', label)}
          value={scale ?? 1}
          min={0.01}
          max={MAX_STAGE_SURFACE_SCALE}
          step={0.05}
          disabled={disabled}
          onCommit={(next) => onChange(next === 1 ? unsized : { ...unsized, scale: next })}
        />
      )}
      <label className="flex items-center justify-between gap-2">
        <span
          className="text-[11px] text-muted-foreground"
          title={t('stageInspector.outputs.forwardInputHint')}
        >
          {t('stageInspector.outputs.forwardInput')}
        </span>
        <input
          type="checkbox"
          aria-label={t('stageInspector.outputs.forwardInputAria', label)}
          checked={target.forwardInput ?? false}
          disabled={disabled}
          onChange={(event) => {
            const { forwardInput: _old, ...rest } = target;
            onChange(event.currentTarget.checked ? { ...rest, forwardInput: true } : rest);
          }}
        />
      </label>
      <div className="space-y-1">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.outputs.exclude')}
        </span>
        {excluded.map((_address, position) => (
          <div
            key={excludedKeys[position]}
            className="flex items-center justify-between gap-1 font-mono text-[11px]"
          >
            <span className="truncate">{excludedKeys[position]}</span>
            <button
              type="button"
              disabled={disabled}
              aria-label={t('stageInspector.outputs.includeNode', {
                ...label,
                node: excludedKeys[position],
              })}
              onClick={() => setExcluded(excluded.filter((_, i) => i !== position))}
              className="flex size-5 items-center justify-center rounded text-muted-foreground hover:bg-destructive/15 hover:text-destructive disabled:pointer-events-none disabled:opacity-40"
            >
              <Trash2 className="size-3" aria-hidden="true" />
            </button>
          </div>
        ))}
        <select
          aria-label={t('stageInspector.outputs.excludeAria', label)}
          value=""
          disabled={disabled || available.length === 0}
          onChange={(event) => {
            const terminal = event.currentTarget.value.split('/').filter(Boolean);
            if (terminal.length) setExcluded([...excluded, { compositionInstances: [], terminal }]);
          }}
          className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          <option value="">{t('stageInspector.outputs.excludeNode')}</option>
          {available.map((path) => (
            <option key={path.join('/')} value={path.join('/')}>
              {path.join('/')}
            </option>
          ))}
        </select>
      </div>
    </div>
  );
}

const BLOOM_FIELDS = [
  ['threshold', MAX_STAGE_BLOOM_THRESHOLD],
  ['softKnee', 1],
  ['intensity', MAX_STAGE_BLOOM_INTENSITY],
  ['scatter', 1],
] as const;

function OutputBloomFields({
  bloom,
  index,
  disabled,
  onChange,
}: {
  bloom: StageOutput['bloom'];
  index: number;
  disabled: boolean;
  onChange: (next: StageOutput['bloom']) => void;
}) {
  const { t } = useTranslation('workspace');
  const label = { index: index + 1 };
  return (
    <div className="space-y-1.5">
      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.outputs.bloom')}
        </span>
        <Switch
          size="sm"
          aria-label={t('stageInspector.outputs.bloomAria', label)}
          checked={bloom !== undefined}
          disabled={disabled}
          onCheckedChange={(checked) => onChange(checked ? {} : undefined)}
        />
      </label>
      {bloom &&
        BLOOM_FIELDS.map(([field, max]) => (
          <div key={field} className="flex items-center justify-between gap-2">
            <span className="text-[11px] text-muted-foreground">
              {t(`stageInspector.outputs.bloomFields.${field}`)}
            </span>
            <ScrubNumberField
              ariaLabel={t(`stageInspector.outputs.bloomFieldsAria.${field}`, label)}
              value={bloom[field] ?? DEFAULT_STAGE_BLOOM[field]}
              min={0}
              max={max}
              step={0.05}
              disabled={disabled}
              onCommit={(next) => {
                const { [field]: _old, ...rest } = bloom;
                onChange(next === DEFAULT_STAGE_BLOOM[field] ? rest : { ...rest, [field]: next });
              }}
            />
          </div>
        ))}
    </div>
  );
}

function OutputPostprocessFields({
  project,
  chain,
  index,
  disabled,
  onChange,
}: {
  project: AuthoringProject;
  chain: NonNullable<StageOutput['postprocess']>;
  index: number;
  disabled: boolean;
  onChange: (next: NonNullable<StageOutput['postprocess']>) => void;
}) {
  const { t } = useTranslation('workspace');
  // A Stage has no Property owner, so output passes bind Global Properties only.
  const properties = useMemo(
    () =>
      Object.entries(project.variables)
        .flatMap(([id, record]) => {
          const data = parseVariableData(record.data);
          return data
            ? [{ id, contract: { type: data.type, label: record.label }, defaultValue: data.value }]
            : [];
        })
        .sort((left, right) => left.id.localeCompare(right.id)),
    [project.variables],
  );
  const move = (from: number, to: number) => {
    const next = [...chain];
    const pass = next.splice(from, 1)[0];
    if (pass) {
      next.splice(to, 0, pass);
      onChange(next);
    }
  };

  return (
    <fieldset
      disabled={disabled}
      className="space-y-1.5"
      data-workbench-anchor="outputs.postprocess"
    >
      <legend className="text-[11px] font-medium">{t('stageInspector.outputs.postprocess')}</legend>
      {chain.map((pass, position) => {
        const label = { index: index + 1, pass: position + 1 };
        return (
          <div key={position} className="space-y-1 rounded border p-1.5">
            <div className="flex justify-end gap-1">
              <Button
                type="button"
                size="xs"
                variant="ghost"
                disabled={disabled || position === 0}
                aria-label={t('stageInspector.outputs.movePassUp', label)}
                onClick={() => move(position, position - 1)}
              >
                <ArrowUp aria-hidden="true" />
              </Button>
              <Button
                type="button"
                size="xs"
                variant="ghost"
                disabled={disabled || position === chain.length - 1}
                aria-label={t('stageInspector.outputs.movePassDown', label)}
                onClick={() => move(position, position + 1)}
              >
                <ArrowDown aria-hidden="true" />
              </Button>
              <Button
                type="button"
                size="xs"
                variant="ghost"
                disabled={disabled}
                aria-label={t('stageInspector.outputs.removePass', label)}
                onClick={() => onChange(chain.filter((_, i) => i !== position))}
              >
                <Trash2 aria-hidden="true" />
              </Button>
            </div>
            <MaterialApplicationEditor
              project={project}
              value={pass}
              expectedRole="postprocess"
              ariaLabel={t('stageInspector.outputs.passMaterial', label)}
              allowClear={false}
              properties={properties}
              onChange={(value) => {
                if (disabled) return;
                const next =
                  value && value.material.$ref.id !== pass.material.$ref.id
                    ? emptyMaterialApplication(value.material.$ref.id)
                    : value;
                if (!next) return;
                const parsed = stageOutputPassSchema.safeParse(
                  pass.clock ? { ...next, clock: pass.clock } : next,
                );
                if (parsed.success)
                  onChange(chain.map((entry, i) => (i === position ? parsed.data : entry)));
              }}
            />
            <label className="block space-y-0.5">
              <span className="text-[10px] text-muted-foreground">
                {t('stageInspector.outputs.passClock')}
              </span>
              <select
                aria-label={t('stageInspector.outputs.passClockLabel', label)}
                className="h-7 w-full rounded border bg-background px-1 text-xs"
                disabled={disabled}
                value={pass.clock ?? 'gameplay'}
                onChange={(event) => {
                  const { clock: _old, ...rest } = pass;
                  const next =
                    event.target.value === 'unscaled'
                      ? { ...rest, clock: 'unscaled' as const }
                      : rest;
                  onChange(chain.map((entry, i) => (i === position ? next : entry)));
                }}
              >
                <option value="gameplay">{t('stageInspector.outputs.passClockGameplay')}</option>
                <option value="unscaled">{t('stageInspector.outputs.passClockUnscaled')}</option>
              </select>
            </label>
          </div>
        );
      })}
      {!disabled && chain.length < MAX_STAGE_OUTPUT_POSTPROCESS_PASSES && (
        <MaterialSelector
          project={project}
          value={null}
          expectedRole="postprocess"
          ariaLabel={t('stageInspector.outputs.addPass', { index: index + 1 })}
          onValueChange={(id) =>
            onChange([...chain, { ...emptyMaterialApplication(id), parameters: {} }])
          }
        />
      )}
    </fieldset>
  );
}

export interface StageOutputsPanelProps {
  project?: AuthoringProject | null;
  stageId: string;
  data: StageData;
  disabled: boolean;
  onError: (message: string | null) => void;
  inspection?: StageOutputInspectionControl;
}

export function StageOutputsPanel({
  project,
  stageId,
  data,
  disabled,
  onError,
  inspection,
}: StageOutputsPanelProps) {
  const { t } = useTranslation('workspace');
  const cameraPaths = useMemo(() => collectCameraPaths(data.nodes), [data.nodes]);
  const nodePaths = useMemo(() => collectNodePaths(data.nodes), [data.nodes]);
  const outputs = data.outputs ?? [];
  const primaryViewport = outputs.findIndex((output) => output.target.kind === 'viewport');
  const otherNames = (index: number) =>
    outputs.flatMap((output, i) => (i === index ? [] : (stageOutputName(output) ?? [])));

  const commit = (next: StageData['outputs'], label: string) => {
    void commitStageOutputs(stageId, data.outputs, next, label)
      .then((result) =>
        onError(
          result.ok ? null : (result.diagnostics[0]?.message ?? t('stageAttachments.rejected')),
        ),
      )
      .catch((reason: unknown) =>
        onError(reason instanceof Error ? reason.message : String(reason)),
      );
  };

  const updateOutput = (index: number, nextOutput: StageOutput) => {
    const next = outputs.map((item, i) => (i === index ? nextOutput : item));
    commit(next, t('stageInspector.outputs.commands.edit'));
  };

  const addOutput = () => {
    const firstCamera = cameraPaths[0];
    if (!firstCamera) return;
    const hasViewport = outputs.some((item) => item.target.kind === 'viewport');
    const newOutput: StageOutput = hasViewport
      ? {
          camera: { compositionInstances: [], terminal: firstCamera },
          target: {
            kind: 'surface',
            surface: uniqueSpatialId('surface', otherNames(-1)),
          },
        }
      : {
          camera: { compositionInstances: [], terminal: firstCamera },
          target: { kind: 'viewport' },
        };
    commit([...outputs, newOutput], t('stageInspector.outputs.commands.add'));
  };

  const removeOutput = (index: number) => {
    // Later outputs move up, so an inspected position would name another output.
    if (inspection?.target && inspection.target.index >= index) inspection.onChange(null);
    const next = outputs.filter((_, i) => i !== index);
    commit(next.length > 0 ? next : undefined, t('stageInspector.outputs.commands.remove'));
  };

  return (
    <InspectorSection
      title={t('stageInspector.outputs.title')}
      icon={<MonitorPlay className="size-3.5 text-sky-500" aria-hidden="true" />}
      badge={
        outputs.length > 0 ? (
          <span className="rounded bg-muted px-1 text-[10px] text-muted-foreground">
            {outputs.length}
          </span>
        ) : null
      }
      defaultOpen
    >
      {outputs.length === 0 ? (
        <p className="text-[11px] text-muted-foreground">
          {cameraPaths.length > 0
            ? t('stageInspector.outputs.implicitDefault', { camera: cameraPaths[0]!.join('/') })
            : t('stageInspector.outputs.noCameras')}
        </p>
      ) : (
        <div className="space-y-2">
          {outputs.map((output, index) => {
            const cameraKey = output.camera.terminal.join('/');
            const isCompositionCamera = output.camera.compositionInstances.length > 0;
            const cameraKnown =
              !isCompositionCamera && cameraPaths.some((path) => path.join('/') === cameraKey);

            return (
              <div
                key={`${index}:${cameraKey}:${output.target.kind}`}
                className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0"
              >
                <div className="flex items-center justify-between gap-1">
                  <span className="text-[11px] font-medium text-foreground">
                    {t('stageInspector.outputs.itemTitle', { index: index + 1 })}
                    {stageOutputName(output) && (
                      <code className="ml-1 font-normal text-muted-foreground">
                        {stageOutputName(output)}
                      </code>
                    )}
                  </span>
                  <button
                    type="button"
                    disabled={disabled}
                    aria-label={t('stageInspector.outputs.removeOutput', { index: index + 1 })}
                    onClick={() => removeOutput(index)}
                    className="flex size-5 items-center justify-center rounded text-muted-foreground hover:bg-destructive/15 hover:text-destructive disabled:pointer-events-none disabled:opacity-40"
                  >
                    <Trash2 className="size-3" aria-hidden="true" />
                  </button>
                </div>

                <label className="block space-y-0.5">
                  <span className="text-[11px] text-muted-foreground">
                    {t('stageInspector.outputs.camera')}
                  </span>
                  <select
                    aria-label={t('stageInspector.outputs.cameraAria', { index: index + 1 })}
                    value={cameraKey}
                    disabled={disabled || isCompositionCamera}
                    onChange={(event) => {
                      const terminal = event.currentTarget.value.split('/').filter(Boolean);
                      if (!terminal.length) return;
                      updateOutput(index, {
                        ...output,
                        camera: { compositionInstances: [], terminal },
                      });
                    }}
                    className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
                  >
                    {!cameraKnown ? <option value={cameraKey}>{cameraKey}</option> : null}
                    {cameraPaths.map((path) => {
                      const key = path.join('/');
                      return (
                        <option key={key} value={key}>
                          {key}
                        </option>
                      );
                    })}
                  </select>
                </label>

                <label className="flex items-center justify-between gap-2">
                  <span className="text-[11px] text-muted-foreground">
                    {t('stageInspector.outputs.targetKind')}
                  </span>
                  <select
                    aria-label={t('stageInspector.outputs.targetKindAria', { index: index + 1 })}
                    value={output.target.kind}
                    disabled={disabled}
                    onChange={(event) => {
                      const kind = event.currentTarget.value as 'viewport' | 'surface';
                      if (kind === output.target.kind) return;
                      if (kind === 'viewport') {
                        updateOutput(index, { ...output, target: { kind: 'viewport' } });
                      } else {
                        // A surface has no ID, so its name keeps the selector that scripts use.
                        const { id, ...rest } = output;
                        updateOutput(index, {
                          ...rest,
                          target: {
                            kind: 'surface',
                            surface: id ?? uniqueSpatialId('surface', otherNames(index)),
                          },
                        });
                      }
                    }}
                    className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
                  >
                    <option value="viewport">{t('stageInspector.outputs.targetViewport')}</option>
                    <option value="surface">{t('stageInspector.outputs.targetSurface')}</option>
                  </select>
                </label>

                <label className="flex items-center justify-between gap-2">
                  <span className="text-[11px] text-muted-foreground">
                    {t('stageInspector.outputs.colorPipeline')}
                  </span>
                  <select
                    aria-label={t('stageInspector.outputs.colorPipelineAria', {
                      index: index + 1,
                    })}
                    value={output.colorPipeline ?? 'sdr'}
                    disabled={disabled}
                    onChange={(event) => {
                      const nextPipeline = event.currentTarget.value as 'sdr' | 'hdr';
                      // Bloom is invalid on SDR, so it leaves with HDR.
                      const { colorPipeline: _old, bloom: _bloom, ...rest } = output;
                      updateOutput(
                        index,
                        nextPipeline === 'hdr' ? { ...rest, colorPipeline: 'hdr' } : rest,
                      );
                    }}
                    className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
                  >
                    <option value="sdr">{t('stageInspector.outputs.colorPipelineSdr')}</option>
                    <option value="hdr">{t('stageInspector.outputs.colorPipelineHdr')}</option>
                  </select>
                </label>

                {output.colorPipeline === 'hdr' && (
                  <OutputBloomFields
                    bloom={output.bloom}
                    index={index}
                    disabled={disabled}
                    onChange={(bloom) => {
                      const { bloom: _old, ...rest } = output;
                      updateOutput(index, bloom ? { ...rest, bloom } : rest);
                    }}
                  />
                )}

                {inspection && <StageOutputInspection index={index} control={inspection} />}

                {project && (
                  <OutputPostprocessFields
                    project={project}
                    chain={output.postprocess ?? []}
                    index={index}
                    disabled={disabled}
                    onChange={(postprocess) => {
                      const { postprocess: _old, ...rest } = output;
                      updateOutput(index, postprocess.length ? { ...rest, postprocess } : rest);
                    }}
                  />
                )}

                {output.target.kind === 'surface' ? (
                  <>
                    <OutputNameField
                      key={output.target.surface}
                      label={t('stageInspector.outputs.surfaceId')}
                      ariaLabel={t('stageInspector.outputs.surfaceIdAria', { index: index + 1 })}
                      name={output.target.surface}
                      taken={otherNames(index)}
                      disabled={disabled}
                      onCommit={(surface) => {
                        if (output.target.kind === 'surface' && surface)
                          updateOutput(index, { ...output, target: { ...output.target, surface } });
                      }}
                    />
                    <SurfaceOutputFields
                      index={index}
                      target={output.target}
                      nodePaths={nodePaths}
                      disabled={disabled}
                      onChange={(target) => updateOutput(index, { ...output, target })}
                      onError={onError}
                    />
                  </>
                ) : (
                  <div className="space-y-1.5">
                    <OutputNameField
                      key={output.id}
                      label={t('stageInspector.outputs.viewportId')}
                      ariaLabel={t('stageInspector.outputs.viewportIdAria', { index: index + 1 })}
                      name={output.id}
                      optional
                      placeholder={
                        index === primaryViewport ? t('stageInspector.outputs.primary') : ''
                      }
                      taken={otherNames(index)}
                      disabled={disabled}
                      onCommit={(id) => {
                        const { id: _old, ...rest } = output;
                        updateOutput(index, id ? { id, ...rest } : rest);
                      }}
                    />
                    <div className="flex items-center justify-between gap-2">
                      <span className="text-[11px] text-muted-foreground">
                        {t('stageInspector.outputs.visible')}
                      </span>
                      <Switch
                        size="sm"
                        aria-label={t('stageInspector.outputs.visibleAria', { index: index + 1 })}
                        checked={output.target.visible ?? true}
                        disabled={disabled}
                        onCheckedChange={(visible) => {
                          if (output.target.kind !== 'viewport') return;
                          const { visible: _old, ...rest } = output.target;
                          updateOutput(index, {
                            ...output,
                            target: visible ? rest : { ...rest, visible: false },
                          });
                        }}
                      />
                    </div>
                    <div className="flex items-center justify-between gap-2">
                      <span className="text-[11px] text-muted-foreground">
                        {t('stageInspector.outputs.admitsInput')}
                      </span>
                      <Switch
                        size="sm"
                        aria-label={t('stageInspector.outputs.admitsInputAria', {
                          index: index + 1,
                        })}
                        checked={output.target.admitsInput ?? true}
                        disabled={disabled}
                        onCheckedChange={(admitsInput) => {
                          if (output.target.kind !== 'viewport') return;
                          const { admitsInput: _old, ...rest } = output.target;
                          updateOutput(index, {
                            ...output,
                            target: admitsInput ? rest : { ...rest, admitsInput: false },
                          });
                        }}
                      />
                    </div>
                    <div className="space-y-1">
                      <div className="flex items-center justify-between">
                        <span className="text-[11px] text-muted-foreground">
                          {t('stageInspector.outputs.bounds')}
                        </span>
                        {output.target.bounds ? (
                          <Button
                            type="button"
                            size="xs"
                            variant="ghost"
                            disabled={disabled}
                            onClick={() => {
                              if (output.target.kind !== 'viewport') return;
                              const { bounds: _old, ...rest } = output.target;
                              updateOutput(index, { ...output, target: rest });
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
                            onClick={() => {
                              if (output.target.kind !== 'viewport') return;
                              updateOutput(index, {
                                ...output,
                                target: {
                                  ...output.target,
                                  bounds: { x: 0, y: 0, width: 1, height: 1 },
                                },
                              });
                            }}
                          >
                            {t('stageInspector.outputs.addBounds')}
                          </Button>
                        )}
                      </div>
                      {output.target.bounds ? (
                        <div className="grid grid-cols-2 gap-1">
                          <ScrubNumberField
                            label="X"
                            ariaLabel={t('stageInspector.outputs.boundsX', { index: index + 1 })}
                            value={output.target.bounds.x}
                            step={0.05}
                            disabled={disabled}
                            onCommit={(x) => {
                              if (output.target.kind !== 'viewport' || !output.target.bounds)
                                return;
                              updateOutput(index, {
                                ...output,
                                target: {
                                  ...output.target,
                                  bounds: { ...output.target.bounds, x },
                                },
                              });
                            }}
                          />
                          <ScrubNumberField
                            label="Y"
                            ariaLabel={t('stageInspector.outputs.boundsY', { index: index + 1 })}
                            value={output.target.bounds.y}
                            step={0.05}
                            disabled={disabled}
                            onCommit={(y) => {
                              if (output.target.kind !== 'viewport' || !output.target.bounds)
                                return;
                              updateOutput(index, {
                                ...output,
                                target: {
                                  ...output.target,
                                  bounds: { ...output.target.bounds, y },
                                },
                              });
                            }}
                          />
                          <ScrubNumberField
                            label="W"
                            ariaLabel={t('stageInspector.outputs.boundsWidth', {
                              index: index + 1,
                            })}
                            value={output.target.bounds.width}
                            min={0.001}
                            step={0.05}
                            disabled={disabled}
                            onCommit={(width) => {
                              if (output.target.kind !== 'viewport' || !output.target.bounds)
                                return;
                              updateOutput(index, {
                                ...output,
                                target: {
                                  ...output.target,
                                  bounds: { ...output.target.bounds, width },
                                },
                              });
                            }}
                          />
                          <ScrubNumberField
                            label="H"
                            ariaLabel={t('stageInspector.outputs.boundsHeight', {
                              index: index + 1,
                            })}
                            value={output.target.bounds.height}
                            min={0.001}
                            step={0.05}
                            disabled={disabled}
                            onCommit={(height) => {
                              if (output.target.kind !== 'viewport' || !output.target.bounds)
                                return;
                              updateOutput(index, {
                                ...output,
                                target: {
                                  ...output.target,
                                  bounds: { ...output.target.bounds, height },
                                },
                              });
                            }}
                          />
                        </div>
                      ) : null}
                    </div>
                  </div>
                )}
              </div>
            );
          })}
        </div>
      )}

      <Button
        type="button"
        size="xs"
        variant="outline"
        className="w-full justify-center gap-1"
        disabled={disabled || cameraPaths.length === 0}
        onClick={addOutput}
      >
        <Plus className="size-3" aria-hidden="true" />
        {t('stageInspector.outputs.addOutput')}
      </Button>
    </InspectorSection>
  );
}
