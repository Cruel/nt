import { addAmbientEntry, ambientTrackOptions } from '../ambient-motion-editing';
import { useMemo, useState } from 'react';
import { useTranslation } from 'react-i18next';
import {
  BrickWall,
  Activity,
  Blend,
  Box,
  Camera,
  Code2,
  Component,
  Cuboid,
  Film,
  Hand,
  Image,
  Layers,
  LayoutGrid,
  Monitor,
  Plus,
  SquareDashedMousePointer,
  Sun,
  Sparkles,
  Type,
  Volume2,
  Waves,
} from 'lucide-react';
import { Button } from '@/components/ui/button';
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogHeader,
  DialogTitle,
} from '@/components/ui/dialog';
import { Popover, PopoverContent, PopoverTrigger } from '@/components/ui/popover';
import { SearchInput } from '@/components/ui/search-input';
import { Separator } from '@/components/ui/separator';
import { emptyMaterialApplication } from '../../../../shared/project-schema/authoring-material-applications';
import { materialRole } from '../../../../shared/project-schema/authoring-materials';
import { materialPresets } from '../../../../shared/project-schema/authoring-material-presets';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import {
  attachmentTargetMissing,
  type StageNodeAttachmentId,
} from '../../../../shared/project-schema/stage-node-attachments';
import {
  attachmentAutoPairRequirements,
  availableStageNodeAttachments,
  SIMULATION_STARTER_PRESETS,
  uniqueSpatialId,
  type GpuAttachmentSpec,
} from '../spatial-record-editing';
import { stageNodeGridMeshRules } from '../../../../shared/project-schema/stage-node-attachment-registry.generated';
import { defaultColliderShape } from './StageColliderInspector';
import { canvasSubtreeBounds } from '../canvas-subtree-bounds';
import type { StageNodePresetId, StageSpace } from '../stage-node-presets';
import { StageNodeRecordPickerDialog } from '../StageAddNodeMenu';

const ATTACHMENT_ICON: Record<StageNodeAttachmentId, typeof Box> = {
  visual: Image,
  mesh: Box,
  model: Cuboid,
  text: Type,
  camera: Camera,
  light: Sun,
  layoutSurface: Monitor,
  canvasLayout: LayoutGrid,
  composition: Component,
  inputRegions: SquareDashedMousePointer,
  colliders: BrickWall,
  dropSurface: Hand,
  controller: Code2,
  reactiveDrivers: Activity,
  motion: Film,
  flatten: Layers,
  compositing: Blend,
  deformation: Waves,
  audioSource: Volume2,
  simulationSurface: Waves,
  particleEmitter: Sparkles,
};

const ATTACHMENT_LABEL_KEY: Record<StageNodeAttachmentId, string> = {
  visual: 'stageInspector.attachments.visual',
  mesh: 'stageInspector.attachments.mesh',
  model: 'stageInspector.attachments.model',
  text: 'stageInspector.attachments.text',
  camera: 'stageInspector.attachments.camera',
  light: 'stageInspector.attachments.light',
  layoutSurface: 'stageInspector.attachments.layoutSurface',
  canvasLayout: 'stageInspector.attachments.canvasLayout',
  composition: 'stageInspector.attachments.composition',
  inputRegions: 'stageInspector.attachments.inputRegions',
  colliders: 'stageInspector.attachments.colliders',
  dropSurface: 'stageInspector.attachments.dropSurface',
  controller: 'stageInspector.attachments.controller',
  reactiveDrivers: 'stageInspector.attachments.reactiveDrivers',
  motion: 'stageInspector.attachments.motion',
  flatten: 'stageInspector.attachments.flatten',
  compositing: 'stageInspector.attachments.compositing',
  deformation: 'stageInspector.attachments.deformation',
  audioSource: 'stageInspector.attachments.audioSource',
  simulationSurface: 'stageInspector.attachments.simulationSurface',
  particleEmitter: 'stageInspector.attachments.particleEmitter',
};

function collectLayoutSurfaceIds(
  nodes: readonly StageNodeData[],
  out = new Set<string>(),
): Set<string> {
  for (const node of nodes) {
    if (node.layoutSurface?.surface) out.add(node.layoutSurface.surface);
    if (node.children?.length) collectLayoutSurfaceIds(node.children, out);
  }
  return out;
}

export interface AddAttachmentPopoverProps {
  collection: 'stages' | 'compositions';
  recordId: string;
  space: StageSpace;
  node: StageNodeData;
  allNodes: readonly StageNodeData[];
  inlineTracks: readonly { id: string }[];
  project: AuthoringProject | null | undefined;
  disabled: boolean;
  onAddPatch: (patch: Partial<StageNodeData>, label: string) => Promise<boolean>;
  onAddGpuAttachment: (spec: GpuAttachmentSpec, label: string) => Promise<boolean>;
}

type RecordPickerAttachment = {
  attachmentId: 'model' | 'composition' | 'layoutSurface' | 'canvasLayout';
  presetId: StageNodePresetId;
};

type CustomPickerKind = 'controller' | 'motion';

export function AddAttachmentPopover({
  collection,
  recordId,
  space,
  node,
  allNodes,
  inlineTracks,
  project,
  disabled,
  onAddPatch,
  onAddGpuAttachment,
}: AddAttachmentPopoverProps) {
  const { t } = useTranslation('workspace');
  const [open, setOpen] = useState(false);
  const [recordPicker, setRecordPicker] = useState<RecordPickerAttachment | null>(null);
  const [customPicker, setCustomPicker] = useState<CustomPickerKind | null>(null);
  const [customQuery, setCustomQuery] = useState('');
  const [simulationStarterOpen, setSimulationStarterOpen] = useState(false);

  const available = useMemo(() => availableStageNodeAttachments(space, node), [space, node]);
  const [firstSimulationMaterial, firstProcessMaterial, firstDrawMaterial] = useMemo(
    () =>
      (['simulation', 'particle-process', 'particle-draw'] as const).map(
        (role) =>
          project &&
          Object.values(project.materials)
            .filter((material) => materialRole(project, material.id) === role)
            .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id))[0]?.id,
      ),
    [project],
  );

  const scriptOptions = useMemo(() => {
    if (!project) return [];
    return Object.values(project.scripts)
      .map((record) => ({ id: record.id, label: record.label || record.id }))
      .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id));
  }, [project]);

  const trackOptions = useMemo(
    () => ambientTrackOptions(project, inlineTracks),
    [project, inlineTracks],
  );

  // An Audio Source needs an Asset from the start. The Inspector can then pick another.
  const firstAudioAsset = useMemo(
    () =>
      Object.values(project?.assets ?? {})
        .filter((record) => record.data.kind === 'audio')
        .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id))[0]?.id,
    [project],
  );

  if (available.common.length === 0 && available.advanced.length === 0) {
    return null;
  }

  const buildSelfContainedPatch = (id: StageNodeAttachmentId): Partial<StageNodeData> | null => {
    const world = space === 'world-3d';
    switch (id) {
      case 'visual':
        return {
          visualColor: '#5b8def',
          ...(node.bounds
            ? {}
            : {
                bounds: world
                  ? { x: -0.5, y: -0.5, width: 1, height: 1 }
                  : { x: -128, y: -128, width: 256, height: 256 },
              }),
        };
      case 'mesh':
        return { mesh: { primitive: 'box', size: [1, 1, 1] } };
      case 'text':
        return {
          text: {
            content: { markup: 'plain', source: { kind: 'inline', text: 'Text' } },
            bounds: world
              ? { x: -1, y: -0.375, width: 2, height: 0.75 }
              : { x: -128, y: -48, width: 256, height: 96 },
          },
        };
      case 'camera':
        return {
          camera: world
            ? { projection: 'perspective-3d', fovDeg: 45, near: 0.1, far: 1000 }
            : { projection: 'canvas-2d', zoom: 1 },
        };
      case 'light':
        return { light: { kind: 'point', color: '#ffffff', intensity: 2, range: 10 } };
      case 'inputRegions': {
        const existing = node.inputRegions ?? [];
        const regionId = uniqueSpatialId(
          'region',
          existing.map((r) => r.id),
        );
        const mustBeRectangular = Boolean(node.layoutSurface);
        const nextRegion =
          world && !mustBeRectangular
            ? {
                id: regionId,
                shape: 'box' as const,
                minimum: [-0.5, -0.5, -0.5] as [number, number, number],
                maximum: [0.5, 0.5, 0.5] as [number, number, number],
              }
            : {
                id: regionId,
                shape: 'rect' as const,
                rect:
                  node.bounds ??
                  (world
                    ? { x: -0.5, y: -0.5, width: 1, height: 1 }
                    : { x: 0, y: 0, width: 100, height: 100 }),
              };
        return { inputRegions: [...existing, nextRegion] };
      }
      case 'colliders':
        return {
          colliders: [
            ...(node.colliders ?? []),
            {
              id: uniqueSpatialId(
                'collider',
                (node.colliders ?? []).map((item) => item.id),
              ),
              shape: defaultColliderShape(world ? 'box' : 'rectangle', world),
            },
          ],
        };
      case 'dropSurface':
        return {
          dropSurface: {
            kind: world ? 'world-plane' : 'canvas-region',
            bounds:
              node.bounds ??
              (world
                ? { x: -0.5, y: -0.5, width: 1, height: 1 }
                : { x: 0, y: 0, width: 100, height: 100 }),
          },
        };
      case 'reactiveDrivers':
        return {
          reactiveDrivers: [
            ...(node.reactiveDrivers ?? []),
            {
              type: 'pointer-parallax',
              property: 'position',
              axisScale: world ? [0.1, 0.1, 0] : [10, 10, 0],
              maxOffset: world ? 0.5 : 32,
            },
          ],
        };
      case 'flatten':
        return { flatten: true };
      case 'compositing':
        // An empty Canvas container has no output to change, so it starts with a child clip.
        return {
          compositing: attachmentTargetMissing('compositing', { ...node, compositing: {} })
            ? { clip: node.bounds ?? { x: 0, y: 0, width: 100, height: 100 } }
            : {},
        };
      case 'deformation':
        return {
          deformation: { kind: 'sway', amplitude: world ? 0.1 : 10 },
          gridMesh: node.gridMesh ?? { ...stageNodeGridMeshRules.suggested[1] },
          ...(node.flatten && !node.flattenBounds
            ? {
                flattenBounds: canvasSubtreeBounds(node, project) ?? {
                  x: 0,
                  y: 0,
                  width: 100,
                  height: 100,
                },
              }
            : {}),
        };
      case 'simulationSurface':
        return firstSimulationMaterial
          ? {
              simulationSurface: {
                material: emptyMaterialApplication(firstSimulationMaterial),
                resolution: { width: 256, height: 256 },
              },
            }
          : null;
      case 'particleEmitter':
        return firstProcessMaterial && firstDrawMaterial
          ? {
              particleEmitter: {
                processMaterial: emptyMaterialApplication(firstProcessMaterial),
                drawMaterial: emptyMaterialApplication(firstDrawMaterial),
              },
            }
          : null;
      case 'audioSource':
        return firstAudioAsset
          ? {
              audioSource: {
                asset: { $ref: { collection: 'assets', id: firstAudioAsset } },
                playback: 'loop',
              },
            }
          : null;
      default:
        return null;
    }
  };

  const handleSelectAttachment = (id: StageNodeAttachmentId) => {
    setOpen(false);
    if (id === 'model') {
      setRecordPicker({ attachmentId: 'model', presetId: 'model' });
      return;
    }
    if (id === 'composition') {
      setRecordPicker({ attachmentId: 'composition', presetId: 'composition' });
      return;
    }
    if (id === 'layoutSurface') {
      setRecordPicker({ attachmentId: 'layoutSurface', presetId: 'layout-panel-3d' });
      return;
    }
    if (id === 'canvasLayout') {
      setRecordPicker({ attachmentId: 'canvasLayout', presetId: 'canvas-layout' });
      return;
    }
    if (id === 'controller' || id === 'motion') {
      setCustomQuery('');
      setCustomPicker(id);
      return;
    }
    if (id === 'simulationSurface' && !firstSimulationMaterial) {
      setSimulationStarterOpen(true);
      return;
    }
    if (id === 'particleEmitter' && !(firstProcessMaterial && firstDrawMaterial)) {
      void onAddGpuAttachment(
        { kind: 'particleEmitter' },
        t('stageInspector.commands.addAttachment', { name: t(ATTACHMENT_LABEL_KEY[id]) }),
      );
      return;
    }
    const patch = buildSelfContainedPatch(id);
    if (!patch) return;
    void onAddPatch(
      patch,
      t('stageInspector.commands.addAttachment', { name: t(ATTACHMENT_LABEL_KEY[id]) }),
    );
  };

  const handleRecordPick = (referenceId: string) => {
    const picker = recordPicker;
    setRecordPicker(null);
    if (!picker) return;
    let patch: Partial<StageNodeData>;
    if (picker.attachmentId === 'model') {
      patch = { model: { asset: { $ref: { collection: 'assets', id: referenceId } } } };
    } else if (picker.attachmentId === 'composition') {
      patch = { composition: { $ref: { collection: 'compositions', id: referenceId } } };
    } else if (picker.attachmentId === 'canvasLayout') {
      patch = {
        ...(node.bounds ? {} : { bounds: { x: -240, y: -135, width: 480, height: 270 } }),
        canvasLayout: {
          layout: { $ref: { collection: 'layouts', id: referenceId } },
          mode: 'bounds',
        },
      };
    } else {
      const autoPair = attachmentAutoPairRequirements('layoutSurface', node);
      const surface = uniqueSpatialId(node.id, [...collectLayoutSurfaceIds(allNodes)]);
      patch = {
        ...(autoPair.includes('mesh') ? { mesh: { primitive: 'plane', size: [1, 1, 1] } } : {}),
        layoutSurface: {
          layout: { $ref: { collection: 'layouts', id: referenceId } },
          surface,
          width: 512,
          height: 512,
        },
      };
    }
    void onAddPatch(
      patch,
      t('stageInspector.commands.addAttachment', {
        name: t(ATTACHMENT_LABEL_KEY[picker.attachmentId]),
      }),
    );
  };

  const renderAttachmentButton = (id: StageNodeAttachmentId) => {
    const Icon = ATTACHMENT_ICON[id];
    const autoPair = attachmentAutoPairRequirements(id, node);
    const unavailableReason =
      id === 'audioSource' && !firstAudioAsset
        ? t('stageInspector.audioSource.noAssets')
        : undefined;
    const requiresProject = (id === 'simulationSurface' || id === 'particleEmitter') && !project;
    return (
      <button
        key={id}
        type="button"
        disabled={Boolean(unavailableReason) || requiresProject}
        title={unavailableReason}
        onClick={() => handleSelectAttachment(id)}
        className="flex w-full items-center gap-2 rounded px-2 py-1 text-left text-xs transition-colors hover:bg-accent hover:text-accent-foreground disabled:opacity-50"
      >
        <Icon className="size-3.5 shrink-0 text-muted-foreground" aria-hidden="true" />
        <span className="min-w-0 flex-1 truncate">{t(ATTACHMENT_LABEL_KEY[id])}</span>
        {autoPair.includes('mesh') ? (
          <span className="shrink-0 text-[10px] text-muted-foreground">
            {t('stageInspector.addAttachmentAutoPlane')}
          </span>
        ) : null}
      </button>
    );
  };

  const normalizedCustomQuery = customQuery.trim().toLowerCase();
  const filteredScripts = scriptOptions.filter(
    (item) =>
      !normalizedCustomQuery ||
      item.label.toLowerCase().includes(normalizedCustomQuery) ||
      item.id.toLowerCase().includes(normalizedCustomQuery),
  );
  const filteredTracks = trackOptions.filter(
    (item) =>
      !normalizedCustomQuery ||
      item.label.toLowerCase().includes(normalizedCustomQuery) ||
      item.id.toLowerCase().includes(normalizedCustomQuery),
  );

  return (
    <>
      <Popover open={open} onOpenChange={setOpen}>
        <PopoverTrigger
          render={
            <Button
              type="button"
              size="xs"
              variant="outline"
              disabled={disabled}
              className="w-full justify-center gap-1"
            />
          }
        >
          <Plus className="size-3.5" aria-hidden="true" />
          <span>{t('stageInspector.addAttachment')}</span>
        </PopoverTrigger>
        <PopoverContent
          side="top"
          align="center"
          className="w-60 p-1.5"
          aria-label={t('stageInspector.addAttachmentMenu')}
        >
          <div className="max-h-72 space-y-1 overflow-y-auto">
            {available.common.length > 0 ? (
              <div>
                <div className="px-2 py-1 text-[10px] font-semibold uppercase tracking-wide text-muted-foreground">
                  {t('stageInspector.attachmentGroup.common')}
                </div>
                <div className="space-y-0.5">{available.common.map(renderAttachmentButton)}</div>
              </div>
            ) : null}
            {available.common.length > 0 && available.advanced.length > 0 ? (
              <Separator className="my-1" />
            ) : null}
            {available.advanced.length > 0 ? (
              <div>
                <div className="px-2 py-1 text-[10px] font-semibold uppercase tracking-wide text-muted-foreground">
                  {t('stageInspector.attachmentGroup.advanced')}
                </div>
                <div className="space-y-0.5">{available.advanced.map(renderAttachmentButton)}</div>
              </div>
            ) : null}
          </div>
        </PopoverContent>
      </Popover>

      <StageNodeRecordPickerDialog
        open={Boolean(recordPicker)}
        presetId={recordPicker?.presetId ?? null}
        project={project}
        owner={{ collection, recordId }}
        onOpenChange={(nextOpen) => {
          if (!nextOpen) setRecordPicker(null);
        }}
        onPick={handleRecordPick}
      />

      <Dialog open={simulationStarterOpen} onOpenChange={setSimulationStarterOpen}>
        <DialogContent className="sm:max-w-sm">
          <DialogHeader>
            <DialogTitle>{t('simulationSurface.starterPicker.title')}</DialogTitle>
            <DialogDescription>
              {t('simulationSurface.starterPicker.description')}
            </DialogDescription>
          </DialogHeader>
          <div className="space-y-0.5">
            {SIMULATION_STARTER_PRESETS.map((preset) => (
              <button
                key={preset}
                type="button"
                onClick={() => {
                  setSimulationStarterOpen(false);
                  void onAddGpuAttachment(
                    { kind: 'simulationSurface', preset },
                    t('stageInspector.commands.addAttachment', {
                      name: t(ATTACHMENT_LABEL_KEY.simulationSurface),
                    }),
                  );
                }}
                className="flex w-full items-center justify-between rounded px-2 py-1.5 text-left text-xs hover:bg-accent hover:text-accent-foreground"
              >
                <span className="truncate font-medium">{materialPresets[preset].label}</span>
                <span className="shrink-0 font-mono text-[10px] text-muted-foreground">
                  {preset}
                </span>
              </button>
            ))}
          </div>
        </DialogContent>
      </Dialog>

      <Dialog
        open={Boolean(customPicker)}
        onOpenChange={(nextOpen) => {
          if (!nextOpen) setCustomPicker(null);
        }}
      >
        <DialogContent className="sm:max-w-sm">
          <DialogHeader>
            <DialogTitle>
              {customPicker === 'controller'
                ? t('stageInspector.picker.selectScriptTitle')
                : t('stageInspector.picker.selectTrackTitle')}
            </DialogTitle>
            <DialogDescription>
              {customPicker === 'controller'
                ? t('stageInspector.picker.selectScriptDescription')
                : t('stageInspector.picker.selectTrackDescription')}
            </DialogDescription>
          </DialogHeader>
          <SearchInput
            value={customQuery}
            onValueChange={setCustomQuery}
            placeholder={t('stageTree.picker.searchPlaceholder')}
            aria-label={t('stageTree.picker.searchPlaceholder')}
            inputClassName="h-7 text-xs"
          />
          {customPicker === 'controller' ? (
            filteredScripts.length === 0 ? (
              <p className="py-4 text-center text-xs text-muted-foreground">
                {t('stageInspector.picker.emptyScripts')}
              </p>
            ) : (
              <div className="max-h-56 space-y-0.5 overflow-y-auto">
                {filteredScripts.map((script) => (
                  <button
                    key={script.id}
                    type="button"
                    onClick={() => {
                      setCustomPicker(null);
                      void onAddPatch(
                        {
                          controller: {
                            script: { $ref: { collection: 'scripts', id: script.id } },
                          },
                        },
                        t('stageInspector.commands.addAttachment', {
                          name: t('stageInspector.attachments.controller'),
                        }),
                      );
                    }}
                    className="flex w-full items-center justify-between rounded px-2 py-1.5 text-left text-xs hover:bg-accent hover:text-accent-foreground"
                  >
                    <span className="truncate font-medium">{script.label}</span>
                    <span className="shrink-0 font-mono text-[10px] text-muted-foreground">
                      {script.id}
                    </span>
                  </button>
                ))}
              </div>
            )
          ) : filteredTracks.length === 0 ? (
            <p className="py-4 text-center text-xs text-muted-foreground">
              {t('stageInspector.picker.emptyTracks')}
            </p>
          ) : (
            <div className="max-h-56 space-y-0.5 overflow-y-auto">
              {filteredTracks.map((option) => (
                <button
                  key={option.key}
                  type="button"
                  onClick={() => {
                    setCustomPicker(null);
                    void onAddPatch(
                      {
                        motion: addAmbientEntry(node.motion ?? [], option),
                      },
                      t('stageInspector.commands.addAttachment', {
                        name: t('stageInspector.attachments.motion'),
                      }),
                    );
                  }}
                  className="flex w-full items-center justify-between rounded px-2 py-1.5 text-left text-xs hover:bg-accent hover:text-accent-foreground"
                >
                  <span className="truncate font-medium">{option.label}</span>
                  <span className="shrink-0 font-mono text-[10px] text-muted-foreground">
                    {option.id}
                  </span>
                </button>
              ))}
            </div>
          )}
        </DialogContent>
      </Dialog>
    </>
  );
}
