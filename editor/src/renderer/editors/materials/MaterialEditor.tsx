import { useMemo, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import {
  DropdownMenu,
  DropdownMenuContent,
  DropdownMenuItem,
  DropdownMenuTrigger,
} from '@/components/ui/dropdown-menu';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { useBufferedRecordData } from '@/commands/buffered-record-data';
import { AuthoredMemberNumber } from '@/commands/authored-record-fields';
import { MaterialPreview } from '@/material-preview/MaterialPreview';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import { useMaterialPreviewResource } from '@/material-preview/material-preview-provider';
import {
  ParameterLutEditor,
  type ParameterLutEditorProps,
} from '@/components/materials/ParameterLutEditor';
import { useProjectSourceStore } from '@/project/project-source-store';
import { useProjectStore } from '@/project/project-store';
import { seedShaderSourceTabMaterial } from '@/shaders/shader-source-tab-state';
import { parseAssetData } from '../../../shared/project-schema/authoring-assets';
import {
  defaultMaterialData,
  materialCanInheritFrom,
  isGpuStateMaterialRole,
  isSceneMaterialRole,
  materialDataWithBase,
  materialTextureAddressValues,
  materialTextureFilterValues,
  materialTextureInterpretationPolicy,
  parseMaterialData,
  resolvedMaterialUsesCustomShader,
  resolveMaterialData,
  type MaterialData,
  type MaterialParameterOverride,
  type MaterialProvenance,
  type MaterialTextureData,
  presetSupportsParameterLut,
} from '../../../shared/project-schema/authoring-materials';
import {
  materialPresetIdValues,
  materialPresets,
  type MaterialPresetId,
} from '../../../shared/project-schema/authoring-material-presets';
import { type AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { isAuthoringProjectView } from '../../../shared/project-schema/authoring-project-view';
import { materialContractRegistry } from '../../../shared/project-schema/material-contract-registry.generated';
import {
  defaultMaterialLutValue,
  isMaterialLutType,
  materialLutTypeValues,
  isUniformValueCompatible,
  shaderSamplerBindingValues,
  shaderUniformValueSchema,
  type ShaderUniformType,
  type ShaderUniformValue,
} from '../../../shared/project-schema/authoring-shaders';
import type { MaterialDerivedInterface } from '../../../shared/project-schema/shader-material-project';
import {
  buildEngineShaderSourceTab,
  buildProjectSourceTab,
  type WorkbenchEditorProps,
} from '@/workbench/editor-registry';
import { useWorkbenchStore } from '@/workbench/workbench-store';

const MATERIAL_FIELDS = [
  'base',
  'displayName',
  'shader',
  'parameters',
  'textures',
  'preview',
  'alphaMode',
  'alphaCutoff',
  'doubleSided',
  'shaderOutput',
] as const;

// MToon uses one native packed uniform for these four coupled properties.
// Keep the edits atomic instead of exposing independent invalid combinations.
function MToonPipelineFields({
  value,
  onChange,
}: {
  value: number[];
  onChange: (value: [number, number, number, number]) => void;
}) {
  const { t } = useTranslation('workspace');
  const [zWrite = 0, offset = 0, outline = 0, width = 0] = value;
  const min = zWrite ? 0 : -9;
  const max = zWrite ? 9 : 0;
  return (
    <div className="space-y-1 text-xs">
      <label className="flex items-center gap-2">
        <input
          type="checkbox"
          checked={zWrite !== 0}
          onChange={(event) => {
            const enabled = event.currentTarget.checked;
            onChange([
              enabled ? 1 : 0,
              enabled ? Math.max(0, offset) : Math.min(0, offset),
              outline,
              width,
            ]);
          }}
        />
        {t('materialEditor.mtoonZWrite')}
      </label>
      <label className="block">
        {t('materialEditor.mtoonQueueOffset')}
        <Input
          type="number"
          min={min}
          max={max}
          step={1}
          value={offset}
          onChange={(event) => {
            const n = event.currentTarget.valueAsNumber;
            if (Number.isInteger(n) && n >= min && n <= max) onChange([zWrite, n, outline, width]);
          }}
        />
      </label>
      <label className="block">
        {t('materialEditor.mtoonOutlineMode')}
        <select
          className="block w-full rounded border bg-background px-2 py-1"
          value={outline}
          onChange={(event) => onChange([zWrite, offset, Number(event.currentTarget.value), width])}
        >
          <option value={0}>{t('materialEditor.mtoonOutlineNone')}</option>
          <option value={1}>worldCoordinates</option>
          <option value={2}>screenCoordinates</option>
        </select>
      </label>
      <label className="block">
        {t('materialEditor.mtoonOutlineWidth')}
        <Input
          type="number"
          min={0}
          step="any"
          value={width}
          onChange={(event) => {
            const n = event.currentTarget.valueAsNumber;
            if (Number.isFinite(n) && n >= 0) onChange([zWrite, offset, outline, n]);
          }}
        />
      </label>
    </div>
  );
}

function parseParameterValue(type: ShaderUniformType, text: string): ShaderUniformValue {
  const raw =
    type === 'float'
      ? Number.parseFloat(text || '0')
      : type === 'int'
        ? Number.parseInt(text || '0', 10)
        : type === 'bool'
          ? text === 'true'
          : text.split(',').map((item) => Number.parseFloat(item.trim() || '0'));
  const parsed = shaderUniformValueSchema.safeParse(raw);
  return parsed.success ? parsed.data : 0;
}

function valueToText(value: unknown): string {
  if (Array.isArray(value)) return value.join(', ');
  if (typeof value === 'object' && value !== null) return JSON.stringify(value);
  return typeof value === 'string' || typeof value === 'number' || typeof value === 'boolean'
    ? String(value)
    : '';
}

function provenanceLabel(
  project: AuthoringProject,
  materialId: string,
  provenance: MaterialProvenance | undefined,
  t: (key: string, options?: Record<string, unknown>) => string,
) {
  if (!provenance) return t('materialEditor.provenance.unknown');
  if (provenance.kind === 'preset')
    return t('materialEditor.provenance.preset', {
      label: materialPresets[provenance.id].label,
    });
  if (provenance.id === materialId) return t('materialEditor.provenance.current');
  return t('materialEditor.provenance.base', {
    label: project.materials[provenance.id]?.label ?? provenance.id,
  });
}

function projectShaderPath(sourceIdentity: string | undefined): string | null {
  if (!sourceIdentity) return null;
  if (sourceIdentity.startsWith('project:/')) return sourceIdentity.slice('project:/'.length);
  return sourceIdentity.startsWith('shaders/') ? sourceIdentity : null;
}

function MaterialShaderSourceRow({
  stage,
  materialId,
  project,
  data,
  effectivePath,
  provenance,
  onSetPath,
  onReset,
}: {
  stage: 'vertex' | 'fragment' | 'varying';
  materialId: string;
  project: AuthoringProject;
  data: MaterialData;
  effectivePath: string | undefined;
  provenance: MaterialProvenance | undefined;
  onSetPath: (path: string) => void;
  onReset: () => void;
}) {
  const { t } = useTranslation('workspace');
  const files = useProjectSourceStore((state) => state.files);
  const mutate = useProjectSourceStore((state) => state.mutate);
  const openTab = useWorkbenchStore((state) => state.openTab);
  const local = data.shader?.[stage];
  const sourcePath = projectShaderPath(effectivePath);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const usageCount = effectivePath
    ? Object.keys(project.materials).filter((candidateId) => {
        const candidate = resolveMaterialData(project, candidateId).data;
        if (!candidate) return false;
        const candidatePath =
          stage === 'vertex'
            ? candidate.vertexSource
            : stage === 'fragment'
              ? candidate.fragmentSource
              : candidate.varyingDefinition;
        return candidatePath === effectivePath;
      }).length
    : 0;

  function openEffectiveSource() {
    if (!effectivePath) return;
    if (effectivePath.startsWith('engine:/')) {
      openTab(buildEngineShaderSourceTab(effectivePath, materialId));
      return;
    }
    const path = projectShaderPath(effectivePath);
    const source = path ? files.find((candidate) => candidate.id === path) : null;
    if (source) {
      const sourceTab = buildProjectSourceTab(source);
      openTab(sourceTab);
      seedShaderSourceTabMaterial(sourceTab.id, materialId);
    }
  }

  async function makeSpecificCopy() {
    setBusy(true);
    setError(null);
    try {
      const result = await mutate({
        kind: 'material-shader-copy',
        materialId,
        stage,
        sourceIdentity: effectivePath!,
      });
      if (!result.success || !result.createdSourceIds?.[0]) {
        setError(result.error ?? t('materialEditor.customizeFailed'));
        return;
      }
      const created = useProjectSourceStore
        .getState()
        .files.find((candidate) => candidate.id === result.createdSourceIds?.[0]);
      if (created) {
        const sourceTab = buildProjectSourceTab(created);
        openTab(sourceTab);
        seedShaderSourceTabMaterial(sourceTab.id, materialId);
      }
    } finally {
      setBusy(false);
    }
  }

  const shared = sourcePath !== null && usageCount > 1;
  const inherited = provenance?.kind === 'material' && provenance.id !== materialId;
  const canCopy = Boolean(
    effectivePath && (effectivePath.startsWith('engine:/') || shared || inherited),
  );

  return (
    <div className="space-y-1 rounded border p-1.5">
      <div className="grid items-center gap-1.5 @3xl:grid-cols-[90px_minmax(160px,1fr)_auto]">
        <div className="self-center">
          <Label className="capitalize">{stage}</Label>
          <div className="mt-1 text-[10px] text-muted-foreground">
            {provenanceLabel(project, materialId, provenance, t)}
          </div>
        </div>
        <Input
          value={local?.path ?? ''}
          placeholder={effectivePath ?? ''}
          onChange={(event) => onSetPath(event.currentTarget.value.trim())}
        />
        <div className="flex flex-wrap justify-end gap-1">
          <Button
            size="sm"
            variant="outline"
            className="h-6 px-2 text-xs"
            disabled={!effectivePath}
            onClick={openEffectiveSource}
          >
            {t('materialEditor.openSource')}
          </Button>
          {sourcePath ? (
            <Badge variant="outline" className="h-6 px-2 text-[10px]">
              {t('materialEditor.sourceUsage', { count: usageCount })}
            </Badge>
          ) : null}
          {canCopy ? (
            <Button
              size="sm"
              variant="outline"
              className="h-6 px-2 text-xs"
              disabled={busy}
              onClick={() => void makeSpecificCopy()}
            >
              {effectivePath?.startsWith('engine:/')
                ? t('materialEditor.customizeShader')
                : t('materialEditor.makeMaterialSpecific')}
            </Button>
          ) : null}
          <Button
            size="sm"
            variant="outline"
            className="h-6 px-2 text-xs"
            disabled={!local}
            onClick={onReset}
          >
            {t('materialEditor.reset')}
          </Button>
        </div>
      </div>
      {error ? <div className="text-xs text-destructive">{error}</div> : null}
    </div>
  );
}

export function MaterialEditor({ tab }: WorkbenchEditorProps) {
  const { t } = useTranslation('workspace');
  const projectDocument = useProjectStore((state) => state.document);
  const materialId = tab.resource?.entityId;
  const project = isAuthoringProjectView(projectDocument) ? projectDocument : null;
  const record = materialId && project ? project.materials[materialId] : null;
  const parsedData = parseMaterialData(record?.data);
  const {
    data,
    commit: bufferCommit,
    errors: fieldErrors,
  } = useBufferedRecordData({
    collection: 'materials',
    id: materialId ?? '',
    tabId: tab.id,
    data: parsedData ?? defaultMaterialData(record?.label ?? materialId ?? 'Material'),
    fields: MATERIAL_FIELDS,
  });
  const resolved = useMemo(
    () =>
      project && materialId
        ? resolveMaterialData(project, materialId)
        : { data: null, diagnostics: [] },
    [project, materialId],
  );
  const effective = resolved.data;
  const previewShape =
    (data.preview?.geometry ?? effective?.preview.geometry) === 'plane' ? 'plane' : 'cube';
  const imageAssets = project
    ? Object.entries(project.assets)
        .filter(([, asset]) => parseAssetData(asset.data)?.kind === 'image')
        .map(([id, asset]) => ({ id, label: asset.label }))
    : [];
  const previewResource = useMaterialPreviewResource(materialId ?? null);
  const [lutName, setLutName] = useState('');

  if (!materialId || !record || !project)
    return <div className="p-4 text-sm text-muted-foreground">{t('materialEditor.missing')}</div>;

  function commit(next: MaterialData, label = t('materialEditor.commands.update')) {
    bufferCommit(next, label);
  }

  function setPreviewShape(geometry: 'cube' | 'plane') {
    commit({ ...data, preview: { ...data.preview, geometry } });
  }

  function setParameter(name: string, patch: MaterialParameterOverride) {
    commit(
      { ...data, parameters: { ...data.parameters, [name]: patch } },
      t('materialEditor.commands.setParameter'),
    );
  }

  function clearParameter(name: string) {
    const parameters = { ...data.parameters };
    delete parameters[name];
    commit({ ...data, parameters }, t('materialEditor.commands.resetParameter'));
  }

  function rebindParameter(from: string, to: string) {
    const source = data.parameters[from];
    if (!source || from === to) return;
    const parameters = { ...data.parameters };
    delete parameters[from];
    parameters[to] = { ...parameters[to], ...source };
    commit({ ...data, parameters }, t('materialEditor.commands.rebindParameter'));
  }

  function setTexture(name: string, patch: MaterialTextureData) {
    commit(
      { ...data, textures: { ...data.textures, [name]: patch } },
      t('materialEditor.commands.setTexture'),
    );
  }

  function clearTexture(name: string) {
    const textures = { ...data.textures };
    delete textures[name];
    commit({ ...data, textures }, t('materialEditor.commands.resetTexture'));
  }

  function rebindTexture(from: string, to: string) {
    const source = data.textures[from];
    if (!source || from === to) return;
    const textures = { ...data.textures };
    delete textures[from];
    textures[to] = { ...textures[to], ...source };
    commit({ ...data, textures }, t('materialEditor.commands.rebindTexture'));
  }

  const baseValue =
    data.base.kind === 'preset'
      ? `preset:${data.base.preset}`
      : `material:${data.base.material.$ref.id}`;
  const customSource = effective ? resolvedMaterialUsesCustomShader(effective) : false;
  const currentDerivedInterface = previewResource?.derivedInterface ?? null;
  const roleContract = effective
    ? materialContractRegistry.roles.find((role) => role.id === effective.role)
    : undefined;
  const presetParameterDeclarations = effective
    ? Object.fromEntries(
        [
          ...new Set([
            ...Object.keys(effective.preset.uniforms),
            ...Object.keys(effective.preset.standardUniforms),
          ]),
        ].flatMap((name) => {
          const parameter = effective.parameters[name];
          if (!parameter?.type) return [];
          return [
            [
              name,
              {
                ...effective.preset.uniforms[name],
                type: parameter.type,
                binding: parameter.binding ?? undefined,
              },
            ],
          ];
        }),
      )
    : {};
  const presetTextureDeclarations = effective
    ? Object.fromEntries(
        Object.entries(effective.preset.samplerCapabilities).flatMap(([name, state]) => {
          if (state === 'disabled') return [];
          const sampler = roleContract?.reservedInterface.samplers.find(
            (candidate) => candidate.name === name,
          );
          if (!sampler) return [];
          const binding = shaderSamplerBindingValues.includes(
            sampler.semantic as (typeof shaderSamplerBindingValues)[number],
          )
            ? (sampler.semantic as (typeof shaderSamplerBindingValues)[number])
            : null;
          return [[name, { type: 'texture2d' as const, stage: sampler.stage, binding }]];
        }),
      )
    : {};
  const rendererOwnedSamplerNames = new Set(
    roleContract?.reservedInterface.samplers
      .filter((sampler) => sampler.sourceOwnership === 'renderer')
      .map((sampler) => sampler.name) ?? [],
  );
  // A shader that samples a Curve or Gradient compiles only once the Material declares it, so
  // declared LUT parameters stay editable before the first successful compile.
  const declaredLutParameters: MaterialDerivedInterface['uniforms'] = Object.fromEntries(
    Object.entries(effective?.parameters ?? {}).flatMap(([name, parameter]) =>
      isMaterialLutType(parameter.type) ? [[name, { type: parameter.type }]] : [],
    ),
  );
  const parameterDeclarations =
    currentDerivedInterface?.uniforms ??
    (customSource ? declaredLutParameters : presetParameterDeclarations);
  const textureDeclarations = Object.fromEntries(
    Object.entries(
      currentDerivedInterface?.samplers ?? (customSource ? {} : presetTextureDeclarations),
    ).filter(([name]) => !rendererOwnedSamplerNames.has(name)),
  );

  return (
    <div className="flex h-full min-h-0 flex-col overflow-auto bg-background p-3">
      <div className="flex items-start gap-3" data-workbench-anchor="material.summary">
        <div className="min-w-0 flex-1">
          <div className="flex items-center gap-2">
            <h2 className="truncate text-base font-semibold">{record.label}</h2>
            <Badge variant="outline">{materialId}</Badge>
            {effective ? <Badge variant="secondary">{effective.role}</Badge> : null}
          </div>
          <p className="mt-0.5 text-[11px] text-muted-foreground">{t('materialEditor.summary')}</p>
        </div>
      </div>

      {!parsedData ? (
        <div className="mt-3 rounded border border-destructive/40 bg-destructive/10 p-2 text-xs text-destructive">
          {t('materialEditor.invalidData')}
        </div>
      ) : null}
      {fieldErrors}
      <div className="mt-3 grid gap-3 @7xl:grid-cols-[1fr_320px]">
        <div className="space-y-3">
          <section
            className="grid gap-2 rounded border p-2.5 @3xl:grid-cols-2"
            data-workbench-anchor="material.settings"
          >
            <div className="space-y-1">
              <Label>{t('materialEditor.base')}</Label>
              <Select
                items={[
                  ...materialPresetIdValues.map((presetId) => ({
                    value: `preset:${presetId}`,
                    label: `${materialPresets[presetId].label} (${t('materialEditor.presetSuffix')})`,
                  })),
                  ...Object.entries(project.materials)
                    .filter(([id]) => materialCanInheritFrom(project, materialId, id))
                    .map(([id, materialRecord]) => ({
                      value: `material:${id}`,
                      label: `${materialRecord.label} (${id})`,
                    })),
                ]}
                value={baseValue}
                onValueChange={(value) => {
                  const raw = String(value);
                  if (raw.startsWith('preset:')) {
                    commit(
                      materialDataWithBase(data, {
                        kind: 'preset',
                        preset: raw.slice(7) as MaterialPresetId,
                      }),
                      t('materialEditor.commands.setPreset'),
                    );
                  } else {
                    commit(
                      materialDataWithBase(data, {
                        kind: 'material',
                        material: { $ref: { collection: 'materials', id: raw.slice(9) } },
                      }),
                      t('materialEditor.commands.setBase'),
                    );
                  }
                }}
              >
                <SelectTrigger size="sm" className="w-full min-w-0">
                  <SelectValue />
                </SelectTrigger>
                <SelectContent align="start">
                  {materialPresetIdValues.map((presetId) => (
                    <SelectItem key={presetId} value={`preset:${presetId}`}>
                      {materialPresets[presetId].label} ({t('materialEditor.presetSuffix')})
                    </SelectItem>
                  ))}
                  {Object.entries(project.materials)
                    .filter(([id]) => materialCanInheritFrom(project, materialId, id))
                    .map(([id, materialRecord]) => (
                      <SelectItem key={id} value={`material:${id}`}>
                        {materialRecord.label} ({id})
                      </SelectItem>
                    ))}
                </SelectContent>
              </Select>
            </div>
            <div className="space-y-1">
              <Label>{t('materialEditor.effectiveContract')}</Label>
              <div className="flex h-6 items-center gap-2 rounded border px-2 text-xs">
                <span>{effective?.preset.label ?? t('materialEditor.invalidContract')}</span>
                {effective ? <Badge variant="outline">{effective.role}</Badge> : null}
              </div>
            </div>
          </section>

          {effective?.role === 'engine-3d' && (
            <section className="grid gap-2 rounded border p-2.5 @3xl:grid-cols-2">
              <label className="space-y-1">
                {t('lighting.alphaMode')}
                <select
                  className="block w-full rounded border bg-background"
                  value={data.alphaMode ?? ''}
                  onChange={(event) =>
                    commit({
                      ...data,
                      alphaMode: (event.currentTarget.value ||
                        undefined) as MaterialData['alphaMode'],
                    })
                  }
                >
                  <option value="">
                    {t('lighting.inherit')} ({effective.alphaMode})
                  </option>
                  {(['opaque', 'mask', 'blend'] as const).map((mode) => (
                    <option key={mode} value={mode}>
                      {t(`lighting.${mode}`)}
                    </option>
                  ))}
                </select>
              </label>
              <label className="space-y-1">
                {t('lighting.alphaCutoff')}
                <Input
                  key={data.alphaCutoff ?? 'inherited'}
                  type="number"
                  min={0}
                  max={1}
                  step={0.01}
                  defaultValue={data.alphaCutoff ?? ''}
                  placeholder={String(effective.alphaCutoff ?? 0.5)}
                  onBlur={(event) => {
                    const value = event.currentTarget.valueAsNumber;
                    if (!event.currentTarget.value) commit({ ...data, alphaCutoff: undefined });
                    else if (Number.isFinite(value) && value >= 0 && value <= 1)
                      commit({ ...data, alphaCutoff: value });
                    else
                      event.currentTarget.value =
                        data.alphaCutoff === undefined ? '' : String(data.alphaCutoff);
                  }}
                />
              </label>
              <label className="space-y-1">
                {t('lighting.doubleSided')}
                <select
                  className="block w-full rounded border bg-background"
                  value={data.doubleSided === undefined ? '' : String(data.doubleSided)}
                  onChange={(event) =>
                    commit({
                      ...data,
                      doubleSided: event.currentTarget.value
                        ? event.currentTarget.value === 'true'
                        : undefined,
                    })
                  }
                >
                  <option value="">
                    {t('lighting.inherit')} (
                    {t(effective.doubleSided ? 'lighting.yes' : 'lighting.no')})
                  </option>
                  <option value="true">{t('lighting.yes')}</option>
                  <option value="false">{t('lighting.no')}</option>
                </select>
              </label>
            </section>
          )}

          <section
            className="space-y-2 rounded border p-2.5"
            data-workbench-anchor="material.shader"
          >
            <h3 className="text-sm font-medium">{t('materialEditor.shaderSources')}</h3>
            <p className="text-[11px] text-muted-foreground">
              {t('materialEditor.shaderSourcesHelp')}
            </p>
            {effective && isSceneMaterialRole(effective.role) && (
              <label className="block space-y-1 text-xs">
                <span>{t('materialEditor.shaderOutput')}</span>
                <select
                  aria-label={t('materialEditor.shaderOutput')}
                  className="block w-full rounded border bg-background px-2 py-1"
                  value={data.shaderOutput ?? ''}
                  onChange={(event) =>
                    commit(
                      {
                        ...data,
                        shaderOutput: (event.currentTarget.value ||
                          undefined) as MaterialData['shaderOutput'],
                      },
                      t('materialEditor.commands.setShaderOutput'),
                    )
                  }
                >
                  <option value="">
                    {t('lighting.inherit')} (
                    {t(`materialEditor.shaderOutputs.${effective.shaderOutput}`)})
                  </option>
                  <option value="sdr">{t('materialEditor.shaderOutputs.sdr')}</option>
                  <option value="sdr-and-linear-hdr">
                    {t('materialEditor.shaderOutputs.sdr-and-linear-hdr')}
                  </option>
                </select>
                <p className="text-[11px] text-muted-foreground">
                  {t('materialEditor.shaderOutputHelp')}
                </p>
              </label>
            )}
            {(['vertex', 'fragment', 'varying'] as const).map((stage) => {
              const effectivePath =
                stage === 'vertex'
                  ? effective?.vertexSource
                  : stage === 'fragment'
                    ? effective?.fragmentSource
                    : effective?.varyingDefinition;
              return (
                <MaterialShaderSourceRow
                  key={stage}
                  stage={stage}
                  materialId={materialId}
                  project={project}
                  data={data}
                  effectivePath={effectivePath}
                  provenance={effective?.provenance[`shader.${stage}`]}
                  onSetPath={(path) => {
                    const shader = { ...data.shader };
                    if (path)
                      shader[stage] = path.startsWith('engine:/')
                        ? { kind: 'engine', path }
                        : { kind: 'project', path };
                    else delete shader[stage];
                    commit(
                      {
                        ...data,
                        shader: Object.keys(shader).length > 0 ? shader : undefined,
                      },
                      t('materialEditor.commands.setShaderSource'),
                    );
                  }}
                  onReset={() => {
                    const shader = { ...data.shader };
                    delete shader[stage];
                    commit(
                      { ...data, shader: Object.keys(shader).length > 0 ? shader : undefined },
                      t('materialEditor.commands.resetShaderSource'),
                    );
                  }}
                />
              );
            })}
          </section>

          {roleContract ? (
            <section
              className="space-y-2 rounded border p-2.5"
              data-workbench-anchor="material.renderer-inputs"
            >
              <h3 className="text-sm font-medium">{t('materialEditor.rendererInputs')}</h3>
              <p className="text-[11px] text-muted-foreground">
                {t('materialEditor.rendererInputsHelp')}
              </p>
              {[...roleContract.reservedInterface.attributes].map((slot) => (
                <div
                  key={`attribute:${slot.name}`}
                  className="grid items-center gap-2 rounded border p-1.5 text-xs @3xl:grid-cols-[150px_120px_minmax(160px,1fr)]"
                >
                  <span className="font-mono">{slot.name}</span>
                  <Badge variant="outline">{t('materialEditor.attribute')}</Badge>
                  <span className="text-muted-foreground">
                    {slot.physicalType} · {slot.semantic}
                  </span>
                </div>
              ))}
              {[
                ...roleContract.reservedInterface.predefinedUniforms.map((slot) => ({
                  ...slot,
                  kind: t('materialEditor.predefinedUniform'),
                })),
                ...roleContract.reservedInterface.rendererUniforms.map((slot) => ({
                  ...slot,
                  kind: t('materialEditor.rendererUniform'),
                })),
              ].map((slot) => (
                <div
                  key={`uniform:${slot.name}`}
                  className="grid items-center gap-2 rounded border p-1.5 text-xs @3xl:grid-cols-[150px_120px_minmax(160px,1fr)]"
                >
                  <span className="font-mono">{slot.name}</span>
                  <Badge variant="outline">{slot.kind}</Badge>
                  <span className="text-muted-foreground">
                    {slot.physicalType} · {slot.semantic}
                  </span>
                </div>
              ))}
              {roleContract.reservedInterface.samplers.map((slot) => {
                const local = data.textures[slot.name];
                const current = effective?.textures[slot.name];
                const canEditAddress = slot.addressPolicy.length > 1;
                const canEditFilter = slot.filterPolicy.length > 1;
                return (
                  <div
                    key={`sampler:${slot.name}`}
                    className="grid items-center gap-2 rounded border p-1.5 text-xs @3xl:grid-cols-[150px_minmax(150px,1fr)_110px_110px_auto]"
                  >
                    <div>
                      <div className="font-mono">{slot.name}</div>
                      <div className="text-[10px] text-muted-foreground">
                        {slot.physicalType} ·{' '}
                        {t('materialEditor.samplerStage', { stage: slot.stage })}
                      </div>
                    </div>
                    <div className="text-muted-foreground">
                      {slot.semantic} · {t('materialEditor.runtimeSupplied')}
                    </div>
                    <Select
                      items={slot.addressPolicy.map((address) => ({
                        value: address,
                        label: address,
                      }))}
                      value={local?.address ?? current?.address ?? slot.addressPolicy[0] ?? 'clamp'}
                      disabled={!canEditAddress}
                      onValueChange={(address) =>
                        setTexture(slot.name, {
                          ...local,
                          address: address as MaterialTextureData['address'],
                        })
                      }
                    >
                      <SelectTrigger size="sm" className="w-full min-w-0">
                        <SelectValue />
                      </SelectTrigger>
                      <SelectContent align="start">
                        {slot.addressPolicy.map((address) => (
                          <SelectItem key={address} value={address}>
                            {address}
                          </SelectItem>
                        ))}
                      </SelectContent>
                    </Select>
                    <Select
                      items={slot.filterPolicy.map((filter) => ({ value: filter, label: filter }))}
                      value={local?.filter ?? current?.filter ?? slot.filterPolicy[0] ?? 'linear'}
                      disabled={!canEditFilter}
                      onValueChange={(filter) =>
                        setTexture(slot.name, {
                          ...local,
                          filter: filter as MaterialTextureData['filter'],
                        })
                      }
                    >
                      <SelectTrigger size="sm" className="w-full min-w-0">
                        <SelectValue />
                      </SelectTrigger>
                      <SelectContent align="start">
                        {slot.filterPolicy.map((filter) => (
                          <SelectItem key={filter} value={filter}>
                            {filter}
                          </SelectItem>
                        ))}
                      </SelectContent>
                    </Select>
                    <Button
                      size="sm"
                      variant="outline"
                      className="h-6 px-2 text-xs"
                      disabled={!local}
                      onClick={() => clearTexture(slot.name)}
                    >
                      {t('materialEditor.reset')}
                    </Button>
                  </div>
                );
              })}
            </section>
          ) : null}

          <section
            className="space-y-2 rounded border p-2.5"
            data-workbench-anchor="material.parameters"
          >
            <h3 className="text-sm font-medium">{t('materialEditor.parameters')}</h3>
            {Object.entries(parameterDeclarations)
              .filter(([name, declaration]) => {
                const value = data.parameters[name]?.value;
                const binding = data.parameters[name]?.binding;
                return (
                  (value === undefined ||
                    (declaration.binding == null &&
                      isUniformValueCompatible(declaration.type, value))) &&
                  (binding === undefined || binding === declaration.binding)
                );
              })
              .map(([name, declaration]) => {
                const local = data.parameters[name];
                const current = effective?.parameters[name];
                const currentValue =
                  current?.value !== undefined &&
                  isUniformValueCompatible(declaration.type, current.value)
                    ? current.value
                    : undefined;
                const rendererBound = declaration.binding != null;
                const declarationLabel =
                  'label' in declaration ? declaration.label : declaration.editor?.label;
                const range = declaration.range ?? current?.editor?.range;
                const provenance = effective?.provenance[`parameters.${name}`];
                return (
                  <div
                    key={name}
                    className="grid items-center gap-1.5 rounded border p-1.5 @3xl:grid-cols-[150px_140px_minmax(140px,1fr)_auto]"
                  >
                    <div>
                      <div className="text-xs font-medium">{declarationLabel ?? name}</div>
                      <div className="font-mono text-[10px] leading-tight text-muted-foreground">
                        {name} · {declaration.type}
                      </div>
                      {current?.editor?.control ? (
                        <div className="text-[10px] text-muted-foreground">
                          {current.editor.control}
                        </div>
                      ) : null}
                    </div>
                    <div className="flex flex-col items-start justify-center gap-1">
                      <Badge variant={local ? 'default' : 'outline'}>
                        {provenanceLabel(project, materialId, provenance, t)}
                      </Badge>
                      {declaration.binding ? (
                        <span className="text-[10px] text-muted-foreground">
                          {declaration.binding}
                        </span>
                      ) : null}
                    </div>
                    {rendererBound ? (
                      <div className="self-center text-xs text-muted-foreground">
                        {t('materialEditor.runtimeSupplied')}
                      </div>
                    ) : effective?.preset.id === 'engine-3d-mtoon' &&
                      name === 'u_mtoonPipeline' &&
                      declaration.type === 'vec4' ? (
                      <MToonPipelineFields
                        value={(local?.value ?? currentValue ?? [0, 0, 0, 0]) as number[]}
                        onChange={(value) => setParameter(name, { ...local, value })}
                      />
                    ) : isMaterialLutType(declaration.type) ? (
                      <ParameterLutEditor
                        {...({
                          type: declaration.type,
                          stops:
                            local?.value ??
                            currentValue ??
                            declaration.default ??
                            defaultMaterialLutValue(declaration.type),
                          label: declarationLabel ?? name,
                          onChange: (value: ShaderUniformValue) =>
                            setParameter(name, { ...local, value }),
                        } as ParameterLutEditorProps)}
                      />
                    ) : declaration.type === 'bool' ? (
                      <Select
                        items={[
                          { value: 'false', label: 'false' },
                          { value: 'true', label: 'true' },
                        ]}
                        value={(local?.value ?? currentValue) === true ? 'true' : 'false'}
                        onValueChange={(value) =>
                          setParameter(name, { ...local, value: value === 'true' })
                        }
                      >
                        <SelectTrigger size="sm" className="w-full min-w-0">
                          <SelectValue />
                        </SelectTrigger>
                        <SelectContent align="start">
                          <SelectItem value="false">false</SelectItem>
                          <SelectItem value="true">true</SelectItem>
                        </SelectContent>
                      </Select>
                    ) : declaration.type === 'float' || declaration.type === 'int' ? (
                      <AuthoredMemberNumber
                        collection="materials"
                        recordId={materialId}
                        memberId={name}
                        family="parameters"
                        field="value"
                        label={declarationLabel ?? name}
                        mode={declaration.type === 'int' ? 'integer' : 'decimal'}
                        min={range?.[0]}
                        value={
                          typeof (local?.value ?? currentValue) === 'number'
                            ? ((local?.value ?? currentValue) as number)
                            : 0
                        }
                        onChange={(value) => setParameter(name, { ...local, value })}
                      />
                    ) : (
                      <Input
                        value={valueToText(local?.value ?? currentValue)}
                        min={range?.[0]}
                        max={range?.[1]}
                        onChange={(event) =>
                          setParameter(name, {
                            ...local,
                            value: parseParameterValue(declaration.type, event.currentTarget.value),
                          })
                        }
                      />
                    )}
                    <Button
                      size="sm"
                      variant="outline"
                      className="h-6 px-2 text-xs"
                      disabled={!local}
                      onClick={() => clearParameter(name)}
                    >
                      {t('materialEditor.reset')}
                    </Button>
                  </div>
                );
              })}
            {Object.keys(data.parameters)
              .filter((name) => {
                const declaration = parameterDeclarations[name];
                const value = data.parameters[name]?.value;
                const binding = data.parameters[name]?.binding;
                return (
                  !declaration ||
                  (value !== undefined &&
                    (declaration.binding != null ||
                      !isUniformValueCompatible(declaration.type, value))) ||
                  (binding !== undefined && binding !== declaration?.binding)
                );
              })
              .map((name) => (
                <div
                  key={name}
                  className="grid items-center gap-1.5 rounded border border-dashed p-1.5 text-xs @3xl:grid-cols-[1fr_160px_auto]"
                >
                  <span className="self-center">
                    {t('materialEditor.orphanedParameter', { name })}
                  </span>
                  <DropdownMenu>
                    <DropdownMenuTrigger className="inline-flex h-6 w-full min-w-0 items-center rounded-md border border-input bg-input/20 px-2 text-xs hover:bg-accent hover:text-accent-foreground">
                      {t('materialEditor.rebind')}
                    </DropdownMenuTrigger>
                    <DropdownMenuContent align="start">
                      {Object.entries(parameterDeclarations)
                        .filter(([, declaration]) => {
                          const source = data.parameters[name];
                          return (
                            (source?.value === undefined ||
                              (declaration.binding == null &&
                                isUniformValueCompatible(declaration.type, source.value))) &&
                            (source?.binding === undefined ||
                              source.binding === declaration.binding)
                          );
                        })
                        .map(([candidate]) => (
                          <DropdownMenuItem
                            key={candidate}
                            onClick={() => rebindParameter(name, candidate)}
                          >
                            {candidate}
                          </DropdownMenuItem>
                        ))}
                    </DropdownMenuContent>
                  </DropdownMenu>
                  <Button
                    size="sm"
                    variant="outline"
                    className="h-6 px-2 text-xs"
                    onClick={() => clearParameter(name)}
                  >
                    {t('materialEditor.remove')}
                  </Button>
                </div>
              ))}
            {customSource && effective && presetSupportsParameterLut(effective.preset.id) ? (
              <div className="flex flex-wrap items-center gap-1.5">
                <Input
                  className="h-6 w-40"
                  aria-label={t('materialEditor.lutParameterName')}
                  placeholder="u_curve"
                  value={lutName}
                  onChange={(event) => setLutName(event.currentTarget.value)}
                />
                {materialLutTypeValues.map((type) => (
                  <Button
                    key={type}
                    size="sm"
                    variant="outline"
                    className="h-6 px-2 text-xs"
                    disabled={
                      !/^u_[A-Za-z0-9_]+$/u.test(lutName) ||
                      isMaterialLutType(effective.parameters[lutName]?.type) ||
                      parameterDeclarations[lutName]?.binding != null
                    }
                    onClick={() => {
                      setParameter(lutName, { type, value: defaultMaterialLutValue(type) });
                      setLutName('');
                    }}
                  >
                    {t(`materialEditor.declareLut.${type}`)}
                  </Button>
                ))}
                <p className="w-full text-[10px] text-muted-foreground">
                  {t('materialEditor.declareLutHelp')}
                </p>
              </div>
            ) : null}
          </section>

          <section
            className="space-y-2 rounded border p-2.5"
            data-workbench-anchor="material.textures"
          >
            <h3 className="text-sm font-medium">{t('materialEditor.textures')}</h3>
            {Object.entries(textureDeclarations)
              .filter(([name, declaration]) => {
                const local = data.textures[name];
                return (
                  (local?.source === undefined ||
                    (declaration.binding == null && !rendererOwnedSamplerNames.has(name))) &&
                  (local?.binding === undefined || local.binding === declaration.binding)
                );
              })
              .map(([name, declaration]) => {
                const local = data.textures[name];
                const current = effective?.textures[name];
                const rendererBound =
                  declaration.binding != null || rendererOwnedSamplerNames.has(name);
                const provenance = effective?.provenance[`textures.${name}`];
                const interpretation = effective
                  ? materialTextureInterpretationPolicy(effective.role, name)
                  : { colorSpaces: [], alphas: [] };
                const source = local?.source ?? current?.source;
                const refId = source && '$ref' in source ? source.$ref.id : null;
                return (
                  <div
                    key={name}
                    className="grid items-center gap-1.5 rounded border p-1.5 @3xl:grid-cols-[120px_minmax(120px,1fr)_84px_84px_84px_116px_auto]"
                  >
                    <div>
                      <div className="font-mono text-xs">{name}</div>
                      <div className="mt-0.5 text-[10px] leading-tight text-muted-foreground">
                        {provenanceLabel(project, materialId, provenance, t)} ·{' '}
                        {t('materialEditor.samplerStage', { stage: declaration.stage })}
                      </div>
                      {declaration.binding ? (
                        <div className="text-[10px] text-muted-foreground">
                          {declaration.binding}
                        </div>
                      ) : null}
                    </div>
                    {rendererBound ? (
                      <div className="self-center text-xs text-muted-foreground">
                        {t('materialEditor.runtimeSupplied')}
                      </div>
                    ) : (
                      <Select
                        items={imageAssets.map((asset) => ({
                          value: asset.id,
                          label: `${asset.label} (${asset.id})`,
                        }))}
                        placeholderItem={t('materialEditor.noTexture')}
                        value={refId}
                        onValueChange={(value) => {
                          if (value === null) {
                            const next = { ...local };
                            delete next.source;
                            if (Object.keys(next).length === 0) clearTexture(name);
                            else setTexture(name, next);
                            return;
                          }
                          setTexture(name, {
                            ...local,
                            source: { $ref: { collection: 'assets', id: value } },
                          });
                        }}
                      >
                        <SelectTrigger size="sm" className="w-full min-w-0">
                          <SelectValue />
                        </SelectTrigger>
                        <SelectContent align="start" className="max-w-[28rem]">
                          {imageAssets.map((asset) => (
                            <SelectItem key={asset.id} value={asset.id}>
                              <span className="block max-w-[24rem] truncate">
                                {asset.label} ({asset.id})
                              </span>
                            </SelectItem>
                          ))}
                        </SelectContent>
                      </Select>
                    )}
                    <Select
                      items={materialTextureAddressValues.map((address) => ({
                        value: address,
                        label: address,
                      }))}
                      value={local?.address ?? current?.address ?? 'clamp'}
                      disabled={rendererBound}
                      onValueChange={(address) =>
                        setTexture(name, {
                          ...local,
                          address: address as MaterialTextureData['address'],
                        })
                      }
                    >
                      <SelectTrigger size="sm" className="w-full min-w-0">
                        <SelectValue />
                      </SelectTrigger>
                      <SelectContent align="start">
                        {materialTextureAddressValues.map((address) => (
                          <SelectItem key={address} value={address}>
                            {address}
                          </SelectItem>
                        ))}
                      </SelectContent>
                    </Select>
                    <Select
                      items={materialTextureFilterValues.map((filter) => ({
                        value: filter,
                        label: filter,
                      }))}
                      value={local?.filter ?? current?.filter ?? 'linear'}
                      disabled={rendererBound}
                      onValueChange={(filter) =>
                        setTexture(name, {
                          ...local,
                          filter: filter as MaterialTextureData['filter'],
                        })
                      }
                    >
                      <SelectTrigger size="sm" className="w-full min-w-0">
                        <SelectValue />
                      </SelectTrigger>
                      <SelectContent align="start">
                        {materialTextureFilterValues.map((filter) => (
                          <SelectItem key={filter} value={filter}>
                            {filter}
                          </SelectItem>
                        ))}
                      </SelectContent>
                    </Select>
                    <Select
                      items={interpretation.colorSpaces.map((value) => ({
                        value,
                        label: t(`materialEditor.colorSpaces.${value}`),
                      }))}
                      value={local?.colorSpace ?? current?.colorSpace ?? 'linear'}
                      disabled={rendererBound || interpretation.colorSpaces.length < 2}
                      onValueChange={(colorSpace) =>
                        setTexture(name, {
                          ...local,
                          colorSpace: colorSpace as MaterialTextureData['colorSpace'],
                        })
                      }
                    >
                      <SelectTrigger
                        size="sm"
                        className="w-full min-w-0"
                        aria-label={t('materialEditor.textureColorSpace', { name })}
                      >
                        <SelectValue />
                      </SelectTrigger>
                      <SelectContent align="start">
                        {interpretation.colorSpaces.map((value) => (
                          <SelectItem key={value} value={value}>
                            {t(`materialEditor.colorSpaces.${value}`)}
                          </SelectItem>
                        ))}
                      </SelectContent>
                    </Select>
                    <Select
                      items={interpretation.alphas.map((value) => ({
                        value,
                        label: t(`materialEditor.alphaInterpretations.${value}`),
                      }))}
                      value={
                        local?.alphaInterpretation ?? current?.alphaInterpretation ?? 'straight'
                      }
                      disabled={rendererBound || interpretation.alphas.length < 2}
                      onValueChange={(alphaInterpretation) =>
                        setTexture(name, {
                          ...local,
                          alphaInterpretation:
                            alphaInterpretation as MaterialTextureData['alphaInterpretation'],
                        })
                      }
                    >
                      <SelectTrigger
                        size="sm"
                        className="w-full min-w-0"
                        aria-label={t('materialEditor.textureAlpha', { name })}
                      >
                        <SelectValue />
                      </SelectTrigger>
                      <SelectContent align="start">
                        {interpretation.alphas.map((value) => (
                          <SelectItem key={value} value={value}>
                            {t(`materialEditor.alphaInterpretations.${value}`)}
                          </SelectItem>
                        ))}
                      </SelectContent>
                    </Select>
                    <Button
                      size="sm"
                      variant="outline"
                      className="h-6 px-2 text-xs"
                      disabled={!local}
                      onClick={() => clearTexture(name)}
                    >
                      {t('materialEditor.reset')}
                    </Button>
                  </div>
                );
              })}
            {Object.keys(data.textures)
              .filter((name) => {
                if (rendererOwnedSamplerNames.has(name)) return false;
                const declaration = textureDeclarations[name];
                const local = data.textures[name];
                return (
                  !declaration ||
                  (local?.source !== undefined && declaration.binding != null) ||
                  (local?.binding !== undefined && local.binding !== declaration.binding)
                );
              })
              .map((name) => (
                <div
                  key={name}
                  className="grid items-center gap-1.5 rounded border border-dashed p-1.5 text-xs @3xl:grid-cols-[1fr_160px_auto]"
                >
                  <span className="self-center">
                    {t('materialEditor.orphanedTexture', { name })}
                  </span>
                  <DropdownMenu>
                    <DropdownMenuTrigger className="inline-flex h-6 w-full min-w-0 items-center rounded-md border border-input bg-input/20 px-2 text-xs hover:bg-accent hover:text-accent-foreground">
                      {t('materialEditor.rebind')}
                    </DropdownMenuTrigger>
                    <DropdownMenuContent align="start">
                      {Object.entries(textureDeclarations)
                        .filter(([, declaration]) => {
                          const source = data.textures[name];
                          return (
                            (source?.source === undefined || declaration.binding == null) &&
                            (source?.binding === undefined ||
                              source.binding === declaration.binding)
                          );
                        })
                        .map(([candidate]) => (
                          <DropdownMenuItem
                            key={candidate}
                            onClick={() => rebindTexture(name, candidate)}
                          >
                            {candidate}
                          </DropdownMenuItem>
                        ))}
                    </DropdownMenuContent>
                  </DropdownMenu>
                  <Button
                    size="sm"
                    variant="outline"
                    className="h-6 px-2 text-xs"
                    onClick={() => clearTexture(name)}
                  >
                    {t('materialEditor.remove')}
                  </Button>
                </div>
              ))}
          </section>
        </div>

        <aside
          className="min-h-[420px] overflow-hidden rounded border bg-muted/20"
          data-workbench-anchor="material.preview"
        >
          {effective?.role === 'engine-3d' || effective?.role === 'simulation' ? (
            <div className="flex h-full flex-col">
              {effective.role === 'engine-3d' && (
                <div className="flex items-center gap-2 p-2">
                  <Button
                    size="sm"
                    variant={previewShape === 'cube' ? 'default' : 'outline'}
                    aria-pressed={previewShape === 'cube'}
                    onClick={() => setPreviewShape('cube')}
                  >
                    {t('materialEditor.preview.cube')}
                  </Button>
                  <Button
                    size="sm"
                    variant={previewShape === 'plane' ? 'default' : 'outline'}
                    aria-pressed={previewShape === 'plane'}
                    onClick={() => setPreviewShape('plane')}
                  >
                    {t('materialEditor.preview.plane')}
                  </Button>
                </div>
              )}
              <DerivedPreviewPane
                ownerTabId={tab.id}
                paneId="material-swatch"
                previewMode="stage"
                shortcutFrameMode="passive-preview"
                root={{ kind: 'material-preview', recordId: materialId }}
                simulationControls={effective.role === 'simulation'}
                inputs={{
                  shape: previewShape,
                  sampleTimeMs: effective.role === 'simulation' ? null : 0,
                }}
                className="h-96 min-w-0 overflow-hidden rounded"
              />
            </div>
          ) : isGpuStateMaterialRole(effective?.role) ? (
            <div className="flex h-full items-center justify-center text-xs text-muted-foreground">
              {t('simulationPreview.badge')}
            </div>
          ) : (
            <MaterialPreview materialId={materialId} />
          )}
        </aside>
      </div>
    </div>
  );
}
