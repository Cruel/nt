import { Group, Panel } from 'react-resizable-panels';
import { useStageEditorLayout } from './useStageEditorLayout';
import { PanelResizeSeparator } from '@/components/resize-separator';
import {
  BrickWall,
  Blend,
  Activity,
  Box,
  Camera,
  ChevronDown,
  ChevronUp,
  Code2,
  Component,
  Cuboid,
  Film,
  Hand,
  Image,
  LayoutGrid,
  Monitor,
  Play,
  Square,
  SquareDashedMousePointer,
  Sun,
  Type,
  Volume2,
  Sparkles,
  Waves,
  X,
} from 'lucide-react';
import { Button } from '@/components/ui/button';
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from '@/components/ui/dialog';
import {
  StageNodePickerContext,
  addressFromPath,
  type StageNodeAddress,
} from './StageNodeSelector';
import { useCallback, useEffect, useMemo, useRef, useState, type ReactNode } from 'react';
import { useTranslation } from 'react-i18next';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import {
  previewStageVisibility,
  useStageTransientScrub,
  type StageTransientScrubIdentity,
} from '@/preview/use-stage-transient-scrub';
import { subscribeStageViewportEvents } from '@/preview/stage-viewport-events';
import {
  applyStageParameterOverlay,
  StageViewportTransactionQueue,
  type StageViewportDrag,
} from '@/preview/stage-viewport-transaction';
import { useCommandStore } from '@/commands/command-store';
import { measureProjectEdit } from '@/commands/project-edit-timings';
import type {
  AppliedPreviewDocumentResult,
  ModelAudition,
} from '../../../shared/focused-preview-contracts';
import {
  defaultStageViewportSnap,
  effectiveViewportShortcutBindings,
  type FocusedAudioAction,
  type FocusedAudioCamera,
  type StageViewportEditConfig,
  type ViewportBounds,
  defaultStageViewportInspectionOptions,
  type StageViewportInspectionOptions,
  type StageViewportInspectionSnapshot,
  type ViewportStageParameters,
  type ViewportTransform,
} from '../../../shared/preview-protocol';
import { usePreferencesStore } from '@/stores/preferences-store';
import { cameraPreviewVisibilityKey } from '../../../shared/camera-preview-preferences';
import { useOptionalWorkbenchEditorLocation } from '@/workbench/workbench-editor-location';
import { registerWorkbenchTargetHandler } from '@/workbench/workbench-navigation';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { buildVariablesEditorTab } from '@/workbench/editor-registry';
import { navigateToWorkbenchTarget } from '@/workbench/workbench-navigation';
import { useHotkeyPlatform } from '@/hotkeys/use-command-hotkey-label';
import { useProjectStore } from '@/project/project-store';
import { spatialEditOwner } from '@/project/spatial-edit-owner';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { StageSceneTree } from './StageSceneTree';
import {
  commitCanvasDrop,
  commitExpandInlineStage,
  expandedInlineStage,
  commitMountedCompositionInput,
  commitSetActiveViewportCamera,
  commitNodeMotion,
  commitSpatialNodes,
  commitSpatialNodeField,
  commitSpatialNodeFieldsPatch,
  commitSpatialNodeGpuAttachment,
  commitSpatialNodeTransform,
  commitSpatialController,
  commitSpatialReactiveDrivers,
  editSpatialChildren,
  isActiveViewportCamera,
  isOutputCameraAncestor,
  locateSpatialNodePointer,
  type GpuAttachmentSpec,
} from './spatial-record-editing';
import { InspectorSection } from './inspector/InspectorSection';
import { NodeInspectorHeader } from './inspector/NodeInspectorHeader';
import { StageTransformInspector } from './inspector/StageTransformInspector';
import { StageVisualInspector } from './inspector/StageVisualInspector';
import { StageMeshInspector } from './inspector/StageMeshInspector';
import { StageCameraInspector } from './inspector/StageCameraInspector';
import { StageLightInspector } from './inspector/StageLightInspector';
import { StageLayoutSurfaceInspector } from './inspector/StageLayoutSurfaceInspector';
import { StageCanvasLayoutInspector } from './inspector/StageCanvasLayoutInspector';
import { StageCompositingInspector } from './inspector/StageCompositingInspector';
import { StageDeformationInspector } from './inspector/StageDeformationInspector';
import { SimulationSurfaceOptions } from '@/components/materials/simulation-surface-options';
import { simulationSurfaceTargets } from './simulation-surface-targets';
import { StageParticleEmitterInspector } from './inspector/StageParticleEmitterInspector';
import { StageSimulationSurfaceInspector } from './inspector/StageSimulationSurfaceInspector';
import { stageNodeHasPointerBounds } from '../../../shared/project-schema/authoring-spatial';
import { StageAudioSourceInspector } from './inspector/StageAudioSourceInspector';
import { AddAttachmentPopover } from './inspector/AddAttachmentPopover';
import { StageAmbientMotionInspector } from './inspector/StageAmbientMotionInspector';
import { ambientTrackOptions, removeAmbientMotion } from './ambient-motion-editing';
import { StageMultiSelectInspector } from './inspector/StageMultiSelectInspector';
import { StageTextInspector } from './StageTextInspector';
import { StageAttachmentInspector } from './StageAttachmentInspector';
import { StageModelInspector } from './StageModelInspector';
import { StageModelSocketField } from './inspector/StageModelSocketField';
import { castEntriesAtPath } from './model-socket';
import { StageControllerInspector } from './StageControllerInspector';
import { StageColliderInspector } from './inspector/StageColliderInspector';
import { StageReactiveDriverInspector } from './StageReactiveDriverInspector';
import { StageRootInspector } from './StageRootInspector';
import { StagePreviewStatus } from './StagePreviewStatus';
import { StageRoomContextBar } from './StageRoomContextBar';
import {
  compositionRooms,
  knownSiblingOutputs,
  missingStageSurfaces,
  stageRoomContexts,
} from './stage-room-contexts';
import { StageViewportToolbar } from './StageViewportToolbar';
import { stageActivityContracts } from './stage-activity-contract';
import { HotspotFocusWorkspace } from '@/components/hotspots/HotspotFocusWorkspace';
import { useHotspotFocusStore } from '@/components/hotspots/hotspot-focus-store';
import { captureStageVisualFocus } from '@/components/hotspots/stage-visual-focus-session';
import type { CompositionValue } from './CompositionInputControl';
import { MountedInputField, type MountInputSource } from './MountedInputField';
import { parameterPatch } from './parameter-control';
import type { CompositionInputUse } from './composition-contract-editing';
import {
  StageParameterContext,
  type StageParameterContextValue,
} from './inspector/StageParameterControl';
import { commitKey, recordedPose } from './motion-record';
import { motionOwnerKey, motionTimeline, useMotionRecordStore } from './motion-record-store';
import { findNodeAtPath } from './stage-tree-refactoring';
import { MotionTrackTimeline, type TimelineReveal } from './MotionTrackTimeline';
import type { ConvertPlan } from './motion-animate';
import { FocusedControllerControls } from './FocusedControllerControls';
import {
  StageVideoTransport,
  nextVideoPreviewSampleSeq,
  resolveSelectedStageVideo,
} from './StageVideoTransport';
import { promoteStageVideoNodeToAnimation } from './video-animation-promotion';
import { useBackgroundProcessingStore } from '@/video/background-processing-store';
import {
  handleField,
  handleTool,
  mountedInputHandles,
  resolveMountedInputHandle,
} from '@/preview/composition-viewport-handles';

interface Layer {
  key: string;
  node: StageNodeData;
  depth: number;
  compositionId?: string;
}

type CompositionViewportContext = {
  space: 'canvas-2d' | 'world-3d';
  testInputs: Record<string, CompositionValue>;
  setSpace: (space: 'canvas-2d' | 'world-3d') => void;
  inspector: (
    selection: string[] | null,
    onError: (message: string | null) => void,
    readOnlySelection: boolean,
    onOpenUse: (use: CompositionInputUse) => void,
  ) => ReactNode;
};

export function StageEditor({
  tab,
  composition,
  inlineStageId,
  onCloseInline,
}: WorkbenchEditorProps & {
  composition?: CompositionViewportContext;
  inlineStageId?: string;
  onCloseInline?: () => void;
}) {
  const { t } = useTranslation('workspace');
  const project = useProjectStore((state) => state.admittedProject);
  const stageId = inlineStageId ?? tab.resource?.entityId ?? '';
  const hotspotFocus = useHotspotFocusStore((state) => state.sessionsByTabId[tab.id]);
  useEffect(() => {
    if (!composition && project && stageId && !hotspotFocus)
      useHotspotFocusStore.getState().restoreStageVisual(tab.id, stageId);
  }, [composition, project, stageId, hotspotFocus, tab.id]);
  const collection = composition ? 'compositions' : 'stages';
  const owner = useMemo(
    () => spatialEditOwner(project, collection, stageId),
    [project, collection, stageId],
  );
  const stage = owner?.record;
  const hasShorthand = useMemo(() => {
    if (!owner?.inlineData) return false;
    try {
      return expandedInlineStage(owner.inlineData).nodes.length !== owner.inlineData.nodes.length;
    } catch {
      return false;
    }
  }, [owner]);
  const space = composition?.space ?? (stage?.data.kind === 'stage' ? stage.data.space : undefined);
  const surfaceIds = (stage?.data.kind === 'stage' ? (stage.data.outputs ?? []) : []).flatMap(
    ({ target }) => (target.kind === 'surface' ? [target.surface] : []),
  );
  const reusable = !composition && !inlineStageId;
  const roomContexts = useMemo(
    () => (reusable && project ? stageRoomContexts(project, stageId) : []),
    [reusable, project, stageId],
  );
  const siblings = useMemo(
    () => (reusable && project ? knownSiblingOutputs(project, stageId, roomContexts) : []),
    [reusable, project, stageId, roomContexts],
  );
  const [roomSelection, setRoomSelection] = useState<{ room: string; slot: string } | null>(null);
  // A Room that stops mounting this Stage falls back to the standalone preview.
  const roomContext =
    roomContexts.find(
      ({ room, slot }) => room === roomSelection?.room && slot === roomSelection.slot,
    ) ?? null;
  const contextRoom = roomContext?.room;
  const contextSlot = roomContext?.slot;
  const missingSurfaces =
    project && stage
      ? missingStageSurfaces(project, stage.data.nodes, surfaceIds, roomContext?.outputs ?? [])
      : [];
  const compositionUses =
    composition && project && missingSurfaces.length > 0 ? compositionRooms(project, stageId) : [];
  const rootKind = composition ? 'composition-preview' : 'stage-preview';
  const compositionSpace = composition?.space;
  const compositionTestInputs = composition?.testInputs;
  const trackCount = stage?.data.motionTracks?.length ?? 0;
  const [edit, setEdit] = useState(true);
  const [audioCamera, setAudioCamera] = useState<FocusedAudioCamera>('authored');
  const audioAuditionRef = useRef<{ lease: PreviewHostLease; stageId: string } | null>(null);
  const [audition, setAudition] = useState<{ request: ModelAudition; durationMs: number } | null>(
    null,
  );
  const location = useOptionalWorkbenchEditorLocation();
  const activeGroupId = useWorkbenchStore((state) => state.activeGroupId);
  const persistentActive =
    !location ||
    (location.isActiveInGroup && location.isVisible && activeGroupId === location.groupId);
  const persistentActiveRef = useRef(persistentActive);
  persistentActiveRef.current = persistentActive;
  const hotkeyOverrides = usePreferencesStore((state) => state.hotkeys);
  const hotkeyPlatform = useHotkeyPlatform();
  const viewportShortcuts = useMemo(
    () => effectiveViewportShortcutBindings(hotkeyOverrides, hotkeyPlatform),
    [hotkeyOverrides, hotkeyPlatform],
  );
  const recordKey = motionOwnerKey(collection, stageId);
  const recording = useMotionRecordStore((state) => {
    const timeline = state.timelines[recordKey];
    return timeline?.recording ? timeline : null;
  });
  useEffect(() => {
    if (!edit || !persistentActive)
      useMotionRecordStore.getState().update(recordKey, { recording: false });
  }, [edit, persistentActive, recordKey]);
  const modelAudition = edit ? undefined : audition?.request;
  const {
    shellLayout,
    timelineDefaultLayout,
    onTimelineLayoutChanged,
    treePanel,
    inspectorPanel,
    timelinePanel,
    treeCollapsed,
    setTreeCollapsed,
    inspectorCollapsed,
    setInspectorCollapsed,
    timelineCollapsed,
    setTimelineCollapsed,
    toggleTree,
    toggleInspector,
    toggleTimeline,
  } = useStageEditorLayout(trackCount, !!modelAudition);
  const layeredAudition = modelAudition && 'layers' in modelAudition ? modelAudition : undefined;
  const layers = useMemo(() => {
    const result: Layer[] = [];
    function visit(nodes: StageNodeData[], path: string[], depth: number, stack: string[]) {
      for (const node of nodes) {
        const nextPath = [...path, node.id];
        result.push({ key: JSON.stringify(nextPath), node, depth, compositionId: stack.at(-1) });
        visit(node.children ?? [], nextPath, depth + 1, stack);
        const compositionId = node.composition?.$ref.id;
        if (!compositionId || stack.includes(compositionId)) continue;
        const composition = project?.compositions[compositionId];
        if (composition)
          visit(composition.data.nodes, [...nextPath, 'composition:'], depth + 1, [
            ...stack,
            compositionId,
          ]);
      }
    }
    visit(stage?.data.nodes ?? [], [], 0, []);
    return result;
  }, [project, stage]);
  const hasVideo = useMemo(
    () =>
      layers.some(
        ({ node }) =>
          node.visual?.kind === 'video' ||
          (node.visual?.kind === 'animation' &&
            project?.animations[node.visual.animation.$ref.id]?.data.motions.some(
              (motion) => motion.kind === 'video',
            )),
      ),
    [layers, project],
  );
  const visibleVideoAssetIds = useMemo(() => {
    const ids = new Set<string>();
    function visit(nodes: StageNodeData[], ancestorVisible: boolean, stack: string[]) {
      for (const node of nodes) {
        const nodeVisible = ancestorVisible && node.visible !== false;
        if (nodeVisible) {
          if (node.visual?.kind === 'video') {
            ids.add(node.visual.video.$ref.id);
          } else if (node.visual?.kind === 'animation') {
            const motions = project?.animations[node.visual.animation.$ref.id]?.data.motions ?? [];
            for (const motion of motions) {
              if (motion.kind === 'video') ids.add(motion.video.$ref.id);
            }
          }
        }
        visit(node.children ?? [], nodeVisible, stack);
        const compositionId = node.composition?.$ref.id;
        if (!compositionId || stack.includes(compositionId)) continue;
        const composition = project?.compositions[compositionId];
        if (composition) visit(composition.data.nodes, nodeVisible, [...stack, compositionId]);
      }
    }
    visit(stage?.data.nodes ?? [], true, []);
    return ids;
  }, [project, stage]);
  const [previewLoading, setPreviewLoading] = useState(false);
  const [pendingVideos, setPendingVideos] = useState<string[]>([]);
  const [playAllStartedAtMs, setPlayAllStartedAtMs] = useState<number | null>(null);
  const playAllVideos = playAllStartedAtMs !== null;
  const [playAllResumesPictures, setPlayAllResumesPictures] = useState(false);
  const [videoPreviewPositions, setVideoPreviewPositions] = useState<Record<string, number>>({});
  const [inspection, setInspection] = useState<StageViewportInspectionOptions>(() =>
    defaultStageViewportInspectionOptions(),
  );
  const [inspectionSnapshot, setInspectionSnapshot] =
    useState<StageViewportInspectionSnapshot | null>(null);
  const inspectionSeqRef = useRef(0);
  useEffect(() => {
    setPlayAllStartedAtMs(null);
    setPlayAllResumesPictures(false);
    setInspection(defaultStageViewportInspectionOptions());
    setInspectionSnapshot(null);
  }, [edit, stageId]);
  const backgroundTasks = useBackgroundProcessingStore((state) => state.snapshot.tasks);
  const inputs = useMemo(
    () =>
      compositionSpace
        ? {
            space: compositionSpace,
            testInputs: compositionTestInputs,
            sampleTimeMs: edit && hasVideo ? 0 : null,
            ...(modelAudition ? { modelAudition } : {}),
          }
        : {
            sampleTimeMs: edit && hasVideo ? 0 : null,
            ...(modelAudition ? { modelAudition } : {}),
            ...(contextRoom && contextSlot
              ? { roomContext: { room: contextRoom, slot: contextSlot } }
              : {}),
          },
    [
      compositionSpace,
      compositionTestInputs,
      contextRoom,
      contextSlot,
      edit,
      hasVideo,
      modelAudition,
    ],
  );
  const [selectedKeys, setSelectedKeys] = useState<string[]>([]);
  const selectedKey = selectedKeys.at(-1);
  const [modelDrill, setModelDrill] = useState<{
    key: string;
    index: number;
    revision: string;
  } | null>(null);
  // Only an explicit selection change reconfigures a live viewport. A native
  // pointer-down can select its picked node and begin a gesture atomically.
  const selectedKeysRef = useRef<string[]>([]);
  const [selectionEpoch, setSelectionEpoch] = useState(0);
  const selectNodes = useCallback((keys: string[], reconfigure = true) => {
    if (JSON.stringify(selectedKeysRef.current) === JSON.stringify(keys)) return;
    setModelDrill(null);
    selectedKeysRef.current = keys;
    setSelectedKeys(keys);
    if (reconfigure) setSelectionEpoch((value) => value + 1);
  }, []);
  const selectNode = useCallback(
    (key: string | undefined) => {
      setModelDrill(null);
      selectNodes(key ? [key] : []);
    },
    [selectNodes],
  );
  const [picking, setPicking] = useState<string | null>(null);
  const pickerRef = useRef<{ id: string; callback: (address: StageNodeAddress) => void } | null>(
    null,
  );
  const cancelPick = useCallback((id: string) => {
    if (pickerRef.current?.id !== id) return;
    pickerRef.current = null;
    setPicking(null);
    setSelectionEpoch((value) => value + 1);
  }, []);
  const beginPick = useCallback((id: string, callback: (address: StageNodeAddress) => void) => {
    pickerRef.current = { id, callback };
    setPicking(id);
    setSelectionEpoch((value) => value + 1);
  }, []);
  useEffect(() => {
    if (!picking) return;
    const cancel = (event: KeyboardEvent | MouseEvent) => {
      if (event instanceof KeyboardEvent ? event.key !== 'Escape' : event.button !== 2) return;
      event.preventDefault();
      event.stopPropagation();
      cancelPick(picking);
    };
    window.addEventListener('keydown', cancel, true);
    window.addEventListener('pointerdown', cancel, true);
    return () => {
      window.removeEventListener('keydown', cancel, true);
      window.removeEventListener('pointerdown', cancel, true);
    };
  }, [picking, cancelPick]);
  const [timelinePlaying, setTimelinePlaying] = useState(false);
  const [lease, setLease] = useState<PreviewHostLease | null>(null);
  const [proof, setProof] = useState<{
    result: AppliedPreviewDocumentResult;
    projectRevision: number;
    inputs: typeof inputs;
  } | null>(null);
  // The first picture stays hidden until workspace framing and the camera inset are drawn.
  // It latches per lease, so later edits never hide the preview again.
  const [presentedLeaseId, setPresentedLeaseId] = useState<string | null>(null);
  const presentedLeaseIdRef = useRef(presentedLeaseId);
  presentedLeaseIdRef.current = presentedLeaseId;
  const presented = !!lease && presentedLeaseId === lease.leaseId;
  const [activeReadout, setActiveReadout] = useState<{
    key: string;
    transform?: ViewportTransform;
    bounds?: ViewportBounds;
    stageParameters?: ViewportStageParameters;
  } | null>(null);
  const [, queueChanged] = useState(0);
  const [tool, setTool] = useState<NonNullable<StageViewportEditConfig['tool']>>('select');
  const [axis, setAxis] = useState<NonNullable<StageViewportEditConfig['axis']>>('free');
  const [showGrid, setShowGrid] = useState(true);
  const [orientation, setOrientation] =
    useState<NonNullable<StageViewportEditConfig['orientation']>>('world');
  const [pivotEdit, setPivotEdit] = useState(false);
  const [snapBySpace, setSnapBySpace] = useState(() => ({
    'canvas-2d': defaultStageViewportSnap('canvas-2d'),
    'world-3d': defaultStageViewportSnap('world-3d'),
  }));
  const snapSpace = space ?? 'canvas-2d';
  const snap = snapBySpace[snapSpace];
  const [error, setError] = useState<string | null>(null);
  const [pendingLayoutSurfaceRemove, setPendingLayoutSurfaceRemove] = useState<string[] | null>(
    null,
  );
  const projectRevision = useProjectStore((state) => state.projectRevision);
  const projectInstanceId = useProjectStore((state) => state.projectInstanceId);
  const workingRevision = useCommandStore((state) => state.nativeWorkingRevision);
  const queueRef = useRef<StageViewportTransactionQueue | null>(null);
  const configRef = useRef<StageViewportEditConfig | null>(null);
  const admittedConfigRef = useRef<{
    configuration: StageViewportEditConfig;
    selectionEpoch: number;
    sequence: number;
  } | null>(null);
  const configSequence = useRef(0);
  const configuredSelectionEpoch = useRef(-1);
  const proofRef = useRef(proof);
  const prepareOverlayRetirement = useCallback((nextWorkingRevision: number) => {
    const queue = queueRef.current;
    if (!queue) return;
    const ids = queue.retiredOverlayIds(nextWorkingRevision);
    return { ids, acknowledge: () => queue.retireIds(ids) };
  }, []);
  const handlePreviewFailure = useCallback((message: string) => {
    queueRef.current?.clear(message);
    setError(message);
  }, []);
  const handleLease = useCallback((next: PreviewHostLease | null) => {
    // A proof belongs to the host that acknowledged it. Configuring a new host with it fails.
    proofRef.current = null;
    setProof(null);
    setLease(next);
  }, []);
  const handleApplied = useCallback(
    (result: AppliedPreviewDocumentResult) => {
      if (result.disposition === 'superseded') return;
      const previous = proofRef.current;
      if (
        previous?.projectRevision === projectRevision &&
        previous.inputs === inputs &&
        previous.result.revision === result.revision &&
        previous.result.sampleGeneration === result.sampleGeneration &&
        previous.result.projectInstanceId === result.projectInstanceId
      )
        return;
      // The native host can deliver the next pointer-down immediately after
      // retiring the acknowledged overlay, before React commits this render.
      // Publish the exact admitted proof synchronously for event admission.
      const next = { result, projectRevision, inputs };
      proofRef.current = next;
      setProof(next);
    },
    [projectRevision, inputs],
  );
  const root = useMemo(() => ({ kind: rootKind, recordId: stageId }) as const, [stageId, rootKind]);
  // Resident editors may observe edits to their hierarchy from another tab.
  // Never re-admit a selection whose path no longer exists.
  useEffect(() => {
    selectNodes(selectedKeysRef.current.filter((key) => layers.some((layer) => layer.key === key)));
  }, [layers, selectNodes]);
  useEffect(() => {
    const handlers = [
      'visual.audio',
      'simulationSurface',
      'particleEmitter',
      'reactiveDrivers',
    ].map((anchor) =>
      registerWorkbenchTargetHandler(tab.id, anchor, ({ payload }) => {
        if (
          !payload ||
          typeof payload !== 'object' ||
          !('nodePath' in payload) ||
          !Array.isArray(payload.nodePath)
        )
          return false;
        const key = JSON.stringify(payload.nodePath);
        if (!layersRef.current.some((layer) => layer.key === key)) return false;
        selectNode(key);
        inspectorPanel.current?.expand();
        return false;
      }),
    );
    return () => handlers.forEach((unregister) => unregister());
  }, [inspectorPanel, selectNode, tab.id]);
  const selection = layers.find((layer) => layer.key === selectedKey);
  const mountedComposition =
    selection &&
    !selection.compositionId &&
    selection.node.composition &&
    project?.compositions[selection.node.composition.$ref.id];
  const mountedHandles = useMemo(
    () =>
      !composition && mountedComposition && selection
        ? mountedInputHandles(project, stageId, JSON.parse(selection.key) as string[])
        : [],
    [composition, mountedComposition, project, selection, stageId],
  );
  const selectedHandle = useMemo(
    () =>
      collection === 'stages' && selection?.compositionId
        ? resolveMountedInputHandle(
            project,
            stageId,
            JSON.parse(selection.key) as string[],
            handleField(tool),
          )
        : undefined,
    [collection, project, selection, stageId, tool],
  );
  const inspectorRef = useRef<HTMLElement>(null);
  const [openInput, setOpenInput] = useState<{ name: string } | null>(null);
  useEffect(() => {
    if (!openInput) return;
    // The declarations appear only once no Node is selected, which this render has done.
    const declaration = [
      ...(inspectorRef.current?.querySelectorAll<HTMLDetailsElement>(
        'details[data-composition-input]',
      ) ?? []),
    ].find((item) => item.dataset.compositionInput === openInput.name);
    if (!declaration) return;
    const panel = declaration.parentElement?.closest('details');
    if (panel) panel.open = true;
    declaration.open = true;
    declaration.scrollIntoView?.({ block: 'nearest' });
    declaration.querySelector('summary')?.focus();
  }, [openInput]);
  const [reveal, setReveal] = useState<CompositionInputUse | null>(null);
  const clearReveal = useCallback(() => setReveal(null), []);
  const [timelineReveal, setTimelineReveal] = useState<TimelineReveal | null>(null);
  const clearTimelineReveal = useCallback(() => setTimelineReveal(null), []);
  const openInputUse = (use: CompositionInputUse) => {
    if (use.target.startsWith('motionTracks.')) {
      if (timelineCollapsed) toggleTimeline();
      return;
    }
    selectNode(JSON.stringify(use.nodePath));
    setReveal(use);
  };
  useEffect(() => {
    if (reveal?.target !== 'inputRegion.signal') return;
    const signal = inspectorRef.current?.querySelector<HTMLElement>('[data-composition-signal]');
    if (!signal) return;
    const panel = signal.closest('details');
    if (panel) panel.open = true;
    signal.scrollIntoView?.({ block: 'nearest' });
    signal.querySelector('select')?.focus();
    clearReveal();
  }, [reveal, clearReveal]);
  const setMountedInput = async (
    name: string,
    value: MountInputSource | undefined,
  ): Promise<boolean> => {
    if (composition || !selection || selection.compositionId || !edit) return false;
    try {
      const result = await commitMountedCompositionInput(
        stageId,
        JSON.parse(selection.key) as string[],
        name,
        value,
      );
      setError(
        result.ok ? null : (result.diagnostics[0]?.message ?? 'Composition input was rejected.'),
      );
      return result.ok;
    } catch (reason: unknown) {
      setError(reason instanceof Error ? reason.message : String(reason));
      return false;
    }
  };
  const pivotEligible =
    space === 'canvas-2d' &&
    selectedKeys.length === 1 &&
    !!selection &&
    !selection.compositionId &&
    !selection.node.bindings?.['transform.position'] &&
    !selection.node.bindings?.['transform.pivot'];
  const pivotEnabled = pivotEdit && pivotEligible;
  const rawPivotEligible =
    space === 'world-3d' ||
    (collection === 'stages' &&
      !!selection?.compositionId &&
      !!resolveMountedInputHandle(project, stageId, JSON.parse(selection.key), 'pivot'));
  const multiple = selectedKeys.length > 1;
  const canvasGroup = multiple && space === 'canvas-2d';
  const singleTool = picking || (tool === 'pivot' && !rawPivotEligible) ? 'select' : tool;
  const viewportTool = canvasGroup || (multiple && singleTool === 'pivot') ? 'move' : singleTool;
  useEffect(() => {
    if (!edit || hotspotFocus || !persistentActive) return;
    const handle = (event: Event) => {
      const { tabId, tool: requested } = (event as CustomEvent<{ tabId: string; tool: unknown }>)
        .detail;
      if (tabId !== tab.id) return;
      if (requested === 'toggleCameraPreview') {
        const prefs = usePreferencesStore.getState();
        const visibility = cameraPreviewVisibilityKey(space);
        prefs.setCameraPreview({ [visibility]: !prefs.cameraPreview[visibility] });
        return;
      }
      const group = selectedKeysRef.current.length > 1;
      if (group && space === 'canvas-2d') return;
      if (requested === 'orientation') {
        setOrientation((value) => (value === 'world' ? 'local' : 'world'));
        return;
      }
      if (requested === 'pivot') {
        if (group) return;
        if (pivotEligible) {
          setPivotEdit((value) => !value);
          setAxis('free');
        } else if (rawPivotEligible) {
          setTool('pivot');
          setPivotEdit(false);
          setAxis('free');
        }
        return;
      }
      if (
        requested !== 'select' &&
        requested !== 'move' &&
        requested !== 'rotate' &&
        requested !== 'scale'
      )
        return;
      setTool(requested);
      setAxis('free');
      setPivotEdit(false);
    };
    window.addEventListener('noveltea:stage-tool', handle);
    return () => window.removeEventListener('noveltea:stage-tool', handle);
  }, [edit, persistentActive, tab.id, pivotEligible, rawPivotEligible, space, hotspotFocus]);
  const layersRef = useRef(layers);
  layersRef.current = layers;
  const readout = selectedKey
    ? {
        ...(selectedHandle ? { [selectedHandle.field]: selectedHandle.value } : {}),
        ...queueRef.current?.readout(JSON.parse(selectedKey) as string[]),
        ...(activeReadout?.key === selectedKey ? activeReadout.transform : undefined),
      }
    : null;
  const boundsReadout = selectedKey
    ? ((activeReadout?.key === selectedKey ? activeReadout.bounds : undefined) ??
      queueRef.current?.boundsReadout(JSON.parse(selectedKey) as string[]) ??
      selection?.node.text?.bounds ??
      selection?.node.bounds)
    : undefined;
  const stageParameterReadout = selectedKey
    ? (() => {
        const queued = queueRef.current?.stageParameterReadout(JSON.parse(selectedKey) as string[]);
        const live = activeReadout?.key === selectedKey ? activeReadout.stageParameters : undefined;
        return queued || live ? { ...queued, ...live } : undefined;
      })()
    : undefined;
  const liveEffectOverlay =
    selection && stageParameterReadout
      ? applyStageParameterOverlay(selection.node, stageParameterReadout)
      : null;
  useEffect(() => {
    if (!lease || !edit || !projectInstanceId || !space) return;
    let active: { id: string; key: string; transaction: StageViewportDrag } | null = null;
    let disposed = false;
    const clearNative = () => {
      const configuration = configRef.current;
      if (!configuration) return;
      void lease
        .send((controller) => controller.clearStageViewportOverlays(configuration.configurationId))
        .catch(() => undefined);
    };
    const queue = new StageViewportTransactionQueue(
      stageId,
      () => {
        if (!disposed) queueChanged((value) => value + 1);
      },
      (reason) => {
        if (disposed) return;
        setActiveReadout(null);
        clearNative();
        if (reason) setError(reason);
      },
      collection,
      space,
    );
    queueRef.current = queue;
    const finish = (configurationId: string, id: string) => {
      void lease
        .send((controller) => controller.finishStageViewportDrag(configurationId, id))
        .catch(() => undefined);
    };
    const unsubscribe = subscribeStageViewportEvents(lease.leaseId, (event) => {
      if (event.type === 'stage-viewport-hover' || event.type === 'room-viewport-selection') return;
      const configuration = configRef.current;
      if (disposed || !configuration || event.configurationId !== configuration.configurationId)
        return;
      if (event.type === 'stage-viewport-shortcut') {
        if (!persistentActiveRef.current) return;
        if (event.tool === 'toggleCameraPreview') {
          const prefs = usePreferencesStore.getState();
          const visibility = cameraPreviewVisibilityKey(configuration.space);
          prefs.setCameraPreview({ [visibility]: !prefs.cameraPreview[visibility] });
          return;
        }
        if (!active)
          window.dispatchEvent(
            new CustomEvent('noveltea:stage-tool', {
              detail: { tabId: tab.id, tool: event.tool },
            }),
          );
        return;
      }
      if (event.type === 'stage-viewport-drop') {
        if (collection !== 'stages') return;
        const proof = proofRef.current;
        if (
          active ||
          !proof ||
          proof.result.revision !== event.revision ||
          proof.projectRevision !== useProjectStore.getState().projectRevision
        ) {
          setError('Canvas drop preview was superseded.');
          return;
        }
        setError(null);
        void commitCanvasDrop(stageId, event.record, event.point, proof.projectRevision)
          .then(({ result, nodeId }) => {
            if (disposed) return;
            if (result.ok) selectNodes([JSON.stringify([nodeId])]);
            else setError(result.diagnostics[0]?.message ?? 'Canvas drop was rejected.');
          })
          .catch((reason: unknown) => {
            if (!disposed) setError(reason instanceof Error ? reason.message : String(reason));
          });
        return;
      }
      if (event.type === 'stage-viewport-selection') {
        if (active) return;
        const keys = (
          event.selectionPaths ?? (event.selectionPath.length ? [event.selectionPath] : [])
        )
          .map((path) => JSON.stringify(path))
          .filter((key) => layersRef.current.some((layer) => layer.key === key));
        const picker = pickerRef.current;
        if (!!picker !== !!configuration.pickOnly) return;
        if (picker) {
          const key = keys.at(-1);
          if (key) {
            cancelPick(picker.id);
            picker.callback(addressFromPath(JSON.parse(key) as string[]));
          }
          return;
        }
        selectNodes(keys, false);
        setModelDrill(
          event.modelNode !== undefined && keys.length === 1 && space === 'world-3d'
            ? { key: keys[0]!, index: event.modelNode, revision: configuration.revision }
            : null,
        );
        return;
      }
      if (pickerRef.current) {
        if (event.phase === 'begin') finish(configuration.configurationId, event.dragId);
        return;
      }
      if (event.phase === 'begin') {
        if (
          active ||
          proofRef.current?.inputs !== inputs ||
          !queue.canBeginFromPreview(proofRef.current?.projectRevision)
        ) {
          queue.clear('Stage viewport configuration was superseded.');
          clearNative();
          return;
        }
        const paths = event.nodePaths ?? [event.nodePath ?? configuration.nodePath];
        const nodePath = paths.at(-1)!;
        const key = JSON.stringify(nodePath);
        const field = handleField(configuration.tool ?? 'move');
        const handle =
          collection === 'stages' && paths.length === 1 && event.intentKind === undefined
            ? resolveMountedInputHandle(
                useProjectStore.getState().admittedProject,
                stageId,
                nodePath,
                field,
              )
            : undefined;
        const target = layersRef.current.find(
          (layer) => layer.key === key && (!layer.compositionId || handle),
        );
        if (!target) {
          finish(configuration.configurationId, event.dragId);
          return;
        }
        const transaction = queue.begin(
          nodePath,
          event.dragId,
          () => {
            active = null;
            setActiveReadout(null);
            finish(configuration.configurationId, event.dragId);
          },
          event.intentKind ?? 'transform',
          paths,
          handle?.field,
        );
        if (!transaction) {
          finish(configuration.configurationId, event.dragId);
          return;
        }
        setError(null);
        selectNodes(
          paths.map((path) => JSON.stringify(path)),
          false,
        );
        active = { id: event.dragId, key, transaction };
      } else if (active?.id === event.dragId) {
        if (event.phase === 'cancel') {
          active.transaction.cancel();
          active = null;
          setActiveReadout(null);
        } else if (event.phase === 'update') {
          const key = active.key;
          if (event.intent?.kind === 'group') {
            setActiveReadout({
              key,
              transform: event.intent.transforms.find(
                (entry) => JSON.stringify(entry.nodePath) === key,
              )?.transform,
            });
          } else if (event.intent?.kind === 'bounds') {
            setActiveReadout({ key, bounds: event.intent.bounds });
          } else if (event.intent?.kind === 'stage-parameter') {
            setActiveReadout({ key, stageParameters: event.intent.parameters });
          } else if (event.intent?.kind === 'attachment' || event.intent?.kind === 'model-node') {
            // Native viewport readout and helper geometry are authoritative.
            setActiveReadout(null);
          } else {
            setActiveReadout({ key, transform: event.transform ?? { position: event.position! } });
          }
        } else if (event.phase === 'release') {
          const transaction = active.transaction;
          const intent = event.intent ?? event.transform ?? { position: event.position! };
          active = null;
          setActiveReadout(null);
          const releasedAt = performance.now();
          void transaction
            .commit(intent)
            .then((result) => {
              measureProjectEdit('stage-release-to-ack', releasedAt, {
                path: `/${collection}/${stageId}`,
                sequence: transaction.projectRevision,
                ok: result.ok,
              });
            })
            .catch((reason: unknown) => {
              queue.clear(reason instanceof Error ? reason.message : 'Stage transform rejected.');
            });
          return true;
        }
      }
    });
    return () => {
      disposed = true;
      unsubscribe();
      queueRef.current = null;
      configRef.current = null;
      admittedConfigRef.current = null;
      queue.dispose();
      setActiveReadout(null);
      void lease.send((controller) => controller.setStageViewportEdit(null)).catch(() => undefined);
      void lease
        .send((controller) =>
          controller.setStageViewportInspection
            ? controller.setStageViewportInspection(null)
            : Promise.resolve(null),
        )
        .catch(() => undefined);
    };
  }, [
    edit,
    lease,
    projectInstanceId,
    selectNodes,
    stageId,
    collection,
    space,
    inputs,
    tab.id,
    cancelPick,
  ]);
  useEffect(() => {
    if (!edit || !lease) return;
    let disposed = false;
    let unsubscribe: (() => void) | undefined;
    void lease
      .send((controller) => {
        if (!disposed)
          unsubscribe = controller.subscribeStageViewportInspection?.((snapshot) => {
            if (
              snapshot.projectInstanceId === projectInstanceId &&
              snapshot.recordId === stageId &&
              snapshot.requestSeq === inspectionSeqRef.current
            )
              setInspectionSnapshot(snapshot);
          });
        return Promise.resolve(null);
      })
      .catch(() => undefined);
    return () => {
      disposed = true;
      unsubscribe?.();
    };
  }, [edit, lease, projectInstanceId, stageId]);
  useEffect(() => {
    if (
      !edit ||
      !lease ||
      !proof ||
      proof.inputs !== inputs ||
      proof.projectRevision !== projectRevision ||
      proof.result.projectInstanceId !== projectInstanceId ||
      workingRevision === null ||
      proof.result.recordId !== stageId ||
      proof.result.kind !== rootKind
    )
      return;
    const configuredSelection = layersRef.current.find((layer) => layer.key === selectedKey);
    const selectionPath = configuredSelection
      ? (JSON.parse(configuredSelection.key) as string[])
      : [];
    const requestSeq = ++inspectionSeqRef.current;
    void lease
      .send((controller) =>
        controller.setStageViewportInspection
          ? controller.setStageViewportInspection({
              projectInstanceId,
              recordId: stageId,
              revision: proof.result.revision,
              requestSeq,
              selectionPath,
              ...inspection,
            })
          : Promise.resolve(null),
      )
      .then((snapshot) => {
        if (
          !snapshot ||
          snapshot.projectInstanceId !== projectInstanceId ||
          snapshot.recordId !== stageId ||
          snapshot.requestSeq < inspectionSeqRef.current
        )
          return;
        setInspectionSnapshot(snapshot);
      })
      .catch(() => undefined);
  }, [
    edit,
    lease,
    proof,
    inputs,
    projectRevision,
    projectInstanceId,
    workingRevision,
    stageId,
    rootKind,
    selectedKey,
    selectionEpoch,
    inspection,
  ]);
  useEffect(() => {
    if (
      !edit ||
      !lease ||
      !proof ||
      proof.inputs !== inputs ||
      proof.projectRevision !== projectRevision ||
      proof.result.projectInstanceId !== projectInstanceId ||
      workingRevision === null ||
      proof.result.recordId !== stageId ||
      proof.result.kind !== rootKind
    )
      return;
    const previous = configRef.current;
    const modelNode =
      !picking &&
      modelDrill?.revision === proof.result.revision &&
      modelDrill.key === selectedKeysRef.current.at(-1)
        ? modelDrill.index
        : undefined;
    if (
      previous &&
      previous.modelNode === modelNode &&
      previous.tool === singleTool &&
      previous.pickOnly === !!picking &&
      previous.pivotEdit === pivotEnabled &&
      previous.axis === axis &&
      previous.space === space &&
      previous.showGrid === (space === 'world-3d' ? showGrid : undefined) &&
      previous.orientation === orientation &&
      previous.snap === snap &&
      JSON.stringify(previous.viewportShortcuts) === JSON.stringify(viewportShortcuts) &&
      configuredSelectionEpoch.current === selectionEpoch
    )
      return;
    const configuredSelection = layersRef.current.find(
      (layer) => layer.key === selectedKeysRef.current.at(-1),
    );
    const selectionPath =
      !picking && configuredSelection ? (JSON.parse(configuredSelection.key) as string[]) : [];
    const configuration: StageViewportEditConfig = {
      configurationId:
        previous && !picking && !previous.pickOnly ? previous.configurationId : crypto.randomUUID(),
      routeId: lease.leaseId,
      projectInstanceId,
      recordId: stageId,
      ...(composition ? { ownerKind: rootKind } : {}),
      space,
      ...(space === 'world-3d' ? { showGrid } : {}),
      revision: proof.result.revision,
      tool: singleTool,
      pickOnly: !!picking,
      axis,
      orientation,
      pivotEdit: pivotEnabled,
      snap,
      viewportShortcuts,
      selectionPath,
      ...(modelNode !== undefined ? { modelNode } : {}),
      ...(!picking && selectedKeysRef.current.length > 1
        ? {
            selectionPaths: selectedKeysRef.current
              .filter((key) => layersRef.current.some((layer) => layer.key === key))
              .map((key) => JSON.parse(key) as string[]),
          }
        : {}),
      nodePath:
        !picking &&
        configuredSelection &&
        (!configuredSelection.compositionId ||
          (collection === 'stages' &&
            resolveMountedInputHandle(
              useProjectStore.getState().admittedProject,
              stageId,
              selectionPath,
              handleField(viewportTool),
            )))
          ? selectionPath
          : [],
    };
    configRef.current = configuration;
    configuredSelectionEpoch.current = selectionEpoch;
    const queue = queueRef.current;
    const sequence = ++configSequence.current;
    void lease
      .send((controller) => controller.setStageViewportEdit(configuration))
      .then(() => {
        if (
          queueRef.current !== queue ||
          !queue ||
          sequence <= (admittedConfigRef.current?.sequence ?? 0)
        )
          return;
        admittedConfigRef.current = { configuration, selectionEpoch, sequence };
        if (presentedLeaseIdRef.current === lease.leaseId) return;
        const prefs = usePreferencesStore.getState().cameraPreview;
        const placement = prefs[cameraPreviewVisibilityKey(space)]
          ? { size: prefs.size, edge: prefs.edge, offset: prefs.offset }
          : null;
        // The host acknowledges this only after drawing it. A failed inset must not
        // leave the Stage hidden.
        void lease
          .send((controller) => controller.setStageCameraPreview(placement))
          .catch(() => undefined)
          .then(() => {
            if (queueRef.current === queue) setPresentedLeaseId(lease.leaseId);
          });
      })
      .catch((reason: unknown) => {
        if (configRef.current !== configuration) return;
        const admitted = admittedConfigRef.current;
        if (
          admitted &&
          admitted.configuration.configurationId === configuration.configurationId &&
          admitted.configuration.routeId === configuration.routeId &&
          admitted.configuration.projectInstanceId === configuration.projectInstanceId &&
          admitted.configuration.recordId === configuration.recordId
        ) {
          configRef.current = admitted.configuration;
          configuredSelectionEpoch.current = admitted.selectionEpoch;
        } else {
          configRef.current = null;
          configuredSelectionEpoch.current = -1;
          queueRef.current?.clear();
        }
        setPresentedLeaseId(lease.leaseId);
        setError(reason instanceof Error ? reason.message : 'Stage Edit unavailable.');
      });
  }, [
    edit,
    lease,
    proof,
    projectInstanceId,
    projectRevision,
    selectionEpoch,
    modelDrill,
    stageId,
    space,
    rootKind,
    inputs,
    composition,
    collection,
    workingRevision,
    singleTool,
    viewportTool,
    picking,
    axis,
    showGrid,
    orientation,
    pivotEnabled,
    snap,
    viewportShortcuts,
  ]);
  useEffect(() => {
    // Without an edit session there is no workspace framing to wait for.
    if (lease && proof && (!edit || workingRevision === null)) setPresentedLeaseId(lease.leaseId);
  }, [edit, lease, proof, workingRevision]);
  const residentGeneration =
    proof?.result.sampleGeneration &&
    proof.inputs === inputs &&
    proof.result.kind === rootKind &&
    proof.result.projectInstanceId === projectInstanceId &&
    proof.result.recordId === stageId &&
    lease?.committedFocusedResult()?.sampleGeneration === proof.result.sampleGeneration
      ? proof.result.sampleGeneration
      : undefined;
  const residentGenerationRef = useRef<number | undefined>(residentGeneration);
  residentGenerationRef.current = residentGeneration;
  useEffect(() => {
    if (!lease || !persistentActive) return;
    return () => {
      const owned = audioAuditionRef.current;
      if (owned?.lease !== lease || owned.stageId !== stageId) return;
      audioAuditionRef.current = null;
      const gen = residentGenerationRef.current ?? 0;
      void lease
        .send((controller) => controller.setFocusedAudioAudition(gen, 'stop', 'authored'))
        .catch(() => undefined);
    };
  }, [lease, persistentActive, stageId]);
  useEffect(() => {
    if (!persistentActive) setAudioCamera('authored');
  }, [persistentActive]);
  const generation = proof?.projectRevision === projectRevision ? residentGeneration : undefined;
  const transientScrubIdentity = useMemo<StageTransientScrubIdentity | null>(() => {
    if (!proof || !residentGeneration) return null;
    return {
      projectInstanceId: proof.result.projectInstanceId,
      recordId: proof.result.recordId,
      revision: proof.result.revision,
      generation: residentGeneration,
    };
  }, [proof, residentGeneration]);
  const visibilityPreviewGeneration = useRef<number | null>(null);
  const previewVisibility = useCallback(
    (path: readonly string[], visible: boolean) => {
      // A temporary change replaces the previous one. A second toggle before the first is applied would
      // undo the first on screen, so it waits for the saved document instead.
      if (
        !edit ||
        !lease ||
        !transientScrubIdentity ||
        visibilityPreviewGeneration.current === transientScrubIdentity.generation
      )
        return () => undefined;
      visibilityPreviewGeneration.current = transientScrubIdentity.generation;
      const restore = previewStageVisibility(lease, transientScrubIdentity, path, visible);
      return () => {
        visibilityPreviewGeneration.current = null;
        restore();
      };
    },
    [edit, lease, transientScrubIdentity],
  );
  const transientNodePath = useMemo<string[] | null>(() => {
    if (!edit || selectedKeys.length !== 1 || !selection || selection.compositionId) return null;
    return JSON.parse(selection.key) as string[];
  }, [edit, selectedKeys.length, selection]);
  const transientScrub = useStageTransientScrub(
    lease,
    transientScrubIdentity,
    transientNodePath,
    setError,
  );
  if (!composition && hotspotFocus?.stageVisual?.baseline.origin.stageId === stageId && project) {
    return (
      <HotspotFocusWorkspace
        tabId={tab.id}
        projectAssets={project.assets}
        createHotspot={() => {
          throw new Error('Stage Focus requires canonical Input Regions');
        }}
      />
    );
  }
  if (!stage || !space)
    return (
      <div className="p-4 text-sm text-muted-foreground">
        {composition ? 'Composition' : 'Stage'} not found.
      </div>
    );
  const createAnimationFromVideo = async (path: readonly string[]) => {
    try {
      const currentOwner = spatialEditOwner(
        useProjectStore.getState().admittedProject,
        collection,
        stageId,
      );
      if (!currentOwner) return;
      const { node } = locateSpatialNodePointer(currentOwner, path);
      if (node.visual?.kind !== 'video') return;
      const discardsAudio = node.visual.audio !== undefined;
      if (discardsAudio && !window.confirm(t('stageInspector.visual.discardAudioWarning'))) return;
      const { result } = await promoteStageVideoNodeToAnimation(
        collection,
        stageId,
        path,
        discardsAudio,
      );
      setError(
        result.ok
          ? null
          : (result.diagnostics[0]?.message ?? 'Create Animation from Video rejected.'),
      );
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : String(reason));
    }
  };

  const auditionAudio = (action: FocusedAudioAction) => {
    if (!lease || !residentGeneration || !persistentActiveRef.current) return;
    if (action === 'stop' && !audioAuditionRef.current) return;
    const nodePath =
      action === 'play' || action === 'stop' || !selection
        ? undefined
        : (JSON.parse(selection.key) as string[]);
    const startsMix = action === 'play' || action === 'solo-source' || action === 'solo-video';
    if (startsMix) audioAuditionRef.current = { lease, stageId };
    void lease
      .send((controller) =>
        action !== 'stop' && !persistentActiveRef.current
          ? Promise.resolve()
          : controller.setFocusedAudioAudition(residentGeneration, action, audioCamera, nodePath),
      )
      .then(() => {
        const owned = audioAuditionRef.current;
        if (owned?.lease !== lease || owned.stageId !== stageId) return;
        if (action === 'stop') audioAuditionRef.current = null;
        if (startsMix && edit && hasVideo && !playAllVideos) {
          setPlayAllResumesPictures(true);
          setPlayAllStartedAtMs(performance.now());
        }
        setError(null);
      })
      .catch((reason) => setError(reason instanceof Error ? reason.message : String(reason)));
  };
  const selectedAudioNode = selectedKeys.length === 1 ? selection?.node : undefined;
  const audioActions: FocusedAudioAction[] = ['play', 'stop'];
  if (selectedAudioNode?.audioSource) {
    audioActions.push('solo-source');
    if (selectedAudioNode.audioSource.playback === 'one-shot') audioActions.push('trigger');
    if (selectedAudioNode.audioSource.playback === 'interval') audioActions.push('restart');
  }
  if (selectedAudioNode?.visual?.kind === 'video' && selectedAudioNode.visual.audio)
    audioActions.push('solo-video');

  const activity = !composition ? stageActivityContracts(stage.data.nodes)[0] : undefined;
  return (
    <div className="flex h-full min-h-0 flex-col">
      <Group
        orientation="horizontal"
        className="min-h-0 flex-1"
        defaultLayout={shellLayout.defaultLayout}
        onLayoutChanged={shellLayout.onLayoutChanged}
      >
        <Panel
          id="tree"
          panelRef={treePanel}
          defaultSize="240px"
          minSize="140px"
          collapsible
          collapsedSize="0%"
          onResize={(size) => setTreeCollapsed(size.asPercentage === 0)}
        >
          <StageSceneTree
            collection={collection}
            recordId={stageId}
            recordLabel={stage.label}
            space={space}
            nodes={stage.data.nodes}
            stage={stage.data.kind === 'stage' ? stage.data : undefined}
            edit={edit}
            selectedKeys={selectedKeys}
            onSelectNode={selectNode}
            onSelectNodes={selectNodes}
            onPreviewVisibility={previewVisibility}
            onFrameNode={() => {
              const configuration = configRef.current;
              if (lease && configuration)
                void lease
                  .send((controller) => {
                    controller.sendStageInput({
                      kind: 'frame',
                      configurationId: configuration.configurationId,
                      routeId: configuration.routeId,
                    });
                    return Promise.resolve();
                  })
                  .catch(() => undefined);
            }}
            canEditRegions={
              !composition && project
                ? (path) => Boolean(captureStageVisualFocus(project, { stageId, nodePath: path }))
                : undefined
            }
            onEditRegions={
              !composition
                ? (path) => {
                    useHotspotFocusStore.getState().startStageVisual(tab.id, {
                      stageId,
                      nodePath: path,
                    });
                  }
                : undefined
            }
            onCreateAnimationFromVideo={createAnimationFromVideo}
            onError={setError}
          />
        </Panel>
        <PanelResizeSeparator orientation="horizontal" aria-label={t('stageShell.resizeTree')} />
        <Panel id="viewport" minSize="180px">
          <main className="flex h-full min-h-0 min-w-0 flex-col">
            <StageViewportToolbar
              onTogglePreview={() => {
                auditionAudio('stop');
                if (!edit) {
                  setAudioCamera('authored');
                  setAudition(null);
                }
                setEdit(!edit);
              }}
              extraControls={
                <>
                  {onCloseInline && (
                    <button type="button" className="rounded px-2 py-1" onClick={onCloseInline}>
                      Back to Room
                    </button>
                  )}
                  {hasShorthand && edit && (
                    <button
                      type="button"
                      className="rounded px-2 py-1"
                      onClick={() => {
                        if (!owner?.inlineData) return;
                        void commitExpandInlineStage(stageId, owner.inlineData)
                          .then((result) =>
                            setError(
                              result.ok
                                ? null
                                : (result.diagnostics[0]?.message ?? 'Expansion rejected.'),
                            ),
                          )
                          .catch((reason) =>
                            setError(reason instanceof Error ? reason.message : String(reason)),
                          );
                      }}
                    >
                      Expand shorthand
                    </button>
                  )}
                  {edit && hasVideo && (
                    <button
                      type="button"
                      disabled={!lease || !residentGeneration}
                      aria-pressed={playAllVideos}
                      title={
                        playAllVideos
                          ? t('stageVideoTransport.stopAll')
                          : t('stageVideoTransport.playAll')
                      }
                      aria-label={
                        playAllVideos
                          ? t('stageVideoTransport.stopAll')
                          : t('stageVideoTransport.playAll')
                      }
                      className="inline-flex items-center gap-1 rounded px-1.5 py-1 text-muted-foreground transition-colors hover:bg-muted hover:text-foreground disabled:pointer-events-none disabled:opacity-40 aria-pressed:bg-accent aria-pressed:text-accent-foreground"
                      onClick={() => {
                        if (!lease || !residentGeneration) return;
                        const nextPlayAll = !playAllVideos;
                        setPlayAllResumesPictures(false);
                        setPlayAllStartedAtMs(nextPlayAll ? performance.now() : null);
                        if (!nextPlayAll) setVideoPreviewPositions({});
                        const seq = nextVideoPreviewSampleSeq();
                        void lease
                          .send((controller) =>
                            controller.setFocusedPreviewSampleTime(
                              residentGeneration,
                              seq,
                              nextPlayAll ? null : 0,
                            ),
                          )
                          .catch((reason: unknown) =>
                            setError(reason instanceof Error ? reason.message : String(reason)),
                          );
                      }}
                    >
                      {playAllVideos ? <Square className="size-3" /> : <Play className="size-3" />}
                      <span className="text-[11px]">
                        {playAllVideos
                          ? t('stageVideoTransport.stopAll')
                          : t('stageVideoTransport.playAll')}
                      </span>
                    </button>
                  )}
                  {composition ? (
                    <select
                      aria-label="Preview space"
                      value={space}
                      onChange={(event) =>
                        composition.setSpace(event.currentTarget.value as typeof space)
                      }
                      className="rounded bg-background px-2 py-1"
                    >
                      <option value="canvas-2d">Canvas 2D</option>
                      <option value="world-3d">World 3D</option>
                    </select>
                  ) : null}
                </>
              }
              edit={edit}
              space={space}
              treeCollapsed={treeCollapsed}
              inspectorCollapsed={inspectorCollapsed}
              onToggleTree={toggleTree}
              onToggleInspector={toggleInspector}
              showGrid={showGrid}
              onToggleGrid={() => setShowGrid((value) => !value)}
              viewportTool={viewportTool}
              rawPivotEligible={rawPivotEligible}
              pivotEnabled={pivotEnabled}
              pivotEligible={pivotEligible}
              canvasGroup={canvasGroup}
              multiple={multiple}
              selectedHandleDimensions={selectedHandle?.dimensions}
              orientation={orientation}
              onSelectTool={(value) => {
                if (canvasGroup || (multiple && value === 'pivot')) return;
                setTool(value);
                setAxis('free');
                setPivotEdit(false);
              }}
              onChangeOrientation={setOrientation}
              onTogglePivotEdit={() => {
                if (tool === 'pivot') setTool('select');
                setPivotEdit(!pivotEnabled);
              }}
              axis={axis}
              onChangeAxis={setAxis}
              snap={snap}
              onToggleSnap={() =>
                setSnapBySpace((previous) => ({
                  ...previous,
                  [snapSpace]: {
                    ...previous[snapSpace],
                    enabled: !previous[snapSpace].enabled,
                  },
                }))
              }
              onChangeSnap={(next) =>
                setSnapBySpace((previous) => ({ ...previous, [snapSpace]: next }))
              }
              onFrame={() => {
                const configuration = configRef.current;
                if (lease && configuration)
                  void lease
                    .send((controller) => {
                      controller.sendStageInput({
                        kind: 'frame',
                        configurationId: configuration.configurationId,
                        routeId: configuration.routeId,
                      });
                      return Promise.resolve();
                    })
                    .catch(() => undefined);
              }}
              onResetView={() => {
                if (lease)
                  void lease
                    .send((controller) => controller.resetStageWorkspaceCamera())
                    .catch(() => undefined);
              }}
              inspection={inspection}
              inspectionSnapshot={inspectionSnapshot}
              onChangeInspection={setInspection}
              onResetInspection={() => setInspection(defaultStageViewportInspectionOptions())}
            />
            {layers.some(
              ({ node }) =>
                node.audioSource || (node.visual?.kind === 'video' && node.visual.audio),
            ) && (
              <div className="flex flex-wrap items-center gap-1 border-b px-2 py-1 text-xs">
                <select
                  aria-label={t('stageInspector.visual.auditionCamera')}
                  className="rounded border border-input bg-background px-1"
                  value={audioCamera}
                  onChange={(event) =>
                    setAudioCamera(
                      event.currentTarget.value === 'workspace' ? 'workspace' : 'authored',
                    )
                  }
                >
                  <option value="authored">{t('stageInspector.visual.authoredAudioCamera')}</option>
                  <option value="workspace">
                    {t('stageInspector.visual.workspaceAudioCamera')}
                  </option>
                </select>
                {audioActions.map((action) => (
                  <button
                    key={action}
                    type="button"
                    className="rounded px-2 py-1 hover:bg-accent disabled:opacity-50"
                    disabled={!lease || !residentGeneration || !persistentActive}
                    onClick={() => auditionAudio(action)}
                  >
                    {t(`stageInspector.visual.audioAction.${action}`)}
                  </button>
                ))}
              </div>
            )}
            {(() => {
              const selectedHasAudio = Boolean(
                selectedAudioNode?.audioSource ||
                (selectedAudioNode?.visual?.kind === 'video' && selectedAudioNode.visual.audio),
              );
              const matchingAudioReadouts =
                inspectionSnapshot?.selectionPath.length &&
                inspectionSnapshot.audioReadouts.length &&
                JSON.stringify(inspectionSnapshot.selectionPath) === selection?.key
                  ? inspectionSnapshot.audioReadouts
                  : null;
              if (!matchingAudioReadouts && !selectedHasAudio) return null;
              return (
                <ul className="min-h-6 space-y-1 border-b px-3 py-1 text-xs text-muted-foreground">
                  {matchingAudioReadouts?.map((readout) => (
                    <li key={readout}>{readout}</li>
                  ))}
                </ul>
              );
            })()}
            <StageRoomContextBar
              missing={missingSurfaces}
              contexts={roomContexts}
              selected={roomContext}
              rooms={compositionUses}
              onSelect={setRoomSelection}
            />
            {modelAudition && (
              <div className="flex items-center justify-between border-b px-3 py-1 text-xs">
                <span>
                  Audition:{' '}
                  {'clip' in modelAudition ? modelAudition.clip : t('stageModel.auditionLayers')}
                </span>
                <button
                  type="button"
                  className="rounded px-2 py-1 hover:bg-accent"
                  onClick={() => setAudition(null)}
                >
                  {t('stageModel.stopAudition')}
                </button>
              </div>
            )}
            {!edit &&
              !layeredAudition &&
              lease &&
              residentGeneration &&
              project &&
              layers.some(({ node }) => node.controller || node.model) && (
                <FocusedControllerControls
                  key={`${rootKind}:${stageId}`}
                  lease={lease}
                  generation={residentGeneration}
                  pending={!generation}
                  project={project}
                  contract={activity}
                  timelinePlaying={timelinePlaying}
                  onError={setError}
                  modelOnly={!layers.some(({ node }) => !!node.controller)}
                />
              )}
            <Group
              orientation="vertical"
              className="min-h-0 flex-1"
              defaultLayout={timelineDefaultLayout}
              onLayoutChanged={onTimelineLayoutChanged}
            >
              <Panel id="canvas" minSize="100px">
                <div className="relative flex h-full min-h-0 flex-col">
                  {recording && (
                    <div
                      role="status"
                      className="pointer-events-none absolute top-2 left-2 z-20 max-w-80 rounded bg-destructive px-2 py-1 text-xs text-white"
                    >
                      <p className="font-medium">
                        {t('motionRecord.active', {
                          track: recording.track,
                          time: recording.timeMs,
                        })}
                      </p>
                      {recording.unrecorded && (
                        <p>
                          {t('motionRecord.baseChanged', {
                            reason: t(`motionRecord.reason.${recording.unrecorded}`),
                          })}
                        </p>
                      )}
                    </div>
                  )}
                  {proof && presented && previewLoading ? (
                    <div className="pointer-events-none absolute top-2 right-2 z-20">
                      <StagePreviewStatus
                        showVideoHint={
                          visibleVideoAssetIds.size > 0 &&
                          (pendingVideos.length > 0 ||
                            backgroundTasks.some(
                              (task) =>
                                task.assetId &&
                                visibleVideoAssetIds.has(task.assetId) &&
                                (task.state === 'queued' || task.state === 'preparing'),
                            ))
                        }
                        compact
                      />
                    </div>
                  ) : null}
                  <DerivedPreviewPane
                    simulationControls
                    revealFocusedDocument={presented}
                    loadingIndicator={
                      !proof || !presented ? (
                        <StagePreviewStatus
                          showVideoHint={
                            visibleVideoAssetIds.size > 0 &&
                            (pendingVideos.length > 0 ||
                              backgroundTasks.some(
                                (task) =>
                                  task.assetId &&
                                  visibleVideoAssetIds.has(task.assetId) &&
                                  (task.state === 'queued' || task.state === 'preparing'),
                              ) ||
                              [...visibleVideoAssetIds].some(
                                (id) =>
                                  !backgroundTasks.some(
                                    (task) => task.assetId === id && task.state === 'ready',
                                  ),
                              ))
                          }
                        />
                      ) : undefined
                    }
                    onLoadingChange={setPreviewLoading}
                    onPendingVideosChange={setPendingVideos}
                    ownerTabId={tab.id}
                    previewMode="stage"
                    shortcutFrameMode={edit ? 'edit' : 'interactive'}
                    className="min-h-0 flex-1 bg-zinc-950"
                    root={root}
                    inputs={inputs}
                    onLease={handleLease}
                    onFocusedDocumentApplied={handleApplied}
                    prepareOverlayRetirement={prepareOverlayRetirement}
                    onFocusedDocumentFailure={handlePreviewFailure}
                  />
                </div>
              </Panel>
              <PanelResizeSeparator
                orientation="vertical"
                aria-label={t('stageShell.resizeTimeline')}
                disabled={timelineCollapsed}
                className={timelineCollapsed ? 'pointer-events-none h-0 bg-transparent' : undefined}
              />
              <Panel
                id="timeline"
                panelRef={timelinePanel}
                collapsible
                collapsedSize="0%"
                defaultSize={`${timelineDefaultLayout.timeline ?? 0}%`}
                minSize="100px"
                onResize={(size) => setTimelineCollapsed(size.asPercentage === 0)}
              >
                <MotionTrackTimeline
                  key={
                    stageId +
                    ':' +
                    (layeredAudition
                      ? JSON.stringify([
                          layeredAudition.nodePath,
                          layeredAudition.assetId,
                          layeredAudition.sourceRevision,
                        ])
                      : modelAudition
                        ? JSON.stringify(modelAudition)
                        : '')
                  }
                  owner={{ collection, id: stageId }}
                  tracks={stage.data.motionTracks ?? []}
                  nodes={stage.data.nodes}
                  inputs={stage.data.kind === 'composition' ? stage.data.inputs : undefined}
                  edit={edit}
                  // The video transport owns the preview clock while the timeline is hidden.
                  lease={edit && hasVideo && timelineCollapsed && !modelAudition ? null : lease}
                  generation={residentGeneration}
                  previewDurationMs={modelAudition ? audition?.durationMs : undefined}
                  autoPlay={!!modelAudition && !layeredAudition}
                  liveModelAudition={!!layeredAudition}
                  initialSampleTimeMs={edit && hasVideo ? 0 : null}
                  holdReplay={playAllVideos}
                  onPlayingChange={setTimelinePlaying}
                  reveal={timelineReveal}
                  onRevealed={clearTimelineReveal}
                  testInputs={composition?.testInputs}
                  onError={setError}
                />
              </Panel>
            </Group>
            <button
              type="button"
              className="flex shrink-0 items-center justify-between border-t bg-muted/20 px-2.5 py-1 text-left text-xs text-muted-foreground transition-colors hover:bg-muted/50 hover:text-foreground"
              aria-expanded={!timelineCollapsed}
              onClick={toggleTimeline}
            >
              <span>
                {t(modelAudition ? 'stageShell.timelineAudition' : 'stageShell.timeline', {
                  count: trackCount,
                })}
              </span>
              {timelineCollapsed ? (
                <ChevronUp className="size-3.5" aria-hidden="true" />
              ) : (
                <ChevronDown className="size-3.5" aria-hidden="true" />
              )}
            </button>
          </main>
        </Panel>
        <PanelResizeSeparator
          orientation="horizontal"
          aria-label={t('stageShell.resizeInspector')}
        />
        <Panel
          id="inspector"
          panelRef={inspectorPanel}
          defaultSize="320px"
          minSize="180px"
          collapsible
          collapsedSize="0%"
          onResize={(size) => setInspectorCollapsed(size.asPercentage === 0)}
        >
          <aside ref={inspectorRef} className="h-full overflow-auto p-2 text-xs">
            <h2 className="sr-only">Inspector</h2>
            {error && (
              <div
                role="alert"
                className="mb-2 rounded border border-destructive/40 bg-destructive/10 p-2 text-xs text-destructive"
              >
                <div className="flex items-start justify-between gap-1.5">
                  <p className="min-w-0 flex-1 break-words font-medium">
                    {(() => {
                      const detailStart = error.indexOf(' (scope=');
                      const firstLine = error.split('\n')[0] ?? error;
                      if (detailStart > 0 && detailStart < firstLine.length) {
                        return firstLine.slice(0, detailStart);
                      }
                      return firstLine.length > 180 ? `${firstLine.slice(0, 180)}…` : firstLine;
                    })()}
                  </p>
                  <button
                    type="button"
                    aria-label="Dismiss error"
                    onClick={() => setError(null)}
                    className="shrink-0 rounded p-0.5 text-destructive/80 hover:bg-destructive/15 hover:text-destructive"
                  >
                    <X className="size-3.5" />
                  </button>
                </div>
                {(error.includes('\n') || error.includes(' (scope=') || error.length > 180) && (
                  <details className="mt-1">
                    <summary className="cursor-pointer select-none text-[11px] opacity-80 hover:opacity-100">
                      Details
                    </summary>
                    <pre className="mt-1 max-h-40 overflow-auto whitespace-pre-wrap break-all rounded bg-background/60 p-1.5 font-mono text-[10px] text-destructive/90">
                      {error}
                    </pre>
                  </details>
                )}
              </div>
            )}
            {!selection && (
              <StageRootInspector
                project={project}
                stageId={stageId}
                label={stage.label}
                data={stage.data}
                space={space}
                edit={edit}
                inlineStageId={inlineStageId}
                isComposition={Boolean(composition)}
                onError={setError}
                inspection={{
                  target: inspection.output,
                  report: inspectionSnapshot?.output ?? null,
                  onChange: (output) => setInspection((current) => ({ ...current, output })),
                }}
              />
            )}
            {(() => {
              if (!selection) return null;
              const writableSelectedPaths = selectedKeys
                .map((key) => layers.find((layer) => layer.key === key))
                .filter((layer): layer is Layer => Boolean(layer && !layer.compositionId))
                .map((layer) => JSON.parse(layer.key) as string[]);
              if (selectedKeys.length > 1) {
                if (writableSelectedPaths.length >= 2) {
                  return (
                    <StageMultiSelectInspector
                      collection={collection}
                      recordId={stageId}
                      stage={stage.data.kind === 'stage' ? stage.data : undefined}
                      nodes={stage.data.nodes}
                      project={project}
                      selectedPaths={writableSelectedPaths}
                      edit={edit}
                      onSelectNode={selectNode}
                      onError={setError}
                    />
                  );
                }
                return (
                  <p className="text-muted-foreground">
                    {t('stageInspector.multiSelect.count', { count: selectedKeys.length })}
                  </p>
                );
              }

              const nodePath = JSON.parse(selection.key) as string[];
              const nodeReadOnly = !edit || Boolean(selection.compositionId);
              // While Record is on, the fields show the pose at the playhead.
              const node =
                recording && !nodeReadOnly
                  ? (findNodeAtPath(
                      recordedPose(project, collection, stageId, stage.data.nodes),
                      nodePath,
                    ) ?? selection.node)
                  : selection.node;
              const parentKey = JSON.stringify(nodePath.slice(0, -1));
              const parentNode = layers.find((layer) => layer.key === parentKey)?.node;
              const derivedPointerBounds = stageNodeHasPointerBounds(space, node);
              const defaultPointerBounds =
                node.bounds ??
                (space === 'world-3d'
                  ? { x: -0.5, y: -0.5, width: 1, height: 1 }
                  : { x: 0, y: 0, width: 100, height: 100 });
              const nodeFieldScope = {
                saveUnitId: owner!.saveUnitId,
                pathParts: [
                  ...(owner!.inline
                    ? [
                        'rooms',
                        stageId.split(':')[1]!,
                        'data',
                        'stages',
                        '@' + stageId.split(':')[2]!,
                        'inline',
                      ]
                    : owner!.dataPath),
                  ...nodePath.flatMap((id, index) => [
                    index === 0 ? 'nodes' : 'children',
                    '@' + id,
                  ]),
                ],
              };
              const hasVisual = Boolean(
                node.visual || node.visualOutput || node.visualColor || node.materialApplication,
              );
              const hasInputRegions = Boolean(
                node.inputRegion || (node.inputRegions && node.inputRegions.length > 0),
              );
              const hasReactiveDrivers = Boolean(
                node.reactiveDrivers && node.reactiveDrivers.length > 0,
              );
              const cameraProtected =
                stage.data.kind === 'stage' && isOutputCameraAncestor(stage.data, nodePath);
              const canFocusRegions =
                !composition &&
                !nodeReadOnly &&
                Boolean(project && captureStageVisualFocus(project, { stageId, nodePath }));

              const applyMotion = async (
                plan: () => ConvertPlan,
                label: string,
              ): Promise<boolean> => {
                if (nodeReadOnly) return false;
                try {
                  const { motion, motionTracks, lane, record } = plan();
                  const result = await commitNodeMotion(
                    collection,
                    stageId,
                    nodePath,
                    { motion: node.motion, motionTracks: stage.data.motionTracks },
                    { motion, motionTracks },
                    label,
                    record,
                  );
                  if (!result.ok) {
                    setError(result.diagnostics[0]?.message ?? t('stageAttachments.rejected'));
                    return false;
                  }
                  setError(null);
                  if (lane) {
                    if (timelineCollapsed) toggleTimeline();
                    setTimelineReveal(lane);
                  }
                  return true;
                } catch (reason: unknown) {
                  setError(reason instanceof Error ? reason.message : String(reason));
                  return false;
                }
              };

              const applyNodePatch = async (
                patch: Partial<StageNodeData>,
                label: string,
              ): Promise<boolean> => {
                if (nodeReadOnly) return false;
                try {
                  const result = await commitSpatialNodeFieldsPatch(
                    collection,
                    stageId,
                    nodePath,
                    patch,
                    label,
                  );
                  if (!result.ok) {
                    setError(result.diagnostics[0]?.message ?? t('stageAttachments.rejected'));
                    return false;
                  }
                  setError(null);
                  return true;
                } catch (reason: unknown) {
                  setError(reason instanceof Error ? reason.message : String(reason));
                  return false;
                }
              };

              const setInput = async (name: string, source: MountInputSource | undefined) => {
                if (nodeReadOnly) return false;
                transientScrub.markCommitted(true);
                const ok = composition
                  ? await applyNodePatch(
                      parameterPatch(node, `inputs.${name}`, { value: source }),
                      t('stageInspector.commands.editMountedInput'),
                    )
                  : await setMountedInput(name, source);
                if (!ok) transientScrub.cancel();
                return ok;
              };
              const scrubInput = (name: string, value: CompositionValue) => {
                // A patch cannot add a member to an `inputs` object that the document omits.
                const first = Object.keys(node.inputs ?? {}).length === 0;
                transientScrub.previewOps([
                  first
                    ? { op: 'add', path: '/inputs', value: { [name]: value } }
                    : { op: 'add', path: `/inputs/${name}`, value },
                ]);
              };

              const applyGpuAttachment = async (
                spec: GpuAttachmentSpec,
                label: string,
              ): Promise<boolean> => {
                if (nodeReadOnly) return false;
                try {
                  const result = await commitSpatialNodeGpuAttachment(
                    collection,
                    stageId,
                    nodePath,
                    spec,
                    label,
                  );
                  if (!result.ok) {
                    setError(result.diagnostics[0]?.message ?? t('stageAttachments.rejected'));
                    return false;
                  }
                  setError(null);
                  return true;
                } catch (reason: unknown) {
                  setError(reason instanceof Error ? reason.message : String(reason));
                  return false;
                }
              };

              const removeAttachment = (patch: Partial<StageNodeData>, nameKey: string) => {
                void applyNodePatch(
                  patch,
                  t('stageInspector.commands.removeAttachment', { name: t(nameKey) }),
                );
              };

              const onWorldField = <K extends 'light' | 'mesh' | 'model'>(
                field: K,
                value: StageNodeData[K],
              ) => {
                void commitSpatialNodeField(
                  collection,
                  stageId,
                  nodePath,
                  field,
                  node[field],
                  value,
                  t('stageAttachments.edit'),
                )
                  .then((result) =>
                    setError(
                      result.ok
                        ? null
                        : (result.diagnostics[0]?.message ?? t('stageAttachments.rejected')),
                    ),
                  )
                  .catch((reason: unknown) =>
                    setError(reason instanceof Error ? reason.message : String(reason)),
                  );
              };

              const onNodeChange = (change: (current: StageNodeData) => StageNodeData) => {
                void commitSpatialNodes(
                  collection,
                  stageId,
                  stage.data.nodes,
                  (nodes) =>
                    editSpatialChildren(nodes, nodePath.slice(0, -1), (siblings) =>
                      siblings.map((item) => (item.id === nodePath.at(-1) ? change(item) : item)),
                    ),
                  t('stageAttachments.edit'),
                )
                  .then((result) =>
                    setError(
                      result.ok
                        ? null
                        : (result.diagnostics[0]?.message ?? t('stageAttachments.rejected')),
                    ),
                  )
                  .catch((reason: unknown) =>
                    setError(reason instanceof Error ? reason.message : String(reason)),
                  );
              };

              const inspector = (
                <div className="space-y-1.5">
                  <NodeInspectorHeader
                    key={`header:${selection.key}`}
                    collection={collection}
                    recordId={stageId}
                    nodes={stage.data.nodes}
                    node={node}
                    nodePath={nodePath}
                    project={project}
                    readOnly={nodeReadOnly}
                    onRenamed={(newPath) => selectNode(JSON.stringify(newPath))}
                    onPreviewVisibility={previewVisibility}
                    onError={setError}
                  />

                  {selection.compositionId && (
                    <p className="text-muted-foreground">
                      Composition: {selection.compositionId} (read-only)
                    </p>
                  )}
                  {selectedHandle && (
                    <p className="text-muted-foreground">
                      Exposed input: {selectedHandle.name} ({selectedHandle.field}). Viewport edits
                      write to the mounted Stage input only.
                    </p>
                  )}

                  <StageTransformInspector
                    key={`transform:${selection.key}`}
                    node={node}
                    space={space}
                    project={project}
                    disabled={nodeReadOnly}
                    readout={readout}
                    boundsReadout={boundsReadout}
                    transientScrub={nodeReadOnly ? undefined : transientScrub}
                    onCommitTransform={async (nextTransform) => {
                      if (nodeReadOnly) return false;
                      try {
                        const result = await commitSpatialNodeTransform(
                          collection,
                          stageId,
                          nodePath,
                          node.transform,
                          nextTransform,
                          t('stageInspector.commands.editTransform'),
                        );
                        if (!result.ok) {
                          setError(
                            result.diagnostics[0]?.message ?? t('stageAttachments.rejected'),
                          );
                          return false;
                        }
                        setError(null);
                        return true;
                      } catch (reason: unknown) {
                        setError(reason instanceof Error ? reason.message : String(reason));
                        return false;
                      }
                    }}
                    onCommitLayering={(patch) =>
                      applyNodePatch(patch, t('stageInspector.commands.editLayering'))
                    }
                  />

                  {project &&
                    space === 'world-3d' &&
                    (parentNode?.model ||
                      castEntriesAtPath(
                        stage.data.kind === 'stage' ? stage.data : undefined,
                        nodePath.slice(0, -1),
                      ).length > 0 ||
                      node.modelSocket) && (
                    <StageModelSocketField
                      key={`socket:${selection.key}`}
                      node={node}
                      parent={parentNode}
                      project={project}
                      stage={stage.data.kind === 'stage' ? stage.data : undefined}
                      parentPath={nodePath.slice(0, -1)}
                      disabled={nodeReadOnly}
                      onCommit={(modelSocket) =>
                        applyNodePatch(
                          { modelSocket },
                          t('stageInspector.commands.editModelSocket'),
                        )
                      }
                    />
                  )}

                  {hasVisual && (
                    <InspectorSection
                      title={t('stageInspector.attachments.visual')}
                      parameters={['visual.', 'materialApplication.']}
                      icon={<Image className="size-3.5 text-emerald-500" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                {
                                  visual: undefined,
                                  visualOutput: undefined,
                                  visualColor: undefined,
                                  materialApplication: undefined,
                                  sourceUv: undefined,
                                  visualClock: undefined,
                                  visualOpacity: undefined,
                                  scrollPerSecond: undefined,
                                },
                                'stageInspector.attachments.visual',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.visual'),
                      })}
                    >
                      <StageVisualInspector
                        key={`visual:${selection.key}`}
                        surfaces={surfaceIds}
                        siblings={siblings}
                        node={node}
                        space={space}
                        project={project}
                        disabled={nodeReadOnly}
                        canFocusRegions={canFocusRegions}
                        onFocusRegions={() => {
                          useHotspotFocusStore.getState().startStageVisual(tab.id, {
                            stageId,
                            nodePath,
                          });
                        }}
                        onCreateAnimationFromVideo={
                          nodeReadOnly ? undefined : () => createAnimationFromVideo(nodePath)
                        }
                        videoAudioScope={
                          owner && !nodeReadOnly
                            ? {
                                ...(owner.inline
                                  ? { collection: 'rooms', recordId: stageId.split(':')[1]! }
                                  : { collection, recordId: stageId }),
                                pathParts: [
                                  ...(owner.inline
                                    ? ['stages', '@' + stageId.split(':')[2]!, 'inline']
                                    : []),
                                  ...nodePath.flatMap((id, index) => [
                                    index === 0 ? 'nodes' : 'children',
                                    '@' + id,
                                  ]),
                                  'visual',
                                  'audio',
                                ],
                              }
                            : undefined
                        }
                        transientScrub={nodeReadOnly ? undefined : transientScrub}
                        videoPreview={
                          edit &&
                          !selection.compositionId &&
                          resolveSelectedStageVideo(project, node, nodePath) ? (
                            <StageVideoTransport
                              project={project}
                              projectSessionId={useProjectStore.getState().projectSessionId}
                              selectedNode={node}
                              selectedNodePath={nodePath}
                              lease={lease}
                              generation={residentGeneration}
                              positionMs={videoPreviewPositions[selection.key] ?? 0}
                              playAllStartedAtMs={playAllStartedAtMs}
                              playAllOffsetMs={
                                playAllResumesPictures ? videoPreviewPositions[selection.key] : 0
                              }
                              onPositionChange={(nextMs) =>
                                setVideoPreviewPositions((previous) => ({
                                  ...previous,
                                  [selection.key]: nextMs,
                                }))
                              }
                              onScrubStart={() => {
                                if (playAllStartedAtMs === null) return;
                                setPlayAllStartedAtMs(null);
                                setVideoPreviewPositions({});
                                if (lease && residentGeneration) {
                                  const seq = nextVideoPreviewSampleSeq();
                                  void lease
                                    .send((controller) =>
                                      controller.setFocusedPreviewSampleTime(
                                        residentGeneration,
                                        seq,
                                        0,
                                      ),
                                    )
                                    .catch((reason: unknown) =>
                                      setError(
                                        reason instanceof Error ? reason.message : String(reason),
                                      ),
                                    );
                                }
                              }}
                              onError={setError}
                            />
                          ) : undefined
                        }
                        onCommitPatch={(patch) =>
                          applyNodePatch(patch, t('stageInspector.commands.editVisual'))
                        }
                      />
                    </InspectorSection>
                  )}

                  {node.mesh && (
                    <InspectorSection
                      title={t('stageInspector.attachments.mesh')}
                      parameters={['materialApplication.']}
                      icon={<Box className="size-3.5 text-indigo-500" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { mesh: undefined },
                                'stageInspector.attachments.mesh',
                              )
                      }
                      removeDisabled={Boolean(node.layoutSurface)}
                      removeTitle={
                        node.layoutSurface
                          ? t('stageInspector.meshRequiredByLayoutSurface')
                          : undefined
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.mesh'),
                      })}
                    >
                      <StageMeshInspector
                        key={`mesh:${selection.key}`}
                        surfaces={surfaceIds}
                        siblings={siblings}
                        node={node}
                        mesh={node.mesh}
                        project={project}
                        disabled={nodeReadOnly}
                        transientScrub={nodeReadOnly ? undefined : transientScrub}
                        onCommit={async (nextMesh) => {
                          if (nodeReadOnly) return false;
                          try {
                            const result = await commitSpatialNodeField(
                              collection,
                              stageId,
                              nodePath,
                              'mesh',
                              node.mesh,
                              nextMesh,
                              t('stageInspector.commands.editMesh'),
                            );
                            setError(
                              result.ok
                                ? null
                                : (result.diagnostics[0]?.message ??
                                    t('stageAttachments.rejected')),
                            );
                            return result.ok;
                          } catch (reason: unknown) {
                            setError(reason instanceof Error ? reason.message : String(reason));
                            return false;
                          }
                        }}
                      />
                    </InspectorSection>
                  )}

                  {space === 'world-3d' && node.model && project && (
                    <InspectorSection
                      title={t('stageInspector.attachments.model')}
                      parameters={['model.']}
                      icon={<Cuboid className="size-3.5 text-purple-500" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { model: undefined },
                                'stageInspector.attachments.model',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.model'),
                      })}
                    >
                      <StageNodePickerContext.Provider
                        value={{ nodes: layers, picking, begin: beginPick, cancel: cancelPick }}
                      >
                        <StageModelInspector
                          key={`model:${selection.key}`}
                          node={node}
                          hideHeader
                          pickedNode={
                            modelDrill?.key === selection.key &&
                            modelDrill.revision === proof?.result.revision
                              ? modelDrill.index
                              : undefined
                          }
                          project={project}
                          onShadowsChange={
                            selection.compositionId
                              ? undefined
                              : (patch) => onWorldField('model', { ...node.model!, ...patch })
                          }
                          auditionLayers={
                            layeredAudition &&
                            JSON.stringify(layeredAudition.nodePath) === selection.key &&
                            layeredAudition.assetId === node.model.asset.$ref.id
                              ? layeredAudition.layers
                              : undefined
                          }
                          onAuditionLayers={
                            selection.compositionId
                              ? undefined
                              : (audLayers, assetId, sourceRevision, durationMs) => {
                                  setAudition({
                                    request: {
                                      nodePath,
                                      assetId,
                                      sourceRevision,
                                      layers: audLayers,
                                    },
                                    durationMs,
                                  });
                                  setEdit(false);
                                }
                          }
                          onAudition={
                            selection.compositionId
                              ? undefined
                              : (clip, assetId, sourceRevision, durationMs) => {
                                  setAudition({
                                    request: {
                                      nodePath,
                                      assetId,
                                      sourceRevision,
                                      clip,
                                    },
                                    durationMs,
                                  });
                                  setEdit(false);
                                }
                          }
                          disabled={nodeReadOnly}
                          transientScrub={nodeReadOnly ? undefined : transientScrub}
                          onError={setError}
                          onCommit={async (model, transform) => {
                            if (nodeReadOnly) return false;
                            const result = await commitSpatialNodeField(
                              collection,
                              stageId,
                              nodePath,
                              'model',
                              node.model,
                              model,
                              t('stageModel.editCommand'),
                              transform ? { before: node.transform, after: transform } : undefined,
                            );
                            if (!result.ok)
                              setError(
                                result.diagnostics[0]?.message ?? t('stageModel.unavailable'),
                              );
                            return result.ok;
                          }}
                          onRegion={async (field, value) => {
                            if (nodeReadOnly) return false;
                            const result = await commitSpatialNodeField(
                              collection,
                              stageId,
                              nodePath,
                              field,
                              node[field],
                              value,
                              t('stageModel.editCommand'),
                            );
                            setError(
                              result.ok
                                ? null
                                : (result.diagnostics[0]?.message ?? t('stageModel.unavailable')),
                            );
                            return result.ok;
                          }}
                        />
                      </StageNodePickerContext.Provider>
                    </InspectorSection>
                  )}

                  {node.text && project && (
                    <InspectorSection
                      title={t('stageInspector.attachments.text')}
                      parameters={['text.']}
                      icon={<Type className="size-3.5 text-cyan-500" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { text: undefined },
                                'stageInspector.attachments.text',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.text'),
                      })}
                    >
                      <StageTextInspector
                        key={selection.key}
                        text={node.text}
                        project={project}
                        disabled={nodeReadOnly}
                        hideHeader
                        onError={setError}
                        onChange={(text) => {
                          if (!stage || nodeReadOnly) return;
                          void commitSpatialNodes(
                            collection,
                            stageId,
                            stage.data.nodes,
                            (nodes) =>
                              editSpatialChildren(nodes, nodePath.slice(0, -1), (siblings) =>
                                siblings.map((item) =>
                                  item.id === nodePath.at(-1) ? { ...item, text } : item,
                                ),
                              ),
                            'Edit Stage Text',
                          )
                            .then((result) =>
                              setError(
                                result.ok
                                  ? null
                                  : (result.diagnostics[0]?.message ?? 'Text edit rejected.'),
                              ),
                            )
                            .catch((reason: unknown) =>
                              setError(reason instanceof Error ? reason.message : String(reason)),
                            );
                        }}
                      />
                    </InspectorSection>
                  )}

                  {node.camera && (
                    <InspectorSection
                      title={t('stageInspector.attachments.camera')}
                      icon={<Camera className="size-3.5 text-sky-500" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { camera: undefined },
                                'stageInspector.attachments.camera',
                              )
                      }
                      removeDisabled={cameraProtected}
                      removeTitle={
                        cameraProtected ? t('stageInspector.cameraProtectedByOutput') : undefined
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.camera'),
                      })}
                    >
                      <StageCameraInspector
                        key={`camera:${selection.key}`}
                        camera={node.camera}
                        space={space}
                        pivot={node.transform?.pivot}
                        disabled={nodeReadOnly}
                        isStage={!composition && stage.data.kind === 'stage'}
                        isActiveViewportCamera={
                          !composition &&
                          stage.data.kind === 'stage' &&
                          isActiveViewportCamera(stage.data, nodePath)
                        }
                        transientScrub={nodeReadOnly ? undefined : transientScrub}
                        onCommit={(nextCamera) =>
                          applyNodePatch(
                            { camera: nextCamera },
                            t('stageInspector.commands.editCamera'),
                          )
                        }
                        onSetActiveViewportCamera={
                          !composition && stage.data.kind === 'stage'
                            ? async () => {
                                if (nodeReadOnly) return false;
                                try {
                                  const result = await commitSetActiveViewportCamera(
                                    stageId,
                                    nodePath,
                                    t('stageInspector.commands.setActiveCamera'),
                                  );
                                  setError(
                                    result.ok
                                      ? null
                                      : (result.diagnostics[0]?.message ??
                                          t('stageAttachments.rejected')),
                                  );
                                  return result.ok;
                                } catch (reason: unknown) {
                                  setError(
                                    reason instanceof Error ? reason.message : String(reason),
                                  );
                                  return false;
                                }
                              }
                            : undefined
                        }
                      />
                    </InspectorSection>
                  )}

                  {space === 'world-3d' && node.light && (
                    <InspectorSection
                      title={t('stageInspector.attachments.light')}
                      parameters={['light.']}
                      icon={<Sun className="size-3.5 text-amber-400" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { light: undefined },
                                'stageInspector.attachments.light',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.light'),
                      })}
                    >
                      <StageLightInspector
                        key={`light:${selection.key}`}
                        light={node.light}
                        disabled={nodeReadOnly}
                        transientScrub={nodeReadOnly ? undefined : transientScrub}
                        onCommit={async (nextLight) => {
                          if (nodeReadOnly) return false;
                          try {
                            const result = await commitSpatialNodeField(
                              collection,
                              stageId,
                              nodePath,
                              'light',
                              node.light,
                              nextLight,
                              t('stageInspector.commands.editLight'),
                            );
                            setError(
                              result.ok
                                ? null
                                : (result.diagnostics[0]?.message ??
                                    t('stageAttachments.rejected')),
                            );
                            return result.ok;
                          } catch (reason: unknown) {
                            setError(reason instanceof Error ? reason.message : String(reason));
                            return false;
                          }
                        }}
                      />
                    </InspectorSection>
                  )}

                  {/* A flattened group accepts a blur binding without Compositing of its own. */}
                  {(node.compositing ||
                    node.bindings?.['compositing.blurRadius'] !== undefined) && (
                    <InspectorSection
                      title={t('stageInspector.attachments.compositing')}
                      parameters={['compositing.']}
                      icon={<Blend className="size-3.5 text-rose-400" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { compositing: undefined },
                                'stageInspector.attachments.compositing',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.compositing'),
                      })}
                    >
                      <StageCompositingInspector
                        key={`compositing:${selection.key}`}
                        node={node}
                        space={space}
                        project={project}
                        compositing={
                          liveEffectOverlay?.field === 'compositing' &&
                          liveEffectOverlay.compositing
                            ? liveEffectOverlay.compositing
                            : (node.compositing ?? {})
                        }
                        surfaces={surfaceIds}
                        siblings={siblings}
                        disabled={nodeReadOnly}
                        transientScrub={nodeReadOnly ? undefined : transientScrub}
                        onCommit={async (nextCompositing) => {
                          if (nodeReadOnly) return false;
                          try {
                            const result = await commitSpatialNodeField(
                              collection,
                              stageId,
                              nodePath,
                              'compositing',
                              node.compositing,
                              nextCompositing,
                              t('stageInspector.commands.editCompositing'),
                            );
                            setError(
                              result.ok
                                ? null
                                : (result.diagnostics[0]?.message ??
                                    t('stageAttachments.rejected')),
                            );
                            return result.ok;
                          } catch (reason: unknown) {
                            setError(reason instanceof Error ? reason.message : String(reason));
                            return false;
                          }
                        }}
                      />
                    </InspectorSection>
                  )}

                  {node.deformation && (
                    <InspectorSection
                      title={t('stageInspector.attachments.deformation')}
                      parameters={['deformation.']}
                      icon={<Waves className="size-3.5 text-teal-400" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { deformation: undefined },
                                'stageInspector.attachments.deformation',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.deformation'),
                      })}
                    >
                      <StageDeformationInspector
                        key={`deformation:${selection.key}`}
                        world={space === 'world-3d'}
                        project={project}
                        deformation={
                          liveEffectOverlay?.field === 'deformation' &&
                          liveEffectOverlay.deformation
                            ? liveEffectOverlay.deformation
                            : node.deformation
                        }
                        disabled={nodeReadOnly}
                        transientScrub={nodeReadOnly ? undefined : transientScrub}
                        onCommit={async (nextDeformation) => {
                          if (nodeReadOnly) return false;
                          try {
                            const result = await commitSpatialNodeField(
                              collection,
                              stageId,
                              nodePath,
                              'deformation',
                              node.deformation,
                              nextDeformation,
                              t('stageInspector.commands.editDeformation'),
                            );
                            setError(
                              result.ok
                                ? null
                                : (result.diagnostics[0]?.message ??
                                    t('stageAttachments.rejected')),
                            );
                            return result.ok;
                          } catch (reason: unknown) {
                            setError(reason instanceof Error ? reason.message : String(reason));
                            return false;
                          }
                        }}
                      />
                    </InspectorSection>
                  )}

                  {node.simulationSurface && project && (
                    <InspectorSection
                      title={t('stageInspector.attachments.simulationSurface')}
                      parameters={['simulationSurface.']}
                      icon={<Waves className="size-3.5 text-teal-400" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { simulationSurface: undefined },
                                'stageInspector.attachments.simulationSurface',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.simulationSurface'),
                      })}
                    >
                      <StageSimulationSurfaceInspector
                        key={selection.key}
                        surface={node.simulationSurface}
                        project={project}
                        scope={{
                          ...nodeFieldScope,
                          pathParts: [...nodeFieldScope.pathParts, 'simulationSurface'],
                        }}
                        disabled={nodeReadOnly}
                        derivedBounds={derivedPointerBounds}
                        defaultBounds={defaultPointerBounds}
                        nodePath={nodePath.join('/')}
                        onCommit={async (simulationSurface) => {
                          if (nodeReadOnly) return false;
                          try {
                            const result = await commitSpatialNodeField(
                              collection,
                              stageId,
                              nodePath,
                              'simulationSurface',
                              node.simulationSurface,
                              simulationSurface,
                              t('simulationSurface.edit'),
                            );
                            setError(
                              result.ok
                                ? null
                                : (result.diagnostics[0]?.message ??
                                    t('stageAttachments.rejected')),
                            );
                            return result.ok;
                          } catch (reason) {
                            setError(reason instanceof Error ? reason.message : String(reason));
                            return false;
                          }
                        }}
                      />
                    </InspectorSection>
                  )}

                  {node.particleEmitter && project && (
                    <InspectorSection
                      title={t('stageInspector.attachments.particleEmitter')}
                      parameters={['particleEmitter.']}
                      icon={<Sparkles className="size-3.5 text-amber-400" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { particleEmitter: undefined },
                                'stageInspector.attachments.particleEmitter',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.particleEmitter'),
                      })}
                    >
                      <StageParticleEmitterInspector
                        key={selection.key}
                        emitter={node.particleEmitter}
                        project={project}
                        scope={{
                          ...nodeFieldScope,
                          pathParts: [...nodeFieldScope.pathParts, 'particleEmitter'],
                        }}
                        disabled={nodeReadOnly}
                        derivedBounds={derivedPointerBounds}
                        defaultBounds={defaultPointerBounds}
                        onCommit={async (particleEmitter) => {
                          if (nodeReadOnly) return false;
                          try {
                            const result = await commitSpatialNodeField(
                              collection,
                              stageId,
                              nodePath,
                              'particleEmitter',
                              node.particleEmitter,
                              particleEmitter,
                              t('particleEmitter.edit'),
                            );
                            setError(
                              result.ok
                                ? null
                                : (result.diagnostics[0]?.message ??
                                    t('stageAttachments.rejected')),
                            );
                            return result.ok;
                          } catch (reason) {
                            setError(reason instanceof Error ? reason.message : String(reason));
                            return false;
                          }
                        }}
                      />
                    </InspectorSection>
                  )}

                  {node.audioSource && (
                    <InspectorSection
                      title={t('stageInspector.attachments.audioSource')}
                      parameters={['audioSource.']}
                      icon={<Volume2 className="size-3.5 text-sky-400" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { audioSource: undefined },
                                'stageInspector.attachments.audioSource',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.audioSource'),
                      })}
                    >
                      <StageAudioSourceInspector
                        key={`audioSource:${selection.key}`}
                        scope={{
                          ...(owner!.inline
                            ? { collection: 'rooms', recordId: stageId.split(':')[1]! }
                            : { collection, recordId: stageId }),
                          pathParts: [
                            ...(owner!.inline
                              ? ['stages', '@' + stageId.split(':')[2]!, 'inline']
                              : []),
                            ...nodePath.flatMap((id, index) => [
                              index === 0 ? 'nodes' : 'children',
                              '@' + id,
                            ]),
                            'audioSource',
                          ],
                        }}
                        canvas={space === 'canvas-2d'}
                        project={project}
                        source={node.audioSource}
                        disabled={nodeReadOnly}
                        onCommit={async (nextSource) => {
                          if (nodeReadOnly) return false;
                          try {
                            const result = await commitSpatialNodeField(
                              collection,
                              stageId,
                              nodePath,
                              'audioSource',
                              node.audioSource,
                              nextSource,
                              t('stageInspector.commands.editAudioSource'),
                            );
                            setError(
                              result.ok
                                ? null
                                : (result.diagnostics[0]?.message ??
                                    t('stageAttachments.rejected')),
                            );
                            return result.ok;
                          } catch (reason: unknown) {
                            setError(reason instanceof Error ? reason.message : String(reason));
                            return false;
                          }
                        }}
                      />
                    </InspectorSection>
                  )}

                  {node.layoutSurface && (
                    <InspectorSection
                      title={t('stageInspector.attachments.layoutSurface')}
                      icon={<Monitor className="size-3.5 text-indigo-500" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () => {
                              if (node.mesh?.primitive === 'plane') {
                                setPendingLayoutSurfaceRemove(nodePath);
                              } else {
                                removeAttachment(
                                  { layoutSurface: undefined },
                                  'stageInspector.attachments.layoutSurface',
                                );
                              }
                            }
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.layoutSurface'),
                      })}
                    >
                      <StageLayoutSurfaceInspector
                        key={`layoutSurface:${selection.key}`}
                        layoutSurface={node.layoutSurface}
                        meshSize={node.mesh?.primitive === 'plane' ? node.mesh.size : undefined}
                        project={project}
                        disabled={nodeReadOnly}
                        onCommit={(nextLayoutSurface) =>
                          applyNodePatch(
                            { layoutSurface: nextLayoutSurface },
                            t('stageInspector.commands.editLayoutSurface'),
                          )
                        }
                      />
                    </InspectorSection>
                  )}

                  {node.canvasLayout && (
                    <InspectorSection
                      title={t('stageInspector.attachments.canvasLayout')}
                      icon={<LayoutGrid className="size-3.5 text-indigo-500" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { canvasLayout: undefined },
                                'stageInspector.attachments.canvasLayout',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.canvasLayout'),
                      })}
                    >
                      <StageCanvasLayoutInspector
                        key={`canvasLayout:${selection.key}`}
                        canvasLayout={node.canvasLayout}
                        project={project}
                        disabled={nodeReadOnly}
                        onCommit={(nextCanvasLayout) =>
                          applyNodePatch(
                            { canvasLayout: nextCanvasLayout },
                            t('stageInspector.commands.editCanvasLayout'),
                          )
                        }
                      />
                    </InspectorSection>
                  )}

                  {node.composition && (
                    <InspectorSection
                      title={t('stageInspector.attachments.composition')}
                      parameters={['inputs.']}
                      icon={<Component className="size-3.5 text-violet-500" aria-hidden="true" />}
                      badge={
                        <span className="rounded bg-muted px-1 font-mono text-[10px] text-muted-foreground">
                          {node.composition.$ref.id}
                        </span>
                      }
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { composition: undefined, inputs: undefined },
                                'stageInspector.attachments.composition',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.composition'),
                      })}
                    >
                      {mountedComposition && project ? (
                        Object.keys(mountedComposition.data.inputs ?? {}).length > 0 ? (
                          <div className="space-y-1.5">
                            <div className="text-[11px] font-medium text-muted-foreground">
                              {t('stageInspector.compositionInstance.inputsHeading')}
                            </div>
                            {Object.entries(mountedComposition.data.inputs ?? {}).map(
                              ([name, declaration]) => (
                                <div
                                  key={name}
                                  className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0"
                                >
                                  <MountedInputField
                                    key={selection.key + name}
                                    name={name}
                                    declaration={declaration}
                                    source={node.inputs?.[name]}
                                    project={project}
                                    disabled={nodeReadOnly}
                                    onScrub={
                                      nodeReadOnly ? undefined : (value) => scrubInput(name, value)
                                    }
                                    onScrubCancel={nodeReadOnly ? undefined : transientScrub.cancel}
                                    onSource={(source) => setInput(name, source)}
                                  />
                                  <div className="flex flex-wrap items-center gap-1.5">
                                    {mountedHandles
                                      .filter((handle) => handle.name === name)
                                      .map((handle) => (
                                        <Button
                                          key={handle.name}
                                          type="button"
                                          size="xs"
                                          variant="outline"
                                          disabled={nodeReadOnly}
                                          onClick={() => {
                                            setTool(handleTool(handle.field));
                                            setAxis('free');
                                            selectNode(JSON.stringify(handle.nodePath));
                                          }}
                                        >
                                          {t('stageInspector.compositionInstance.editInViewport', {
                                            label: declaration.label ?? name,
                                          })}
                                        </Button>
                                      ))}
                                  </div>
                                </div>
                              ),
                            )}
                          </div>
                        ) : (
                          <p className="text-[11px] text-muted-foreground">
                            {t('stageInspector.compositionInstance.noInputs')}
                          </p>
                        )
                      ) : null}
                    </InspectorSection>
                  )}

                  {!selection.compositionId && project && hasInputRegions && (
                    <InspectorSection
                      title={t('stageInspector.attachments.inputRegions')}
                      icon={
                        <SquareDashedMousePointer
                          className="size-3.5 text-rose-500"
                          aria-hidden="true"
                        />
                      }
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { inputRegion: undefined, inputRegions: undefined },
                                'stageInspector.attachments.inputRegions',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.inputRegions'),
                      })}
                    >
                      <StageAttachmentInspector
                        key={`regions:${selection.key}`}
                        node={node}
                        nodePath={nodePath}
                        roots={stage.data.nodes}
                        space={space}
                        project={project}
                        sections={['inputRegions']}
                        disabled={nodeReadOnly}
                        onChange={onNodeChange}
                      />
                    </InspectorSection>
                  )}

                  {!selection.compositionId && node.colliders && (
                    <InspectorSection
                      title={t('stageInspector.attachments.colliders')}
                      icon={<BrickWall className="size-3.5 text-orange-400" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { colliders: undefined },
                                'stageInspector.attachments.colliders',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.colliders'),
                      })}
                    >
                      <StageColliderInspector
                        key={`colliders:${selection.key}`}
                        colliders={node.colliders}
                        space={space}
                        disabled={nodeReadOnly}
                        onCommit={async (colliders) => {
                          if (nodeReadOnly) return false;
                          try {
                            const result = await commitSpatialNodeField(
                              collection,
                              stageId,
                              nodePath,
                              'colliders',
                              node.colliders,
                              colliders,
                              t('stageInspector.commands.editColliders'),
                            );
                            setError(
                              result.ok
                                ? null
                                : (result.diagnostics[0]?.message ??
                                    t('stageAttachments.rejected')),
                            );
                            return result.ok;
                          } catch (reason: unknown) {
                            setError(reason instanceof Error ? reason.message : String(reason));
                            return false;
                          }
                        }}
                      />
                    </InspectorSection>
                  )}

                  {!selection.compositionId && project && node.dropSurface && (
                    <InspectorSection
                      title={t('stageInspector.attachments.dropSurface')}
                      icon={<Hand className="size-3.5 text-orange-500" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { dropSurface: undefined },
                                'stageInspector.attachments.dropSurface',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.dropSurface'),
                      })}
                    >
                      <StageAttachmentInspector
                        key={`drop:${selection.key}`}
                        node={node}
                        nodePath={nodePath}
                        roots={stage.data.nodes}
                        space={space}
                        project={project}
                        sections={['dropSurface']}
                        disabled={nodeReadOnly}
                        onChange={onNodeChange}
                      />
                    </InspectorSection>
                  )}

                  {!selection.compositionId && project && node.controller && (
                    <InspectorSection
                      title={t('stageInspector.attachments.controller')}
                      icon={<Code2 className="size-3.5 text-amber-500" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { controller: undefined },
                                'stageInspector.attachments.controller',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.controller'),
                      })}
                    >
                      <StageControllerInspector
                        key={`controller:${selection.key}`}
                        scope={{
                          saveUnitId: owner!.saveUnitId,
                          pathParts: [
                            ...(owner!.inline
                              ? [
                                  'rooms',
                                  stageId.split(':')[1]!,
                                  'data',
                                  'stages',
                                  '@' + stageId.split(':')[2]!,
                                  'inline',
                                ]
                              : owner!.dataPath),
                            ...nodePath.flatMap((id, index) => [
                              index === 0 ? 'nodes' : 'children',
                              '@' + id,
                            ]),
                            'controller',
                          ],
                        }}
                        value={node.controller}
                        project={project}
                        allowActivity={
                          !composition && stageActivityContracts(stage.data.nodes).length === 0
                        }
                        disabled={nodeReadOnly}
                        hideRemove
                        onError={setError}
                        onCommit={async (controller) => {
                          const result = await commitSpatialController(
                            collection,
                            stageId,
                            nodePath,
                            node.controller,
                            controller,
                            t('stageController.edit'),
                          );
                          if (!result.ok)
                            setError(
                              result.diagnostics[0]?.message ?? t('stageController.invalid'),
                            );
                          return result.ok;
                        }}
                      />
                    </InspectorSection>
                  )}

                  {!selection.compositionId && project && hasReactiveDrivers && (
                    <InspectorSection
                      title={t('stageInspector.attachments.reactiveDrivers')}
                      icon={<Activity className="size-3.5 text-teal-500" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                { reactiveDrivers: undefined },
                                'stageInspector.attachments.reactiveDrivers',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.reactiveDrivers'),
                      })}
                    >
                      <StageReactiveDriverInspector
                        key={`reactive:${selection.key}`}
                        node={node}
                        project={project}
                        scope={{
                          ...nodeFieldScope,
                          pathParts: [...nodeFieldScope.pathParts, 'reactiveDrivers'],
                        }}
                        derivedBounds={derivedPointerBounds}
                        defaultBounds={defaultPointerBounds}
                        disabled={nodeReadOnly}
                        hideHeader
                        onCommit={async (drivers) => {
                          try {
                            const result = await commitSpatialReactiveDrivers(
                              collection,
                              stageId,
                              nodePath,
                              node.reactiveDrivers,
                              drivers,
                              t('reactiveDrivers.edit'),
                            );
                            setError(
                              result.ok
                                ? null
                                : (result.diagnostics[0]?.message ?? t('reactiveDrivers.rejected')),
                            );
                            return result.ok;
                          } catch (reason) {
                            setError(reason instanceof Error ? reason.message : String(reason));
                            return false;
                          }
                        }}
                      />
                    </InspectorSection>
                  )}

                  {node.motion && (
                    <InspectorSection
                      title={t('stageInspector.attachments.motion')}
                      parameters={['motion.']}
                      icon={<Film className="size-3.5 text-emerald-500" aria-hidden="true" />}
                      onRemove={
                        nodeReadOnly
                          ? undefined
                          : () =>
                              removeAttachment(
                                removeAmbientMotion(node),
                                'stageInspector.attachments.motion',
                              )
                      }
                      removeLabel={t('stageInspector.removeAttachment', {
                        name: t('stageInspector.attachments.motion'),
                      })}
                    >
                      <StageAmbientMotionInspector
                        node={node}
                        tracks={ambientTrackOptions(project, stage.data.motionTracks ?? [])}
                        disabled={nodeReadOnly}
                        onPatch={(patch) => void applyNodePatch(patch, t('ambientMotion.edit'))}
                        onConvert={(plan, label) => void applyMotion(() => plan, label)}
                      />
                    </InspectorSection>
                  )}

                  {!selection.compositionId && (
                    <div className="pt-1">
                      <AddAttachmentPopover
                        collection={collection}
                        recordId={stageId}
                        space={space}
                        node={node}
                        allNodes={stage.data.nodes}
                        inlineTracks={stage.data.motionTracks ?? []}
                        project={project}
                        disabled={!edit}
                        onAddPatch={applyNodePatch}
                        onAddGpuAttachment={applyGpuAttachment}
                      />
                    </div>
                  )}
                </div>
              );
              const parameterContext: StageParameterContextValue | null =
                project && !nodeReadOnly
                  ? {
                      owner: {
                        project,
                        node,
                        nodePath,
                        nodes: stage.data.nodes,
                        motionTracks: stage.data.motionTracks ?? [],
                        space,
                        composition:
                          composition && stage.data.kind === 'composition'
                            ? {
                                inputs: stage.data.inputs ?? {},
                                testInputs: composition.testInputs,
                              }
                            : undefined,
                      },
                      tabId: tab.id,
                      onCommit: applyNodePatch,
                      onAnimate: applyMotion,
                      recordKey,
                      onKey: (path, track, label) => {
                        useMotionRecordStore
                          .getState()
                          .update(recordKey, { hold: motionTimeline(recordKey).hold + 1 });
                        void commitKey(collection, stageId, nodePath, path, track, label)
                          .then((result) =>
                            setError(
                              result.ok
                                ? null
                                : (result.diagnostics[0]?.message ??
                                    t('stageAttachments.rejected')),
                            ),
                          )
                          .catch((reason: unknown) =>
                            setError(reason instanceof Error ? reason.message : String(reason)),
                          );
                      },
                      onOpenInput: (name) => {
                        selectNode(undefined);
                        setOpenInput({ name });
                      },
                      reveal:
                        reveal && JSON.stringify(reveal.nodePath) === JSON.stringify(nodePath)
                          ? { path: reveal.target }
                          : null,
                      onRevealed: clearReveal,
                      onOpenProperty: (id) =>
                        navigateToWorkbenchTarget({ tab: buildVariablesEditorTab(id) }),
                    }
                  : null;
              return (
                <SimulationSurfaceOptions.Provider
                  value={
                    project && !nodeReadOnly
                      ? simulationSurfaceTargets(project, stage.data.nodes)
                      : []
                  }
                >
                  <StageParameterContext.Provider value={parameterContext}>
                    {inspector}
                  </StageParameterContext.Provider>
                </SimulationSurfaceOptions.Provider>
              );
            })()}
            {composition?.inspector(
              selection && !selection.compositionId
                ? (JSON.parse(selection.key) as string[])
                : null,
              setError,
              Boolean(selection?.compositionId),
              openInputUse,
            )}
          </aside>
        </Panel>
      </Group>

      <Dialog
        open={Boolean(pendingLayoutSurfaceRemove)}
        onOpenChange={(open) => {
          if (!open) setPendingLayoutSurfaceRemove(null);
        }}
      >
        <DialogContent className="sm:max-w-sm">
          <DialogHeader>
            <DialogTitle>{t('stageInspector.removeLayoutSurface.title')}</DialogTitle>
            <DialogDescription>
              {t('stageInspector.removeLayoutSurface.description')}
            </DialogDescription>
          </DialogHeader>
          <DialogFooter className="flex-col gap-1.5 sm:flex-col">
            <Button
              type="button"
              variant="destructive"
              onClick={() => {
                const targetPath = pendingLayoutSurfaceRemove;
                setPendingLayoutSurfaceRemove(null);
                if (!targetPath) return;
                void commitSpatialNodeFieldsPatch(
                  collection,
                  stageId,
                  targetPath,
                  { layoutSurface: undefined, mesh: undefined },
                  t('stageInspector.commands.removeAttachment', {
                    name: t('stageInspector.attachments.layoutSurface'),
                  }),
                )
                  .then((result) =>
                    setError(
                      result.ok
                        ? null
                        : (result.diagnostics[0]?.message ?? t('stageAttachments.rejected')),
                    ),
                  )
                  .catch((reason: unknown) =>
                    setError(reason instanceof Error ? reason.message : String(reason)),
                  );
              }}
            >
              {t('stageInspector.removeLayoutSurface.removeBoth')}
            </Button>
            <Button
              type="button"
              variant="outline"
              onClick={() => {
                const targetPath = pendingLayoutSurfaceRemove;
                setPendingLayoutSurfaceRemove(null);
                if (!targetPath) return;
                void commitSpatialNodeFieldsPatch(
                  collection,
                  stageId,
                  targetPath,
                  { layoutSurface: undefined },
                  t('stageInspector.commands.removeAttachment', {
                    name: t('stageInspector.attachments.layoutSurface'),
                  }),
                )
                  .then((result) =>
                    setError(
                      result.ok
                        ? null
                        : (result.diagnostics[0]?.message ?? t('stageAttachments.rejected')),
                    ),
                  )
                  .catch((reason: unknown) =>
                    setError(reason instanceof Error ? reason.message : String(reason)),
                  );
              }}
            >
              {t('stageInspector.removeLayoutSurface.removeOnly')}
            </Button>
            <Button
              type="button"
              variant="ghost"
              onClick={() => setPendingLayoutSurfaceRemove(null)}
            >
              {t('stageTree.confirmExternal.cancel')}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  );
}
