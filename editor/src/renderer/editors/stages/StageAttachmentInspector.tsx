import { useTranslation } from 'react-i18next';
import type { StageData, StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { uniqueSpatialId } from './spatial-record-editing';
import { spatialLightSchema } from '../../../shared/project-schema/authoring-spatial';
import { resolveMaterialData } from '../../../shared/project-schema/authoring-materials';
import { emptyMaterialApplication } from '../../../shared/project-schema/authoring-material-applications';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';

type Region = NonNullable<StageNodeData['inputRegions']>[number];
type Drop = NonNullable<StageNodeData['dropSurface']>;
type Rect = { x: number; y: number; width: number; height: number };
type Vec3 = [number, number, number];

function NumberField({
  label,
  value,
  disabled,
  onChange,
}: {
  label: string;
  value: number;
  disabled: boolean;
  onChange: (value: number) => void;
}) {
  return (
    <label className="flex items-center justify-between gap-2">
      {label}
      <input
        key={value}
        type="number"
        step="any"
        defaultValue={value}
        disabled={disabled}
        className="w-20 rounded border bg-background px-1"
        onBlur={(event) => {
          const next = event.currentTarget.valueAsNumber;
          if (Number.isFinite(next) && next !== value) onChange(next);
          event.currentTarget.value = String(value);
        }}
      />
    </label>
  );
}

function RectFields({
  value,
  disabled,
  onChange,
}: {
  value: Rect;
  disabled: boolean;
  onChange: (value: Rect) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <div className="space-y-1">
      {(['x', 'y', 'width', 'height'] as const).map((key) => (
        <NumberField
          key={key}
          label={t(`stageAttachments.${key}`)}
          value={value[key]}
          disabled={disabled}
          onChange={(next) => onChange({ ...value, [key]: next })}
        />
      ))}
    </div>
  );
}

function VectorFields({
  label,
  value,
  disabled,
  onChange,
}: {
  label: string;
  value: Vec3;
  disabled: boolean;
  onChange: (value: Vec3) => void;
}) {
  return (
    <fieldset className="space-y-1">
      <legend>{label}</legend>
      {value.map((component, index) => (
        <NumberField
          key={index}
          label={`${label} ${['X', 'Y', 'Z'][index]}`}
          value={component}
          disabled={disabled}
          onChange={(next) => {
            const vector: Vec3 = [...value];
            vector[index] = next;
            onChange(vector);
          }}
        />
      ))}
    </fieldset>
  );
}

function ImageField({
  label,
  project,
  value,
  disabled,
  onChange,
}: {
  label: string;
  project: AuthoringProject;
  value: string | undefined;
  disabled: boolean;
  onChange: (value: string | undefined) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <label className="block space-y-1">
      {label}
      <select
        value={value ?? ''}
        disabled={disabled}
        className="block w-full rounded border bg-background"
        onChange={(event) => onChange(event.currentTarget.value || undefined)}
      >
        <option value="">{t('stageAttachments.noMask')}</option>
        {Object.values(project.assets)
          .filter((asset) => asset.data.kind === 'image')
          .map((asset) => (
            <option key={asset.id} value={asset.id}>
              {asset.label}
            </option>
          ))}
      </select>
    </label>
  );
}

const imageRef = (id: string) => ({ $ref: { collection: 'assets' as const, id } });
const defaultRect = (space: StageData['space']): Rect =>
  space === 'world-3d'
    ? { x: -0.5, y: -0.5, width: 1, height: 1 }
    : { x: 0, y: 0, width: 100, height: 100 };
const defaultBox = (): Pick<Region, 'shape' | 'minimum' | 'maximum'> => ({
  shape: 'box',
  minimum: [-0.5, -0.5, -0.5],
  maximum: [0.5, 0.5, 0.5],
});

export type StageAttachmentSectionKind =
  | 'light'
  | 'mesh'
  | 'modelShadows'
  | 'inputRegions'
  | 'dropSurface';

export function StageAttachmentInspector({
  node,
  nodePath,
  roots,
  space,
  project,
  disabled,
  onChange,
  lightingOnly = false,
  sections,
  onWorldField,
}: {
  node: StageNodeData;
  nodePath: string[];
  roots: StageNodeData[];
  space: StageData['space'];
  project: AuthoringProject;
  disabled: boolean;
  onChange: (edit: (current: StageNodeData) => StageNodeData) => void;
  lightingOnly?: boolean;
  sections?: readonly StageAttachmentSectionKind[];
  onWorldField?: <K extends 'light' | 'mesh' | 'model'>(field: K, value: StageNodeData[K]) => void;
}) {
  const { t } = useTranslation('workspace');
  const world = space === 'world-3d';
  const showLight = !sections || sections.includes('light');
  const showMesh = !sections || sections.includes('mesh');
  const showModelShadows = !sections || sections.includes('modelShadows');
  const showRegions = !sections || sections.includes('inputRegions');
  const showDrop = !sections || sections.includes('dropSurface');
  const regions = node.inputRegions ?? [];
  const drop = node.dropSurface;
  const paths = (nodes: StageNodeData[], prefix: string[] = []): string[][] =>
    nodes.flatMap((item) => {
      const path = [...prefix, item.id];
      return [path, ...paths(item.children ?? [], path)];
    });
  const anchorPaths = paths(roots);
  const availablePaths = anchorPaths.filter(
    (path) =>
      drop?.kind !== 'world-slots' ||
      !drop.slots.some(
        (slot) =>
          !slot.anchor.compositionInstances.length &&
          slot.anchor.terminal.join('/') === path.join('/'),
      ),
  );
  const updateRegion = (id: string, edit: (region: Region) => Region) =>
    onChange((current) => ({
      ...current,
      inputRegions: current.inputRegions?.map((region) =>
        region.id === id ? edit(region) : region,
      ),
    }));
  const setDrop = (value: Drop | undefined) =>
    onChange((current) => {
      const { dropSurface: _old, ...rest } = current;
      return value ? { ...rest, dropSurface: value } : rest;
    });
  const buttonClass = 'rounded border px-2 py-1 disabled:opacity-50';
  if (lightingOnly)
    return world && onWorldField && (showLight || showMesh || showModelShadows) ? (
      <WorldLightingFields
        node={node}
        project={project}
        disabled={disabled}
        showLight={showLight}
        showMesh={showMesh}
        showModelShadows={showModelShadows}
        onChange={onWorldField}
      />
    ) : null;
  return (
    <div className={sections ? 'space-y-2' : 'mt-4 space-y-4'}>
      {world && onWorldField && (showLight || showMesh || showModelShadows) && (
        <WorldLightingFields
          node={node}
          project={project}
          disabled={disabled}
          showLight={showLight}
          showMesh={showMesh}
          showModelShadows={showModelShadows}
          onChange={onWorldField}
        />
      )}
      {showRegions && (
        <section className="space-y-2">
          {!sections && <h3 className="font-medium">{t('stageAttachments.regions')}</h3>}
          {node.inputRegion ? (
            <p className="text-muted-foreground">{t('stageAttachments.legacy')}</p>
          ) : (
            <>
              {regions.map((region) => (
                <div key={region.id} className="space-y-2 rounded border p-2">
                  <label className="block">
                    {t('stageAttachments.regionId')}
                    <input
                      key={region.id}
                      defaultValue={region.id}
                      disabled={disabled}
                      className="block w-full rounded border bg-background px-1"
                      onBlur={(event) => {
                        const id = event.currentTarget.value.trim();
                        if (
                          /^[a-z][a-z0-9]*(?:-[a-z0-9]+)*$/.test(id) &&
                          !regions.some((r) => r.id === id)
                        )
                          updateRegion(region.id, (current) => ({ ...current, id }));
                        else event.currentTarget.value = region.id;
                      }}
                    />
                  </label>
                  <label className="block">
                    {t('stageAttachments.shape')}
                    <select
                      className="block w-full rounded border bg-background"
                      disabled={
                        disabled ||
                        !!region.alphaMask ||
                        !!region.polygon ||
                        !!region.highlight ||
                        !!region.sampleVisualAlpha
                      }
                      value={region.shape}
                      onChange={(event) => {
                        const shape = event.currentTarget.value as Region['shape'];
                        updateRegion(region.id, (current) => {
                          const {
                            rect,
                            minimum: _min,
                            maximum: _max,
                            polygon: _polygon,
                            ...rest
                          } = current;
                          if (shape === 'box') return { ...rest, ...defaultBox() };
                          return {
                            ...rest,
                            shape,
                            ...(shape === 'rect' ? { rect: rect ?? defaultRect(space) } : {}),
                          };
                        });
                      }}
                    >
                      <option value="bounds">{t('stageAttachments.bounds')}</option>
                      <option value="rect">
                        {t(world ? 'stageAttachments.plane' : 'stageAttachments.rectangle')}
                      </option>
                      {world && <option value="box">{t('stageAttachments.box')}</option>}
                      {!['bounds', 'rect', 'box'].includes(region.shape) && (
                        <option value={region.shape}>{region.shape}</option>
                      )}
                    </select>
                  </label>
                  {region.shape === 'box' && (
                    <>
                      <VectorFields
                        label={t('stageAttachments.minimum')}
                        value={region.minimum ?? [-0.5, -0.5, -0.5]}
                        disabled={disabled}
                        onChange={(minimum) =>
                          updateRegion(region.id, (current) => ({ ...current, minimum }))
                        }
                      />
                      <VectorFields
                        label={t('stageAttachments.maximum')}
                        value={region.maximum ?? [0.5, 0.5, 0.5]}
                        disabled={disabled}
                        onChange={(maximum) =>
                          updateRegion(region.id, (current) => ({ ...current, maximum }))
                        }
                      />
                    </>
                  )}
                  {region.shape === 'rect' && (
                    <RectFields
                      value={region.rect ?? defaultRect(space)}
                      disabled={disabled}
                      onChange={(rect) =>
                        updateRegion(region.id, (current) => ({ ...current, rect }))
                      }
                    />
                  )}
                  <button
                    type="button"
                    disabled={disabled}
                    className={buttonClass}
                    onClick={() =>
                      onChange((current) => ({
                        ...current,
                        inputRegions: current.inputRegions?.filter((item) => item.id !== region.id),
                      }))
                    }
                  >
                    {t('stageAttachments.removeRegion')}
                  </button>
                </div>
              ))}
              <button
                type="button"
                disabled={disabled}
                className={buttonClass}
                onClick={() =>
                  onChange((current) => ({
                    ...current,
                    inputRegions: [
                      ...(current.inputRegions ?? []),
                      {
                        id: uniqueSpatialId(
                          'region',
                          (current.inputRegions ?? []).map((r) => r.id),
                        ),
                        ...(world
                          ? defaultBox()
                          : { shape: 'rect' as const, rect: current.bounds ?? defaultRect(space) }),
                      },
                    ],
                  }))
                }
              >
                {t('stageAttachments.addRegion')}
              </button>
            </>
          )}
        </section>
      )}
      {showDrop && (
        <section className="space-y-2">
          {!sections && <h3 className="font-medium">{t('stageAttachments.drop')}</h3>}
          {!drop ? (
            <button
              type="button"
              disabled={disabled}
              className={buttonClass}
              onClick={() =>
                setDrop({
                  kind: world ? 'world-plane' : 'canvas-region',
                  bounds: node.bounds ?? defaultRect(space),
                })
              }
            >
              {t('stageAttachments.addDrop')}
            </button>
          ) : (
            <>
              <label className="block">
                {t('stageAttachments.shape')}
                <select
                  className="block w-full rounded border bg-background"
                  value={drop.kind}
                  disabled={disabled}
                  onChange={(event) => {
                    if (event.currentTarget.value === 'world-slots')
                      setDrop({
                        kind: 'world-slots',
                        slots: [{ anchor: { compositionInstances: [], terminal: nodePath } }],
                      });
                    else
                      setDrop({
                        kind: world ? 'world-plane' : 'canvas-region',
                        bounds: defaultRect(space),
                      });
                  }}
                >
                  {world ? (
                    <>
                      <option value="world-plane">{t('stageAttachments.dropPlane')}</option>
                      <option value="world-slots">{t('stageAttachments.dropSlots')}</option>
                    </>
                  ) : (
                    <option value="canvas-region">{t('stageAttachments.dropCanvas')}</option>
                  )}
                </select>
              </label>
              {drop.kind !== 'world-slots' ? (
                <>
                  <RectFields
                    value={drop.bounds}
                    disabled={disabled}
                    onChange={(bounds) => setDrop({ ...drop, bounds })}
                  />
                  <ImageField
                    label={t('stageAttachments.mask')}
                    project={project}
                    value={drop.mask?.$ref.id}
                    disabled={disabled || (drop.kind === 'canvas-region' && !!drop.polygon)}
                    onChange={(id) => {
                      const { mask: _mask, ...rest } = drop;
                      setDrop(id ? { ...rest, mask: imageRef(id) } : rest);
                    }}
                  />
                  {drop.kind === 'canvas-region' && (
                    <>
                      <ImageField
                        label={t('stageAttachments.depth')}
                        project={project}
                        value={drop.depthMask?.image.$ref.id}
                        disabled={disabled}
                        onChange={(id) => {
                          const { depthMask, ...rest } = drop;
                          setDrop(
                            id
                              ? {
                                  ...rest,
                                  depthMask: {
                                    minScale: 1,
                                    maxScale: 1,
                                    ...depthMask,
                                    image: imageRef(id),
                                  },
                                }
                              : rest,
                          );
                        }}
                      />
                      {drop.depthMask && (
                        <>
                          <NumberField
                            label={t('stageAttachments.minScale')}
                            value={drop.depthMask.minScale}
                            disabled={disabled}
                            onChange={(minScale) =>
                              setDrop({ ...drop, depthMask: { ...drop.depthMask!, minScale } })
                            }
                          />
                          <NumberField
                            label={t('stageAttachments.maxScale')}
                            value={drop.depthMask.maxScale}
                            disabled={disabled}
                            onChange={(maxScale) =>
                              setDrop({ ...drop, depthMask: { ...drop.depthMask!, maxScale } })
                            }
                          />
                        </>
                      )}
                    </>
                  )}
                </>
              ) : (
                <>
                  {drop.slots.map((slot, index) => (
                    <div key={index} className="space-y-1">
                      <label className="block">
                        {t('stageAttachments.slotAnchor')}
                        <select
                          disabled={disabled || slot.anchor.compositionInstances.length > 0}
                          value={slot.anchor.terminal.join('/')}
                          className="block w-full rounded border bg-background px-1"
                          onChange={(event) => {
                            const terminal = event.currentTarget.value.split('/');
                            setDrop({
                              ...drop,
                              slots: drop.slots.map((item, i) =>
                                i === index
                                  ? { ...item, anchor: { ...item.anchor, terminal } }
                                  : item,
                              ),
                            });
                          }}
                        >
                          <option value={slot.anchor.terminal.join('/')}>
                            {slot.anchor.terminal.join('/')}
                          </option>
                          {availablePaths.map((path) => (
                            <option key={path.join('/')} value={path.join('/')}>
                              {path.join('/')}
                            </option>
                          ))}
                        </select>
                      </label>
                      <NumberField
                        label={t('stageAttachments.slotRadius')}
                        value={slot.radius ?? 0}
                        disabled={disabled}
                        onChange={(radius) =>
                          setDrop({
                            ...drop,
                            slots: drop.slots.map((item, i) =>
                              i === index ? { ...item, radius } : item,
                            ),
                          })
                        }
                      />
                      <button
                        type="button"
                        disabled={disabled || drop.slots.length === 1}
                        className={buttonClass}
                        onClick={() =>
                          setDrop({ ...drop, slots: drop.slots.filter((_, i) => i !== index) })
                        }
                      >
                        {t('stageAttachments.removeSlot')}
                      </button>
                    </div>
                  ))}
                  <button
                    type="button"
                    disabled={disabled || !availablePaths.length}
                    className={buttonClass}
                    onClick={() => {
                      const terminal = availablePaths[0];
                      if (terminal)
                        setDrop({
                          ...drop,
                          slots: [
                            ...drop.slots,
                            { anchor: { compositionInstances: [], terminal } },
                          ],
                        });
                    }}
                  >
                    {t('stageAttachments.addSlot')}
                  </button>
                </>
              )}
              <button
                type="button"
                disabled={disabled}
                className={buttonClass}
                onClick={() => setDrop(undefined)}
              >
                {t('stageAttachments.removeDrop')}
              </button>
            </>
          )}
        </section>
      )}
    </div>
  );
}

type Light = NonNullable<StageNodeData['light']>;

function WorldLightingFields({
  node,
  project,
  disabled,
  showLight = true,
  showMesh = true,
  showModelShadows = true,
  onChange,
}: {
  node: StageNodeData;
  project: AuthoringProject;
  disabled: boolean;
  showLight?: boolean;
  showMesh?: boolean;
  showModelShadows?: boolean;
  onChange: <K extends 'light' | 'mesh' | 'model'>(field: K, value: StageNodeData[K]) => void;
}) {
  const { t } = useTranslation('workspace');
  const light = node.light;
  const setLight = (patch: Partial<Light>) => {
    if (light) onChange('light', { ...light, ...patch } as Light);
  };
  const number = (key: string, value: number) => (
    <NumberField
      key={key}
      label={t(`lighting.${key}`)}
      value={value}
      disabled={disabled}
      onChange={(next) => setLight({ [key]: next })}
    />
  );
  const color = (key: 'color' | 'skyColor' | 'groundColor', value: string) => (
    <label className="flex items-center justify-between gap-2">
      {t(`lighting.${key}`)}
      <input
        key={value}
        defaultValue={value}
        disabled={disabled}
        className="w-24 rounded border bg-background px-1"
        onBlur={(event) => {
          const next = event.currentTarget.value;
          if (next !== value) setLight({ [key]: next });
          event.currentTarget.value = value;
        }}
      />
    </label>
  );
  const toggle = (key: string, checked: boolean, update: (checked: boolean) => void) => (
    <label className="flex items-center gap-2">
      <input
        type="checkbox"
        checked={checked}
        disabled={disabled}
        onChange={(e) => update(e.currentTarget.checked)}
      />
      {t(`lighting.${key}`)}
    </label>
  );
  return (
    <section className="space-y-2">
      {showLight && (
        <>
          <label className="block">
            {t('lighting.kind')}
            <select
              className="block w-full rounded border bg-background"
              disabled={disabled}
              value={light?.kind ?? ''}
              onChange={(e) => {
                const kind = e.currentTarget.value;
                if (!kind) {
                  onChange('light', undefined);
                  return;
                }
                const next = spatialLightSchema.parse({
                  kind,
                  ...(light?.enabled !== undefined ? { enabled: light.enabled } : {}),
                  ...(light?.intensity !== undefined ? { intensity: light.intensity } : {}),
                  ...(light &&
                  light.kind === 'hemisphere' &&
                  kind !== 'hemisphere' &&
                  light.skyColor
                    ? { color: light.skyColor }
                    : light && light.kind !== 'hemisphere' && light.color
                      ? kind === 'hemisphere'
                        ? { skyColor: light.color }
                        : { color: light.color }
                      : {}),
                  ...(light &&
                  (light.kind === 'point' || light.kind === 'spot') &&
                  (kind === 'point' || kind === 'spot') &&
                  light.range !== undefined
                    ? { range: light.range }
                    : {}),
                });
                onChange('light', next);
              }}
            >
              <option value="">{t('lighting.none')}</option>
              {(['hemisphere', 'directional', 'point', 'spot'] as const).map((kind) => (
                <option key={kind} value={kind}>
                  {t(`lighting.${kind}`)}
                </option>
              ))}
            </select>
          </label>
          {light && (
            <>
              {toggle('enabled', light.enabled ?? true, (enabled) => setLight({ enabled }))}
              {light.kind === 'hemisphere' ? (
                <>
                  {color('skyColor', light.skyColor ?? '#ffffff')}
                  {color('groundColor', light.groundColor ?? light.skyColor ?? '#ffffff')}
                </>
              ) : (
                color('color', light.color ?? '#ffffff')
              )}
              {number('intensity', light.intensity ?? 1)}
              {(light.kind === 'point' || light.kind === 'spot') &&
                number('range', light.range ?? 10)}
              {light.kind === 'spot' && (
                <>
                  {number('innerConeAngleDeg', light.innerConeAngleDeg ?? 0)}
                  {number('outerConeAngleDeg', light.outerConeAngleDeg ?? 45)}
                </>
              )}
              {(light.kind === 'directional' || light.kind === 'spot') && (
                <details>
                  <summary>{t('lighting.castShadows')}</summary>
                  {toggle('castShadows', light.castShadows ?? false, (castShadows) =>
                    setLight({ castShadows }),
                  )}
                  {light.kind === 'directional' && number('shadowExtent', light.shadowExtent ?? 10)}
                  {number('shadowNear', light.shadowNear ?? 0.1)}
                  {light.kind === 'directional' && number('shadowFar', light.shadowFar ?? 40)}
                  <label className="flex items-center justify-between gap-2">
                    {t('lighting.shadowResolution')}
                    <select
                      value={light.shadowResolution ?? 1024}
                      disabled={disabled}
                      onChange={(e) =>
                        setLight({
                          shadowResolution: Number(e.currentTarget.value) as 512 | 1024 | 2048,
                        })
                      }
                    >
                      {[512, 1024, 2048].map((size) => (
                        <option key={size} value={size}>
                          {size}
                        </option>
                      ))}
                    </select>
                  </label>
                  {number('shadowBias', light.shadowBias ?? 0.001)}
                  {number('shadowNormalBias', light.shadowNormalBias ?? 0.02)}
                </details>
              )}
            </>
          )}
        </>
      )}
      {showMesh && node.mesh && (
        <>
          <label className="block">
            {t('lighting.material')}
            <select
              className="block w-full rounded border bg-background"
              disabled={disabled}
              value={node.mesh.materialApplication?.material?.$ref.id ?? ''}
              onChange={(e) => {
                const id = e.currentTarget.value;
                const { materialApplication: _, ...mesh } = node.mesh!;
                if (id) {
                  const { transparent: _transparent, ...rest } = mesh;
                  onChange('mesh', {
                    ...rest,
                    materialApplication: node.mesh!.materialApplication
                      ? {
                          ...node.mesh!.materialApplication,
                          material: { $ref: { collection: 'materials', id } },
                        }
                      : emptyMaterialApplication(id),
                  });
                } else onChange('mesh', mesh);
              }}
            >
              <option value="">{t('lighting.inherit')}</option>
              {Object.values(project.materials)
                .filter(
                  (record) => resolveMaterialData(project, record.id).data?.role === 'engine-3d',
                )
                .map((record) => (
                  <option key={record.id} value={record.id}>
                    {record.label}
                  </option>
                ))}
            </select>
          </label>
          {node.mesh.materialApplication && (
            <fieldset disabled={disabled} className="min-w-0">
              <MaterialApplicationEditor
                project={project}
                value={node.mesh.materialApplication}
                expectedRole="engine-3d"
                hideMaterialSelector
                overrideLabel="Mesh override"
                onChange={(application) => {
                  if (!disabled && application)
                    onChange('mesh', { ...node.mesh!, materialApplication: application });
                }}
              />
            </fieldset>
          )}
          {toggle('castShadows', node.mesh.castShadows ?? true, (castShadows) =>
            onChange('mesh', { ...node.mesh!, castShadows }),
          )}
          {toggle('receiveShadows', node.mesh.receiveShadows ?? true, (receiveShadows) =>
            onChange('mesh', { ...node.mesh!, receiveShadows }),
          )}
        </>
      )}
      {showModelShadows && node.model && (
        <>
          {toggle('castShadows', node.model.castShadows ?? true, (castShadows) =>
            onChange('model', { ...node.model!, castShadows }),
          )}
          {toggle('receiveShadows', node.model.receiveShadows ?? true, (receiveShadows) =>
            onChange('model', { ...node.model!, receiveShadows }),
          )}
        </>
      )}
    </section>
  );
}
