import { useContext, useMemo } from 'react';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { useTranslation } from 'react-i18next';
import { SimulationSurfaceOptions, surfaceReferenceKey } from './simulation-surface-options';
import {
  Select,
  SelectContent,
  SelectGroup,
  SelectItem,
  SelectLabel,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { MaterialSelector, type MaterialSelectorOccurrenceOverrides } from './MaterialSelector';
import { useMaterialPreviewResource } from '@/material-preview/material-preview-provider';
import { parseAssetData } from '../../../shared/project-schema/authoring-assets';
import {
  emptyMaterialApplication,
  materialStandardFacetValues,
  type MaterialApplication,
  type MaterialApplicationParameterOverride,
  type StageMaterialApplication,
} from '../../../shared/project-schema/authoring-material-applications';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  defaultMaterialLutValue,
  isMaterialLutType,
  isUniformValueCompatible,
  shaderUniformValueSchema,
  type ShaderRole,
  type ShaderUniformType,
  type ShaderUniformValue,
} from '../../../shared/project-schema/authoring-shaders';
import {
  StageParameterContext,
  StageParameterControl,
  type ParameterOwnSources,
} from '@/editors/stages/inspector/StageParameterControl';
import { ParameterLutEditor, type ParameterLutEditorProps } from './ParameterLutEditor';

function defaultValue(type: ShaderUniformType): ShaderUniformValue {
  switch (type) {
    case 'curve':
    case 'gradient':
      return defaultMaterialLutValue(type);
    case 'float':
    case 'int':
      return 0;
    case 'bool':
      return false;
    case 'vec2':
      return [0, 0];
    case 'vec3':
      return [0, 0, 0];
    case 'vec4':
      return [0, 0, 0, 0];
    case 'color':
      return { r: 0, g: 0, b: 0, a: 1 };
  }
}

function valueToText(value: ShaderUniformValue | undefined): string {
  if (Array.isArray(value))
    return value.map((entry) => (typeof entry === 'object' ? entry.t : entry)).join(', ');
  if (value && typeof value === 'object') return [value.r, value.g, value.b, value.a].join(', ');
  return value === undefined || value === null ? '' : String(value);
}

function parseValue(type: ShaderUniformType, text: string): ShaderUniformValue | null {
  if (type === 'bool') return text === 'true';
  if (type === 'float') {
    const value = Number(text);
    return Number.isFinite(value) ? value : null;
  }
  if (type === 'int') {
    const value = Number(text);
    return Number.isSafeInteger(value) ? value : null;
  }
  const values = text.split(',').map((part) => Number(part.trim()));
  if (values.some((value) => !Number.isFinite(value))) return null;
  const raw: unknown =
    type === 'color'
      ? values.length === 4
        ? { r: values[0], g: values[1], b: values[2], a: values[3] }
        : null
      : values;
  const parsed = shaderUniformValueSchema.safeParse(raw);
  return parsed.success && isUniformValueCompatible(type, parsed.data) ? parsed.data : null;
}

export interface MaterialApplicationPropertyBindingOption {
  id: string;
  contract: {
    type: string;
    label?: string | null;
  };
  defaultValue?: unknown;
  value?: unknown;
}

export function materialApplicationPreviewOverrides(
  application: StageMaterialApplication | null,
  properties: readonly MaterialApplicationPropertyBindingOption[],
): MaterialSelectorOccurrenceOverrides {
  const propertyValues = new Map(
    properties.map((property) => [
      property.id,
      property.value !== undefined ? property.value : property.defaultValue,
    ]),
  );
  return {
    parameters: Object.fromEntries(
      Object.entries(application?.parameters ?? {}).map(([name, override]) => {
        if (override.source.kind === 'literal')
          return [name, { type: override.type, value: override.source.value }];
        if (override.source.kind === 'standard-facet')
          return [name, { type: override.type, standardFacet: override.source.facet }];
        return [name, { type: override.type, value: propertyValues.get(override.source.property) }];
      }),
    ),
    textures: Object.fromEntries(
      Object.entries(application?.textures ?? {}).flatMap(([name, override]) =>
        // A live Simulation Surface has no still image to preview.
        'source' in override ? [[name, { assetId: override.source.$ref.id }]] : [],
      ),
    ),
  };
}

function propertyCompatible(
  type: ShaderUniformType,
  property: MaterialApplicationPropertyBindingOption,
) {
  if (type === 'bool') return property.contract.type === 'boolean';
  if (type === 'int') return property.contract.type === 'integer';
  if (type === 'float')
    return property.contract.type === 'number' || property.contract.type === 'integer';
  return false;
}

function sourceLabel(override: MaterialApplicationParameterOverride) {
  if (override.source.kind === 'literal') return 'Literal';
  if (override.source.kind === 'property') return `Property · ${override.source.property}`;
  return `Facet · ${override.source.facet}`;
}

export function materialApplicationParameterOverrideCompatible(
  type: ShaderUniformType,
  override: MaterialApplicationParameterOverride,
  properties: readonly MaterialApplicationPropertyBindingOption[],
): boolean {
  if (override.type !== type) return false;
  if (override.source.kind === 'literal')
    return isUniformValueCompatible(type, override.source.value);
  if (override.source.kind === 'standard-facet') return type === 'float';
  if (!('property' in override.source)) return false;
  const propertyId = override.source.property;
  const property = properties.find((candidate) => candidate.id === propertyId);
  return !!property && propertyCompatible(type, property);
}

function textureChoiceKey(override: StageMaterialApplication['textures'][string]) {
  return 'source' in override
    ? 'image:' + override.source.$ref.id
    : 'surface:' + surfaceReferenceKey(override.simulationSurface);
}

function textureSourceLabel(override: StageMaterialApplication['textures'][string]) {
  return 'source' in override
    ? override.source.$ref.id
    : `${override.simulationSurface.node}${override.simulationSurface.export ? ' · ' + override.simulationSurface.export : ''} · ${override.simulationSurface.attachment ?? 0}`;
}

export function MaterialApplicationEditor<
  T extends StageMaterialApplication = MaterialApplication,
>({
  project,
  value,
  expectedRole,
  properties = [],
  onChange: emitChange,
  ariaLabel,
  inheritedValue = null,
  overrideLabel = 'Definition override',
  hideMaterialSelector = false,
  allowClear = true,
  excludeSimulationNode,
  bindingPath,
}: {
  project: AuthoringProject;
  value: T | null;
  expectedRole: ShaderRole;
  properties?: readonly MaterialApplicationPropertyBindingOption[];
  onChange: (value: T | null) => void;
  ariaLabel?: string;
  inheritedValue?: T | null;
  overrideLabel?: string;
  hideMaterialSelector?: boolean;
  allowClear?: boolean;
  excludeSimulationNode?: string;
  /** Set when the inspected Node owns this application, so Composition Inputs can feed it. */
  bindingPath?: 'materialApplication' | 'flattenMaterialApplication';
}) {
  // Only bindings already in `value` are kept, so a narrower application stays narrow.
  const onChange = (next: StageMaterialApplication | null) => emitChange(next as T | null);
  const materialId = value?.material.$ref.id ?? null;
  const resource = useMaterialPreviewResource(materialId);
  const imageAssets = useMemo(
    () =>
      Object.entries(project.assets)
        .flatMap(([id, record]) =>
          parseAssetData(record.data)?.kind === 'image' ? [{ id, label: record.label }] : [],
        )
        .sort(
          (left, right) => left.label.localeCompare(right.label) || left.id.localeCompare(right.id),
        ),
    [project.assets],
  );
  const { t } = useTranslation('workspace');
  const nodeBindings = useContext(StageParameterContext)?.owner.node.bindings;
  const isBound = (field: string) =>
    !!bindingPath && nodeBindings?.[`${bindingPath}.${field}`] !== undefined;
  const surfaces = useContext(SimulationSurfaceOptions).filter(
    ({ reference }) => reference.node !== excludeSimulationNode,
  );
  type Texture = StageMaterialApplication['textures'][string];
  const textureChoices = [
    ...imageAssets.map(({ id, label }) => ({
      key: 'image:' + id,
      label: `${label} (${id})`,
      texture: { source: { $ref: { collection: 'assets', id } } } satisfies Texture,
    })),
    ...surfaces.map(({ reference, label }) => ({
      key: 'surface:' + surfaceReferenceKey(reference),
      label,
      texture: { simulationSurface: reference } satisfies Texture,
    })),
  ];
  const occurrenceOverrides = useMemo<MaterialSelectorOccurrenceOverrides>(() => {
    if (!value && !inheritedValue) return { parameters: {}, textures: {} };
    const effectiveApplication: StageMaterialApplication | null = value
      ? {
          ...value,
          parameters: { ...inheritedValue?.parameters, ...value.parameters },
          textures: { ...inheritedValue?.textures, ...value.textures },
        }
      : inheritedValue;
    return materialApplicationPreviewOverrides(effectiveApplication, properties);
  }, [inheritedValue, properties, value]);
  const uniforms = resource?.derivedInterface?.uniforms ?? {};
  const samplers = resource?.derivedInterface?.samplers ?? {};
  const activeParameterNames = new Set(
    Object.entries(uniforms)
      .filter(([name, declaration]) => {
        const override = value?.parameters[name];
        return (
          declaration.binding == null &&
          !!override &&
          materialApplicationParameterOverrideCompatible(declaration.type, override, properties)
        );
      })
      .map(([name]) => name),
  );
  const activeTextureNames = new Set(
    Object.entries(samplers)
      .filter(([name, declaration]) => declaration.binding == null && !!value?.textures[name])
      .map(([name]) => name),
  );

  const updateParameter = (name: string, override: MaterialApplicationParameterOverride | null) => {
    if (!value) return;
    const parameters = { ...value.parameters };
    if (override) parameters[name] = override;
    else delete parameters[name];
    onChange({ ...value, parameters });
  };
  const updateTexture = (name: string, texture: Texture | null) => {
    if (!value) return;
    const textures = { ...value.textures };
    if (texture) textures[name] = texture;
    else delete textures[name];
    onChange({ ...value, textures });
  };

  // An override that the Material does not declare now, or whose interface has not loaded.
  const undeclaredRow = <V,>(
    field: string,
    name: string,
    text: string,
    value: V,
    remove: () => void,
  ) => (
    <div key={field} className="rounded border border-dashed p-2 text-xs">
      <StageParameterControl
        path={`${bindingPath}.${field}`}
        label={name}
        value={value}
        bindable={!!bindingPath}
      >
        {() => (
          <div className="flex items-center justify-between gap-2">
            <div className="min-w-0">
              <span className="font-mono">{name}</span>
              <span className="ml-2 text-muted-foreground">{text}</span>
            </div>
            <Button
              type="button"
              size="sm"
              variant="outline"
              disabled={isBound(field)}
              onClick={remove}
            >
              Remove
            </Button>
          </div>
        )}
      </StageParameterControl>
    </div>
  );
  const parameterRow = (name: string, state: string) => {
    const override = value!.parameters[name]!;
    return undeclaredRow(
      `parameters.${name}`,
      name,
      `${state}${override.type} · ${sourceLabel(override)}`,
      override,
      () => updateParameter(name, null),
    );
  };
  const textureRow = (name: string, state: string) => {
    const override = value!.textures[name]!;
    return undeclaredRow(
      `textures.${name}`,
      name,
      `${state} · ${textureSourceLabel(override)}`,
      override,
      () => updateTexture(name, null),
    );
  };

  return (
    <div className="space-y-3">
      {!hideMaterialSelector ? (
        <div className="flex items-stretch gap-1">
          <MaterialSelector
            project={project}
            value={materialId}
            expectedRole={expectedRole}
            occurrenceOverrides={occurrenceOverrides}
            ariaLabel={ariaLabel}
            className="min-w-0 flex-1"
            onValueChange={(nextMaterialId) =>
              onChange(
                value
                  ? {
                      ...value,
                      material: { $ref: { collection: 'materials', id: nextMaterialId } },
                    }
                  : emptyMaterialApplication(nextMaterialId),
              )
            }
          />
          {value && allowClear ? (
            <Button
              type="button"
              variant="outline"
              className="h-auto shrink-0 px-3"
              onClick={() => onChange(null)}
            >
              Clear
            </Button>
          ) : null}
        </div>
      ) : null}

      {value && resource?.derivedInterface ? (
        <div className="space-y-3 rounded-md border p-2.5">
          <div className="space-y-1">
            <div className="text-xs font-medium">Parameters</div>
            {Object.entries(uniforms).map(([name, declaration]) => {
              const override = value.parameters[name];
              const inheritedOverride = inheritedValue?.parameters[name];
              const active =
                declaration.binding == null &&
                !!override &&
                materialApplicationParameterOverrideCompatible(
                  declaration.type,
                  override,
                  properties,
                );
              const inheritedActive =
                declaration.binding == null &&
                !!inheritedOverride &&
                materialApplicationParameterOverrideCompatible(
                  declaration.type,
                  inheritedOverride,
                  properties,
                );
              const materialDefault =
                resource.resolved.parameters[name]?.value ?? declaration.default;
              const effectiveInheritedLiteral =
                inheritedActive && inheritedOverride.source.kind === 'literal'
                  ? inheritedOverride.source.value
                  : undefined;
              const literal =
                active && override.source.kind === 'literal' ? override.source.value : undefined;
              const compatibleProperties = properties.filter((property) =>
                propertyCompatible(declaration.type, property),
              );
              const setLiteral = (next: ShaderUniformValue) =>
                updateParameter(name, {
                  type: declaration.type,
                  source: { kind: 'literal', value: next },
                });
              const boundProperty =
                override?.source.kind === 'property' ? override.source.property : undefined;
              const property = compatibleProperties.find(({ id }) => id === boundProperty);
              const supplied = shaderUniformValueSchema.safeParse(
                property?.value ?? property?.defaultValue,
              );
              const propertyLiteral =
                supplied.success && isUniformValueCompatible(declaration.type, supplied.data)
                  ? supplied.data
                  : undefined;
              const own: ParameterOwnSources = {
                current:
                  override && override.source.kind !== 'literal'
                    ? sourceLabel(override)
                    : undefined,
                value:
                  propertyLiteral === undefined
                    ? undefined
                    : {
                        type: declaration.type,
                        source: { kind: 'literal', value: propertyLiteral },
                      },
                onUnbind: () =>
                  setLiteral(
                    propertyLiteral ??
                      effectiveInheritedLiteral ??
                      materialDefault ??
                      defaultValue(declaration.type),
                  ),
                groups: [
                  {
                    label: t('stageInspector.parameter.bindProperty'),
                    items: compatibleProperties.map((property) => ({
                      id: property.id,
                      label: property.contract.label ?? property.id,
                      current: property.id === boundProperty,
                      onSelect: () =>
                        updateParameter(name, {
                          type: declaration.type,
                          source: { kind: 'property', property: property.id },
                        }),
                    })),
                  },
                  {
                    label: t('stageInspector.parameter.useFacet'),
                    items: (declaration.type === 'float' ? materialStandardFacetValues : []).map(
                      (facet) => ({
                        id: facet,
                        label: facet,
                        current:
                          override?.source.kind === 'standard-facet' &&
                          override.source.facet === facet,
                        onSelect: () =>
                          updateParameter(name, {
                            type: declaration.type,
                            source: { kind: 'standard-facet', facet },
                          }),
                      }),
                    ),
                  },
                ],
              };
              return (
                <div
                  key={name}
                  className="grid gap-2 rounded border p-2 @3xl:grid-cols-[minmax(120px,1fr)_160px_minmax(170px,1.4fr)_auto]"
                >
                  <div className="min-w-0">
                    <div className="truncate text-xs font-medium">
                      {declaration.editor?.label ?? name}
                    </div>
                    <div className="truncate font-mono text-[10px] text-muted-foreground">
                      {name} · {declaration.type}
                    </div>
                  </div>
                  <div className="flex items-center">
                    <Badge variant={active ? 'default' : 'outline'}>
                      {declaration.binding != null
                        ? 'Renderer supplied'
                        : active
                          ? overrideLabel
                          : inheritedActive
                            ? 'Inherited from Definition'
                            : 'Material default'}
                    </Badge>
                  </div>
                  {declaration.binding != null ? (
                    <div className="self-center text-xs text-muted-foreground">
                      {declaration.binding}
                    </div>
                  ) : active ? (
                    <StageParameterControl
                      path={`${bindingPath}.parameters.${name}`}
                      label={declaration.editor?.label ?? name}
                      value={override}
                      own={own}
                      bindable={!!bindingPath}
                    >
                      {({ value: { source }, readOnly }) =>
                        source.kind !== 'literal' ? (
                          <Input readOnly value={own.current ?? ''} aria-label={name} />
                        ) : isMaterialLutType(declaration.type) ? null : declaration.type ===
                          'bool' ? (
                          <Select
                            value={source.value === true ? 'true' : 'false'}
                            disabled={readOnly}
                            onValueChange={(next) => setLiteral(next === 'true')}
                          >
                            <SelectItem value="false">false</SelectItem>
                            <SelectItem value="true">true</SelectItem>
                          </Select>
                        ) : (
                          <Input
                            value={valueToText(source.value)}
                            readOnly={readOnly}
                            onChange={(event) => {
                              const parsed = parseValue(
                                declaration.type,
                                event.currentTarget.value,
                              );
                              if (parsed !== null) setLiteral(parsed);
                            }}
                          />
                        )
                      }
                    </StageParameterControl>
                  ) : (
                    <div className="self-center truncate text-xs text-muted-foreground">
                      {inheritedActive && inheritedOverride
                        ? inheritedOverride.source.kind === 'literal'
                          ? valueToText(inheritedOverride.source.value)
                          : sourceLabel(inheritedOverride)
                        : valueToText(materialDefault)}
                    </div>
                  )}
                  <Button
                    type="button"
                    size="sm"
                    variant="outline"
                    disabled={declaration.binding != null || isBound(`parameters.${name}`)}
                    onClick={() =>
                      active
                        ? updateParameter(name, null)
                        : updateParameter(name, {
                            type: declaration.type,
                            source: {
                              kind: 'literal',
                              value:
                                effectiveInheritedLiteral ??
                                materialDefault ??
                                defaultValue(declaration.type),
                            },
                          })
                    }
                  >
                    {active ? 'Reset' : 'Override'}
                  </Button>
                  {literal !== undefined && isMaterialLutType(declaration.type) ? (
                    <div className="col-span-full">
                      <ParameterLutEditor
                        {...({
                          type: declaration.type,
                          stops: literal,
                          label: declaration.editor?.label ?? name,
                          onChange: (stops: ShaderUniformValue) =>
                            updateParameter(name, {
                              type: declaration.type,
                              source: { kind: 'literal', value: stops },
                            }),
                        } as ParameterLutEditorProps)}
                      />
                    </div>
                  ) : null}
                </div>
              );
            })}
            {Object.keys(value.parameters)
              .filter((name) => !activeParameterNames.has(name))
              .map((name) => parameterRow(name, 'Dormant · '))}
          </div>

          <div className="space-y-1">
            <div className="text-xs font-medium">Textures</div>
            {Object.entries(samplers).map(([name, declaration]) => {
              const override = value.textures[name];
              const inheritedOverride = inheritedValue?.textures[name];
              const active = !!override && declaration.binding == null;
              const inheritedActive = !!inheritedOverride && declaration.binding == null;
              const surface = override && 'simulationSurface' in override ? override : undefined;
              const surfaceOption =
                surface &&
                surfaces.find(
                  ({ reference }) =>
                    surfaceReferenceKey(reference) ===
                    surfaceReferenceKey(surface.simulationSurface),
                );
              return (
                <div
                  key={name}
                  className="grid gap-2 rounded border p-2 @3xl:grid-cols-[minmax(120px,1fr)_160px_minmax(180px,1.4fr)_auto]"
                >
                  <div className="min-w-0">
                    <div className="truncate font-mono text-xs">{name}</div>
                    <div className="text-[10px] text-muted-foreground">texture2d</div>
                  </div>
                  <div className="flex items-center">
                    <Badge variant={active ? 'default' : 'outline'}>
                      {declaration.binding != null
                        ? 'Renderer supplied'
                        : active
                          ? overrideLabel
                          : inheritedActive
                            ? 'Inherited from Definition'
                            : 'Material default'}
                    </Badge>
                  </div>
                  {declaration.binding != null ? (
                    <div className="self-center text-xs text-muted-foreground">
                      {declaration.binding}
                    </div>
                  ) : active ? (
                    <div className="min-w-0 space-y-1">
                      <StageParameterControl
                        path={`${bindingPath}.textures.${name}`}
                        label={name}
                        value={override}
                        bindable={!!bindingPath}
                      >
                        {({ value: shown, readOnly }) => {
                          const selected = textureChoiceKey(shown);
                          return (
                            <Select
                              value={selected}
                              disabled={readOnly}
                              items={[
                                ...textureChoices.map(({ key, label }) => ({ value: key, label })),
                                ...(!textureChoices.some(({ key }) => key === selected)
                                  ? [{ value: selected, label: textureSourceLabel(shown) }]
                                  : []),
                              ]}
                              onValueChange={(key) => {
                                const choice = textureChoices.find((item) => item.key === key);
                                if (choice) updateTexture(name, choice.texture);
                              }}
                            >
                              <SelectTrigger
                                aria-label={t('simulationSurface.textureSource', { name })}
                              >
                                <SelectValue />
                              </SelectTrigger>
                              <SelectContent>
                                {(['image', 'surface'] as const).map((kind) => {
                                  const choices = textureChoices.filter(({ key }) =>
                                    key.startsWith(kind + ':'),
                                  );
                                  return (
                                    choices.length > 0 && (
                                      <SelectGroup key={kind}>
                                        <SelectLabel>
                                          {t(`simulationSurface.textureGroup.${kind}`)}
                                        </SelectLabel>
                                        {choices.map(({ key, label }) => (
                                          <SelectItem value={key} key={key}>
                                            {label}
                                          </SelectItem>
                                        ))}
                                      </SelectGroup>
                                    )
                                  );
                                })}
                              </SelectContent>
                            </Select>
                          );
                        }}
                      </StageParameterControl>
                      {surface && surfaceOption && !isBound(`textures.${name}`) && (
                        <div className="grid grid-cols-2 gap-1">
                          <Select
                            value={surface.simulationSurface.attachment ?? 0}
                            items={Array.from(
                              { length: surfaceOption.attachmentCount },
                              (_, index) => ({
                                value: index,
                                label: t('simulationSurface.attachment', { index }),
                              }),
                            )}
                            onValueChange={(attachment) => {
                              if (attachment != null)
                                updateTexture(name, {
                                  ...surface,
                                  simulationSurface: { ...surface.simulationSurface, attachment },
                                });
                            }}
                          >
                            <SelectTrigger
                              aria-label={t('simulationSurface.textureAttachment', { name })}
                            >
                              <SelectValue />
                            </SelectTrigger>
                            <SelectContent>
                              {Array.from({ length: surfaceOption.attachmentCount }, (_, index) => (
                                <SelectItem key={index} value={index}>
                                  {t('simulationSurface.attachment', { index })}
                                </SelectItem>
                              ))}
                            </SelectContent>
                          </Select>
                          <Select
                            value={surface.filter ?? 'nearest'}
                            items={[
                              { value: 'nearest', label: t('simulationSurface.nearest') },
                              { value: 'linear', label: t('simulationSurface.linear') },
                            ]}
                            onValueChange={(filter) => {
                              if (filter === 'nearest' || filter === 'linear')
                                updateTexture(name, { ...surface, filter });
                            }}
                          >
                            <SelectTrigger
                              aria-label={t('simulationSurface.textureFilter', { name })}
                            >
                              <SelectValue />
                            </SelectTrigger>
                            <SelectContent>
                              <SelectItem value="nearest">
                                {t('simulationSurface.nearest')}
                              </SelectItem>
                              <SelectItem value="linear">
                                {t('simulationSurface.linear')}
                              </SelectItem>
                            </SelectContent>
                          </Select>
                        </div>
                      )}
                    </div>
                  ) : (
                    <div className="self-center text-xs text-muted-foreground">
                      {inheritedActive && inheritedOverride
                        ? `Inherited · ${textureSourceLabel(inheritedOverride)}`
                        : 'Inherited Material texture'}
                    </div>
                  )}
                  <Button
                    type="button"
                    size="sm"
                    variant="outline"
                    disabled={
                      declaration.binding != null ||
                      isBound(`textures.${name}`) ||
                      (!active && textureChoices.length === 0)
                    }
                    onClick={() =>
                      updateTexture(name, active ? null : (textureChoices[0]?.texture ?? null))
                    }
                  >
                    {active ? 'Reset' : 'Override'}
                  </Button>
                </div>
              );
            })}
            {Object.keys(value.textures)
              .filter((name) => !activeTextureNames.has(name))
              .map((name) => textureRow(name, 'Dormant texture'))}
          </div>
        </div>
      ) : value ? (
        <div className="space-y-1">
          <div className="rounded-md border border-dashed p-2 text-xs text-muted-foreground">
            The certified Material interface is unavailable. Saved application overrides are
            preserved.
          </div>
          {bindingPath && Object.keys(value.parameters).map((name) => parameterRow(name, ''))}
          {bindingPath && Object.keys(value.textures).map((name) => textureRow(name, 'Texture'))}
        </div>
      ) : null}
    </div>
  );
}
