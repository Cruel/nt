import { useTranslation } from 'react-i18next';
import { Plus, X } from 'lucide-react';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import type { StageData, StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { uniqueSpatialId } from './spatial-record-editing';
import { ScrubNumberField } from './inspector/ScrubNumberField';
import { VecField } from './inspector/VecField';

type Region = NonNullable<StageNodeData['inputRegions']>[number];
type Drop = NonNullable<StageNodeData['dropSurface']>;
type Rect = { x: number; y: number; width: number; height: number };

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
    <div className="grid grid-cols-2 gap-1">
      {(['x', 'y', 'width', 'height'] as const).map((key) => (
        <ScrubNumberField
          key={key}
          label={t(`stageAttachments.${key}`)}
          ariaLabel={t(`stageAttachments.${key}`)}
          value={value[key]}
          disabled={disabled}
          onCommit={(next) => onChange({ ...value, [key]: next })}
        />
      ))}
    </div>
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
  const images = Object.values(project.assets).filter((asset) => asset.data.kind === 'image');
  return (
    <div className="space-y-1">
      <span className="block text-[11px] text-muted-foreground">{label}</span>
      <Select
        items={images.map(({ id, label }) => ({ value: id, label }))}
        value={value ?? null}
        placeholderItem={t('stageAttachments.noMask')}
        disabled={disabled}
        onValueChange={(next) => onChange(next || undefined)}
      >
        <SelectTrigger size="sm" aria-label={label} className="w-full">
          <SelectValue />
        </SelectTrigger>
        <SelectContent>
          {images.map((asset) => (
            <SelectItem key={asset.id} value={asset.id}>
              {asset.label}
            </SelectItem>
          ))}
        </SelectContent>
      </Select>
    </div>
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

export type StageAttachmentSectionKind = 'inputRegions' | 'dropSurface';

export function StageAttachmentInspector({
  node,
  nodePath,
  roots,
  space,
  project,
  disabled,
  onChange,
  sections,
}: {
  node: StageNodeData;
  nodePath: string[];
  roots: StageNodeData[];
  space: StageData['space'];
  project: AuthoringProject;
  disabled: boolean;
  onChange: (edit: (current: StageNodeData) => StageNodeData) => void;
  sections?: readonly StageAttachmentSectionKind[];
}) {
  const { t } = useTranslation('workspace');
  const world = space === 'world-3d';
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
  return (
    <div className={sections ? 'space-y-2 text-xs' : 'mt-4 space-y-4 text-xs'}>
      {showRegions && (
        <div className="space-y-2">
          {!sections && <h3 className="font-medium">{t('stageAttachments.regions')}</h3>}
          {node.inputRegion ? (
            <p className="text-muted-foreground">{t('stageAttachments.legacy')}</p>
          ) : (
            <>
              {regions.map((region) => {
                const shapeLocked =
                  disabled ||
                  !!region.alphaMask ||
                  !!region.polygon ||
                  !!region.highlight ||
                  !!region.sampleVisualAlpha;
                return (
                  <div
                    key={region.id}
                    className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0"
                  >
                    <div className="flex items-end gap-1">
                      <label className="min-w-0 flex-1 space-y-1">
                        <span className="block text-[11px] text-muted-foreground">
                          {t('stageAttachments.regionId')}
                        </span>
                        <Input
                          key={region.id}
                          defaultValue={region.id}
                          disabled={disabled}
                          className="h-6 font-mono text-xs"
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
                      <Button
                        type="button"
                        size="icon-xs"
                        variant="ghost"
                        disabled={disabled}
                        aria-label={t('stageAttachments.removeRegion')}
                        title={t('stageAttachments.removeRegion')}
                        onClick={() =>
                          onChange((current) => ({
                            ...current,
                            inputRegions: current.inputRegions?.filter(
                              (item) => item.id !== region.id,
                            ),
                          }))
                        }
                      >
                        <X className="size-3" aria-hidden="true" />
                      </Button>
                    </div>
                    <div className="space-y-1">
                      <span className="block text-[11px] text-muted-foreground">
                        {t('stageAttachments.shape')}
                      </span>
                      <Select
                        items={[
                          { value: 'bounds', label: t('stageAttachments.bounds') },
                          {
                            value: 'rect',
                            label: t(
                              world ? 'stageAttachments.plane' : 'stageAttachments.rectangle',
                            ),
                          },
                          ...(world ? [{ value: 'box', label: t('stageAttachments.box') }] : []),
                          ...(['bounds', 'rect', 'box'].includes(region.shape)
                            ? []
                            : [{ value: region.shape, label: region.shape }]),
                        ]}
                        value={region.shape}
                        disabled={shapeLocked}
                        onValueChange={(next) => {
                          if (!next) return;
                          const shape = next as Region['shape'];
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
                        <SelectTrigger
                          size="sm"
                          aria-label={t('stageAttachments.shape')}
                          className="w-full"
                        >
                          <SelectValue />
                        </SelectTrigger>
                        <SelectContent>
                          <SelectItem value="bounds">{t('stageAttachments.bounds')}</SelectItem>
                          <SelectItem value="rect">
                            {t(world ? 'stageAttachments.plane' : 'stageAttachments.rectangle')}
                          </SelectItem>
                          {world && (
                            <SelectItem value="box">{t('stageAttachments.box')}</SelectItem>
                          )}
                          {!['bounds', 'rect', 'box'].includes(region.shape) && (
                            <SelectItem value={region.shape}>{region.shape}</SelectItem>
                          )}
                        </SelectContent>
                      </Select>
                    </div>
                    {region.shape === 'box' && (
                      <div className="space-y-1.5">
                        <VecField
                          label={t('stageAttachments.minimum')}
                          dimensions={3}
                          value={region.minimum ?? [-0.5, -0.5, -0.5]}
                          disabled={disabled}
                          onCommit={(minimum) =>
                            updateRegion(region.id, (current) => ({ ...current, minimum }))
                          }
                        />
                        <VecField
                          label={t('stageAttachments.maximum')}
                          dimensions={3}
                          value={region.maximum ?? [0.5, 0.5, 0.5]}
                          disabled={disabled}
                          onCommit={(maximum) =>
                            updateRegion(region.id, (current) => ({ ...current, maximum }))
                          }
                        />
                      </div>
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
                  </div>
                );
              })}
              <Button
                type="button"
                size="xs"
                variant="outline"
                className="w-full"
                disabled={disabled}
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
                <Plus className="size-3" aria-hidden="true" />
                {t('stageAttachments.addRegion')}
              </Button>
            </>
          )}
        </div>
      )}
      {showDrop && (
        <div className="space-y-2">
          {!sections && <h3 className="font-medium">{t('stageAttachments.drop')}</h3>}
          {!drop ? (
            <Button
              type="button"
              size="xs"
              variant="outline"
              className="w-full"
              disabled={disabled}
              onClick={() =>
                setDrop({
                  kind: world ? 'world-plane' : 'canvas-region',
                  bounds: node.bounds ?? defaultRect(space),
                })
              }
            >
              <Plus className="size-3" aria-hidden="true" />
              {t('stageAttachments.addDrop')}
            </Button>
          ) : (
            <>
              <div className="space-y-1">
                <span className="block text-[11px] text-muted-foreground">
                  {t('stageAttachments.shape')}
                </span>
                <Select
                  items={
                    world
                      ? [
                          { value: 'world-plane', label: t('stageAttachments.dropPlane') },
                          { value: 'world-slots', label: t('stageAttachments.dropSlots') },
                        ]
                      : [{ value: 'canvas-region', label: t('stageAttachments.dropCanvas') }]
                  }
                  value={drop.kind}
                  disabled={disabled}
                  onValueChange={(next) => {
                    if (!next) return;
                    if (next === 'world-slots')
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
                  <SelectTrigger
                    size="sm"
                    aria-label={t('stageAttachments.shape')}
                    className="w-full"
                  >
                    <SelectValue />
                  </SelectTrigger>
                  <SelectContent>
                    {world ? (
                      <>
                        <SelectItem value="world-plane">
                          {t('stageAttachments.dropPlane')}
                        </SelectItem>
                        <SelectItem value="world-slots">
                          {t('stageAttachments.dropSlots')}
                        </SelectItem>
                      </>
                    ) : (
                      <SelectItem value="canvas-region">
                        {t('stageAttachments.dropCanvas')}
                      </SelectItem>
                    )}
                  </SelectContent>
                </Select>
              </div>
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
                        <div className="grid grid-cols-2 gap-1">
                          <ScrubNumberField
                            label={t('stageAttachments.minScale')}
                            ariaLabel={t('stageAttachments.minScale')}
                            value={drop.depthMask.minScale}
                            disabled={disabled}
                            onCommit={(minScale) =>
                              setDrop({ ...drop, depthMask: { ...drop.depthMask!, minScale } })
                            }
                          />
                          <ScrubNumberField
                            label={t('stageAttachments.maxScale')}
                            ariaLabel={t('stageAttachments.maxScale')}
                            value={drop.depthMask.maxScale}
                            disabled={disabled}
                            onCommit={(maxScale) =>
                              setDrop({ ...drop, depthMask: { ...drop.depthMask!, maxScale } })
                            }
                          />
                        </div>
                      )}
                    </>
                  )}
                </>
              ) : (
                <>
                  {drop.slots.map((slot, index) => {
                    const currentPath = slot.anchor.terminal.join('/');
                    return (
                      <div
                        key={index}
                        className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0"
                      >
                        <div className="flex items-end gap-1">
                          <div className="min-w-0 flex-1 space-y-1">
                            <span className="block text-[11px] text-muted-foreground">
                              {t('stageAttachments.slotAnchor')}
                            </span>
                            <Select
                              items={[
                                currentPath,
                                ...availablePaths.map((path) => path.join('/')),
                              ].map((value) => ({ value, label: value }))}
                              disabled={disabled || slot.anchor.compositionInstances.length > 0}
                              value={currentPath}
                              onValueChange={(next) => {
                                if (!next) return;
                                const terminal = next.split('/');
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
                              <SelectTrigger
                                size="sm"
                                aria-label={t('stageAttachments.slotAnchor')}
                                className="w-full"
                              >
                                <SelectValue />
                              </SelectTrigger>
                              <SelectContent>
                                <SelectItem value={currentPath}>{currentPath}</SelectItem>
                                {availablePaths.map((path) => (
                                  <SelectItem key={path.join('/')} value={path.join('/')}>
                                    {path.join('/')}
                                  </SelectItem>
                                ))}
                              </SelectContent>
                            </Select>
                          </div>
                          <Button
                            type="button"
                            size="icon-xs"
                            variant="ghost"
                            disabled={disabled || drop.slots.length === 1}
                            aria-label={t('stageAttachments.removeSlot')}
                            title={t('stageAttachments.removeSlot')}
                            onClick={() =>
                              setDrop({
                                ...drop,
                                slots: drop.slots.filter((_, i) => i !== index),
                              })
                            }
                          >
                            <X className="size-3" aria-hidden="true" />
                          </Button>
                        </div>
                        <ScrubNumberField
                          label={t('stageAttachments.slotRadius')}
                          ariaLabel={t('stageAttachments.slotRadius')}
                          value={slot.radius ?? 0}
                          min={0}
                          disabled={disabled}
                          onCommit={(radius) =>
                            setDrop({
                              ...drop,
                              slots: drop.slots.map((item, i) =>
                                i === index ? { ...item, radius } : item,
                              ),
                            })
                          }
                        />
                      </div>
                    );
                  })}
                  <Button
                    type="button"
                    size="xs"
                    variant="outline"
                    className="w-full"
                    disabled={disabled || !availablePaths.length}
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
                    <Plus className="size-3" aria-hidden="true" />
                    {t('stageAttachments.addSlot')}
                  </Button>
                </>
              )}
              {!sections && (
                <Button
                  type="button"
                  size="xs"
                  variant="outline"
                  disabled={disabled}
                  onClick={() => setDrop(undefined)}
                >
                  {t('stageAttachments.removeDrop')}
                </Button>
              )}
            </>
          )}
        </div>
      )}
    </div>
  );
}
