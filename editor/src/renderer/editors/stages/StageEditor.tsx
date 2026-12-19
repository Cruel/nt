import { Group, Panel } from 'react-resizable-panels';
import { useStageEditorLayout } from './useStageEditorLayout';
import { PanelResizeSeparator } from '@/components/resize-separator';
import {
  MousePointer2,
  Move,
  RotateCw,
  Scaling,
  Crosshair,
  Grid3X3,
  Focus,
  Maximize,
  Magnet,
  PanelLeft,
  PanelRight,
} from 'lucide-react';
import { Popover, PopoverTrigger, PopoverContent } from '@/components/ui/popover';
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
  useStageTransientScrub,
  type StageTransientScrubIdentity,
} from '@/preview/use-stage-transient-scrub';
import { subscribeStageViewportEvents } from '@/preview/stage-viewport-events';
import {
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
  isStageViewportSnapConfig,
  type StageViewportEditConfig,
  type ViewportBounds,
  type ViewportTransform,
} from '../../../shared/preview-protocol';
import { useProjectStore } from '@/project/project-store';
import { spatialEditOwner } from '@/project/spatial-edit-owner';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { SpatialNodeActions } from './SpatialNodeActions';
import {
  commitCanvasDrop,
  commitExpandInlineStage,
  expandedInlineStage,
  commitMountedCompositionInput,
  commitSpatialNodes,
  commitSpatialNodeField,
  commitStageToneMapping,
  commitStageSpringWind,
  commitSpatialController,
  commitSpatialReactiveDrivers,
  editSpatialChildren,
} from './spatial-record-editing';
import { StageTextInspector } from './StageTextInspector';
import { StageOwnershipPanel } from './StageOwnershipPanel';
import { SpringWindFields } from './HumanoidModelFields';
import { StageAttachmentInspector } from './StageAttachmentInspector';
import { StageModelInspector } from './StageModelInspector';
import { StageControllerInspector } from './StageControllerInspector';
import { StageReactiveDriverInspector } from './StageReactiveDriverInspector';
import { stageActivityContracts } from './stage-activity-contract';
import { HotspotFocusWorkspace } from '@/components/hotspots/HotspotFocusWorkspace';
import { useHotspotFocusStore } from '@/components/hotspots/hotspot-focus-store';
import { captureStageVisualFocus } from '@/components/hotspots/stage-visual-focus-session';
import { CompositionInputControl, type CompositionValue } from './CompositionInputControl';
import { MotionTrackTimeline } from './MotionTrackTimeline';
import { FocusedControllerControls } from './FocusedControllerControls';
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
  inspector: (selection: string[] | null, onError: (message: string | null) => void) => ReactNode;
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
  const rootKind = composition ? 'composition-preview' : 'stage-preview';
  const compositionSpace = composition?.space;
  const compositionTestInputs = composition?.testInputs;
  const trackCount = stage?.data.motionTracks?.length ?? 0;
  const [edit, setEdit] = useState(true);
  const [snapSettingsOpen, setSnapSettingsOpen] = useState(false);
  const [audition, setAudition] = useState<{ request: ModelAudition; durationMs: number } | null>(
    null,
  );
  const modelAudition = edit ? undefined : audition?.request;
  const {
    shellLayout,
    timelineLayout,
    treePanel,
    inspectorPanel,
    timelinePanel,
    timelineCollapsed,
    setTimelineCollapsed,
  } = useStageEditorLayout(trackCount, !!modelAudition);
  const layeredAudition = modelAudition && 'layers' in modelAudition ? modelAudition : undefined;
  const inputs = useMemo(
    () =>
      compositionSpace
        ? {
            space: compositionSpace,
            testInputs: compositionTestInputs,
            sampleTimeMs: null,
            ...(modelAudition ? { modelAudition } : {}),
          }
        : { sampleTimeMs: null, ...(modelAudition ? { modelAudition } : {}) },
    [compositionSpace, compositionTestInputs, modelAudition],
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
  const [activeReadout, setActiveReadout] = useState<{
    key: string;
    transform?: ViewportTransform;
    bounds?: ViewportBounds;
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
  // Resident editors may observe edits to their hierarchy from another tab.
  // Never re-admit a selection whose path no longer exists.
  useEffect(() => {
    selectNodes(selectedKeysRef.current.filter((key) => layers.some((layer) => layer.key === key)));
  }, [layers, selectNodes]);
  const selection = layers.find((layer) => layer.key === selectedKey);
  const mountedComposition =
    !composition &&
    selection &&
    !selection.compositionId &&
    selection.node.composition &&
    project?.compositions[selection.node.composition.$ref.id];
  const mountedHandles = useMemo(
    () =>
      mountedComposition && selection
        ? mountedInputHandles(project, stageId, JSON.parse(selection.key) as string[])
        : [],
    [mountedComposition, project, selection, stageId],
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
  const setMountedInput = (name: string, value: CompositionValue | undefined) => {
    if (composition || !selection || selection.compositionId || !edit) return;
    void commitMountedCompositionInput(stageId, JSON.parse(selection.key) as string[], name, value)
      .then((result) => {
        if (!result.ok)
          setError(result.diagnostics[0]?.message ?? 'Composition input was rejected.');
        else setError(null);
      })
      .catch((reason: unknown) =>
        setError(reason instanceof Error ? reason.message : String(reason)),
      );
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
    if (!edit || hotspotFocus) return;
    const handle = (event: Event) => {
      const { tabId, tool: requested } = (event as CustomEvent<{ tabId: string; tool: unknown }>)
        .detail;
      if (tabId !== tab.id) return;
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
  }, [edit, tab.id, pivotEligible, rawPivotEligible, space, hotspotFocus]);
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
  ]);
  const residentGeneration =
    proof?.result.sampleGeneration &&
    proof.inputs === inputs &&
    proof.result.kind === rootKind &&
    proof.result.projectInstanceId === projectInstanceId &&
    proof.result.recordId === stageId &&
    lease?.committedFocusedResult()?.sampleGeneration === proof.result.sampleGeneration
      ? proof.result.sampleGeneration
      : undefined;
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
  const activity = !composition ? stageActivityContracts(stage.data.nodes)[0] : undefined;
  return (
    <div className="flex h-full min-h-0 flex-col">
      <header className="flex items-center justify-between border-b px-3 py-2 text-sm">
        <span className="font-medium">{stage.label}</span>
        <div className="flex items-center gap-2">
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
                      result.ok ? null : (result.diagnostics[0]?.message ?? 'Expansion rejected.'),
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
          {composition ? (
            <select
              aria-label="Preview space"
              value={space}
              onChange={(event) => composition.setSpace(event.currentTarget.value as typeof space)}
              className="rounded bg-background px-2 py-1"
            >
              <option value="canvas-2d">Canvas 2D</option>
              <option value="world-3d">World 3D</option>
            </select>
          ) : (
            <span className="text-xs text-muted-foreground">{space}</span>
          )}
          <button
            type="button"
            aria-pressed={edit}
            onClick={() => {
              setAudition(null);
              setEdit(true);
            }}
            className="rounded px-2 py-1 aria-pressed:bg-accent"
          >
            Edit
          </button>
          <button
            type="button"
            aria-pressed={!edit}
            onClick={() => setEdit(false)}
            className="rounded px-2 py-1 aria-pressed:bg-accent"
          >
            Preview
          </button>
        </div>
      </header>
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
        >
          <aside className="h-full overflow-auto p-2">
            <h2 className="mb-2 px-1 text-xs font-medium text-muted-foreground">Layers</h2>
            <button
              type="button"
              aria-pressed={!selection}
              className="block w-full truncate rounded px-1 py-1 text-left text-xs aria-pressed:bg-accent"
              onClick={() => selectNode(undefined)}
            >
              {t(composition ? 'stageShell.compositionRoot' : 'stageShell.stageRoot', {
                label: stage.label,
              })}
            </button>
            {edit && (
              <SpatialNodeActions
                collection={collection}
                recordId={stageId}
                nodes={stage.data.nodes}
                stage={stage.data.kind === 'stage' ? stage.data : undefined}
                selection={
                  selection && !selection.compositionId
                    ? (JSON.parse(selection.key) as string[])
                    : null
                }
                onSelection={(path) => selectNode(path ? JSON.stringify(path) : undefined)}
                onError={setError}
              />
            )}
            {layers.map((layer) => (
              <button
                key={layer.key}
                type="button"
                aria-pressed={selectedKeys.includes(layer.key)}
                className="block w-full truncate rounded py-1 text-left text-xs hover:bg-muted aria-pressed:bg-accent"
                style={{ paddingLeft: `${4 + layer.depth * 12}px` }}
                onClick={(event) =>
                  event.shiftKey
                    ? selectNodes(
                        selectedKeys.includes(layer.key)
                          ? selectedKeys.filter((key) => key !== layer.key)
                          : [...selectedKeys, layer.key],
                      )
                    : selectNode(layer.key)
                }
              >
                {layer.node.id}
                {layer.compositionId ? ' (read-only)' : ''}
              </button>
            ))}
          </aside>
        </Panel>
        <PanelResizeSeparator orientation="horizontal" aria-label={t('stageShell.resizeTree')} />
        <Panel id="viewport" minSize="180px">
          <main className="flex h-full min-h-0 min-w-0 flex-col">
            <div className="flex flex-wrap items-center gap-1 border-b px-2 py-1 text-xs">
              <button
                type="button"
                aria-label={t('stageShell.toggleTree')}
                title={t('stageShell.toggleTree')}
                onClick={() =>
                  treePanel.current?.isCollapsed()
                    ? treePanel.current.expand()
                    : treePanel.current?.collapse()
                }
              >
                <PanelLeft size={16} />
              </button>
              <button
                type="button"
                aria-label={t('stageShell.toggleInspector')}
                title={t('stageShell.toggleInspector')}
                onClick={() =>
                  inspectorPanel.current?.isCollapsed()
                    ? inspectorPanel.current.expand()
                    : inspectorPanel.current?.collapse()
                }
              >
                <PanelRight size={16} />
              </button>
              {edit && (
                <>
                  {space === 'world-3d' && (
                    <button
                      type="button"
                      aria-label="XZ Grid"
                      title="XZ Grid"
                      aria-pressed={showGrid}
                      onClick={() => setShowGrid((value) => !value)}
                      className="rounded px-2 py-1 aria-pressed:bg-accent"
                    >
                      <Grid3X3 size={16} />
                    </button>
                  )}
                  {(['select', 'move', 'rotate', 'scale', 'pivot'] as const)
                    .filter((value) => value !== 'pivot' || rawPivotEligible)
                    .map((value) => (
                      <button
                        key={value}
                        aria-label={
                          space === 'world-3d' && value === 'select'
                            ? t('worldViewport.transform')
                            : value
                        }
                        type="button"
                        disabled={
                          (canvasGroup && value !== 'move') || (multiple && value === 'pivot')
                        }
                        title={
                          canvasGroup && value !== 'move'
                            ? t('worldViewport.groupMoveOnly')
                            : multiple && value === 'pivot'
                              ? t('worldViewport.groupPivotUnavailable')
                              : undefined
                        }
                        aria-pressed={!pivotEnabled && viewportTool === value}
                        onClick={() => {
                          if (canvasGroup || (multiple && value === 'pivot')) return;
                          setTool(value);
                          setAxis('free');
                          setPivotEdit(false);
                        }}
                        className="rounded px-2 py-1 capitalize aria-pressed:bg-accent"
                      >
                        {(() => {
                          const Icon = {
                            select: MousePointer2,
                            move: Move,
                            rotate: RotateCw,
                            scale: Scaling,
                            pivot: Crosshair,
                          }[value];
                          return <Icon size={16} />;
                        })()}
                      </button>
                    ))}
                  <select
                    aria-label="Manipulation orientation"
                    disabled={canvasGroup}
                    value={canvasGroup ? 'world' : orientation}
                    onChange={(event) => setOrientation(event.target.value as typeof orientation)}
                    className="rounded bg-background px-1 py-1"
                  >
                    <option value="world">World</option>
                    <option value="local">Local</option>
                  </select>
                  {space === 'canvas-2d' && (
                    <button
                      type="button"
                      aria-pressed={pivotEnabled}
                      disabled={!pivotEligible}
                      onClick={() => {
                        if (tool === 'pivot') setTool('select');
                        setPivotEdit(!pivotEnabled);
                      }}
                      className="rounded px-2 py-1 aria-pressed:bg-accent"
                    >
                      Pivot Edit
                    </button>
                  )}
                  <select
                    aria-label="Manipulation axis"
                    disabled={multiple}
                    value={multiple ? 'free' : axis}
                    onChange={(event) => setAxis(event.target.value as typeof axis)}
                    className="rounded bg-background px-1 py-1"
                  >
                    <option value="free">{viewportTool === 'rotate' ? 'Z' : 'Free'}</option>
                    {(['x', 'y', 'z'] as const)
                      .filter((value) =>
                        space === 'world-3d'
                          ? selectedHandle?.dimensions !== 2 || value !== 'z'
                          : viewportTool === 'rotate'
                            ? value === 'z'
                            : value !== 'z',
                      )
                      .map((value) => (
                        <option key={value} value={value}>
                          {value.toUpperCase()}
                        </option>
                      ))}
                  </select>
                  <button
                    type="button"
                    aria-label="Snap"
                    title="Snap"
                    aria-pressed={snap.enabled}
                    className="rounded px-2 py-1 aria-pressed:bg-accent"
                    onClick={() => {
                      setSnapSettingsOpen(!snap.enabled);
                      setSnapBySpace((previous) => ({
                        ...previous,
                        [snapSpace]: {
                          ...previous[snapSpace],
                          enabled: !previous[snapSpace].enabled,
                        },
                      }));
                    }}
                  >
                    <Magnet size={16} />
                  </button>
                  <Popover open={snapSettingsOpen} onOpenChange={setSnapSettingsOpen}>
                    <PopoverTrigger
                      aria-label={t('stageShell.snapSettings')}
                      className="rounded px-1"
                    >
                      ▾
                    </PopoverTrigger>
                    <PopoverContent side="bottom">
                      {(
                        [
                          ['moveStep', 'Move snap step'],
                          ['rotateStepDeg', 'Rotate snap step (degrees)'],
                          ['scaleStep', 'Scale snap step'],
                        ] as const
                      ).map(([field, label]) => (
                        <input
                          key={field}
                          type="number"
                          aria-label={label}
                          title={label}
                          className="w-16 rounded bg-background px-1 py-1"
                          step="any"
                          value={snap[field]}
                          onChange={(event) => {
                            const next = { ...snap, [field]: event.currentTarget.valueAsNumber };
                            if (isStageViewportSnapConfig(next))
                              setSnapBySpace((previous) => ({ ...previous, [snapSpace]: next }));
                          }}
                        />
                      ))}
                    </PopoverContent>
                  </Popover>
                  <button
                    type="button"
                    className="rounded px-2 py-1"
                    aria-label="Frame"
                    title="Frame selection (F)"
                    onClick={() => {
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
                  >
                    <Focus size={16} />
                  </button>
                  <button
                    type="button"
                    className="rounded px-2 py-1"
                    aria-label="Reset view"
                    title={
                      space === 'canvas-2d' ? 'Fit reference canvas' : 'Reset workspace camera'
                    }
                    onClick={() => {
                      if (lease)
                        void lease
                          .send((controller) => controller.resetStageWorkspaceCamera())
                          .catch(() => undefined);
                    }}
                  >
                    <Maximize size={16} />
                  </button>
                </>
              )}
              {edit && (
                <Popover>
                  <PopoverTrigger
                    aria-label={t('stageShell.shortcuts')}
                    className="rounded px-2 py-1"
                  >
                    ?
                  </PopoverTrigger>
                  <PopoverContent side="bottom" className="text-xs">
                    Q / W / E / R: tools · T: orientation · F: frame · Esc: cancel / clear ·
                    Middle-drag: pan · Wheel: zoom
                    {space === 'canvas-2d'
                      ? ' · V: Pivot Edit · Shift+click: toggle selection · Shift+drag: constrain · Alt+resize: symmetric · Drag empty space: marquee · Space+drag: pan'
                      : ''}
                    {space === 'world-3d'
                      ? ' · Alt+click: Model Node · V: Pivot · Right-drag: orbit · Shift+right-drag: look · Hold right mouse + WASD/QE: fly'
                      : ''}
                    {multiple
                      ? ' · ' +
                        t(
                          canvasGroup
                            ? 'worldViewport.groupMoveOnly'
                            : 'worldViewport.groupTransformHint',
                        )
                      : ''}
                  </PopoverContent>
                </Popover>
              )}
            </div>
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
              defaultLayout={timelineLayout.defaultLayout}
              onLayoutChanged={timelineLayout.onLayoutChanged}
            >
              <Panel id="canvas" minSize="100px">
                <div className="flex h-full min-h-0 flex-col">
                  <DerivedPreviewPane
                    ownerTabId={tab.id}
                    previewMode="stage"
                    className="min-h-0 flex-1 bg-zinc-950"
                    root={root}
                    inputs={inputs}
                    onLease={setLease}
                    onFocusedDocumentApplied={handleApplied}
                    prepareOverlayRetirement={prepareOverlayRetirement}
                    onFocusedDocumentFailure={handlePreviewFailure}
                  />
                </div>
              </Panel>
              <PanelResizeSeparator
                orientation="vertical"
                aria-label={t('stageShell.resizeTimeline')}
              />
              <Panel
                id="timeline"
                panelRef={timelinePanel}
                collapsible
                collapsedSize="0%"
                defaultSize={trackCount || modelAudition ? '30%' : '0%'}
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
                  lease={lease}
                  generation={residentGeneration}
                  previewDurationMs={modelAudition ? audition?.durationMs : undefined}
                  autoPlay={!!modelAudition && !layeredAudition}
                  liveModelAudition={!!layeredAudition}
                  onPlayingChange={setTimelinePlaying}
                  onError={setError}
                />
              </Panel>
            </Group>
            <button
              type="button"
              className="shrink-0 border-t px-2 py-1 text-left text-xs"
              aria-expanded={!timelineCollapsed}
              onClick={() =>
                timelinePanel.current?.isCollapsed()
                  ? timelinePanel.current.expand()
                  : timelinePanel.current?.collapse()
              }
            >
              {t(modelAudition ? 'stageShell.timelineAudition' : 'stageShell.timeline', {
                count: trackCount,
              })}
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
        >
          <aside className="h-full overflow-auto p-3 text-xs">
            <h2 className="mb-2 font-medium">Inspector</h2>
            {error && (
              <p role="alert" className="mb-2 text-destructive">
                {error}
              </p>
            )}
            {!selection && (
              <>
                {!composition && stage.data.kind === 'stage' && space === 'world-3d' && (
                  <label className="flex items-center gap-1">
                    {t('lighting.toneMapping')}
                    <select
                      className="rounded bg-background px-1 py-1"
                      disabled={!edit}
                      value={stage.data.toneMapping ?? 'aces'}
                      onChange={(event) => {
                        if (stage.data.kind !== 'stage') return;
                        void commitStageToneMapping(
                          stageId,
                          stage.data.toneMapping,
                          event.currentTarget.value as 'aces' | 'reinhard' | 'none',
                        )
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
                      }}
                    >
                      {(['aces', 'reinhard', 'none'] as const).map((mode) => (
                        <option key={mode} value={mode}>
                          {t(`lighting.${mode}`)}
                        </option>
                      ))}
                    </select>
                  </label>
                )}
                {!composition && !inlineStageId && (
                  <StageOwnershipPanel stageId={stageId} disabled={!edit} onError={setError} />
                )}
                {!composition && stage.data.kind === 'stage' && space === 'world-3d' && (
                  <fieldset disabled={!edit} className="mb-3">
                    <SpringWindFields
                      value={stage.data.springWind}
                      onChange={(wind) => {
                        if (stage.data.kind !== 'stage') return;
                        void commitStageSpringWind(stageId, stage.data.springWind, wind)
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
                      }}
                    />
                  </fieldset>
                )}
              </>
            )}
            {selection ? (
              <>
                <div className="mb-2 font-medium">{selection.node.id}</div>
                {selectedKeys.length > 1 && (
                  <p className="mb-2 text-muted-foreground">{selectedKeys.length} nodes selected</p>
                )}
                {selection.compositionId && (
                  <p className="mb-2 text-muted-foreground">
                    Composition: {selection.compositionId} (read-only)
                  </p>
                )}
                {selectedHandle && (
                  <p className="mb-2 text-muted-foreground">
                    Exposed input: {selectedHandle.name} ({selectedHandle.field}). Viewport edits
                    write to the mounted Stage input only.
                  </p>
                )}
                <dl className="grid grid-cols-[auto_1fr] gap-2">
                  <dt>Position</dt>
                  <dd>
                    {(readout?.position ?? selection.node.transform?.position ?? [0, 0, 0])
                      .map((value) => Number(value.toFixed(3)))
                      .join(', ')}
                  </dd>
                  <dt>Rotation</dt>
                  <dd>
                    {(readout?.rotationDeg ?? selection.node.transform?.rotationDeg ?? [0, 0, 0])
                      .map((value) => Number(value.toFixed(3)))
                      .join(', ')}
                  </dd>
                  <dt>Scale</dt>
                  <dd>
                    {(readout?.scale ?? selection.node.transform?.scale ?? [1, 1, 1])
                      .map((value) => Number(value.toFixed(3)))
                      .join(', ')}
                  </dd>
                  {boundsReadout && (
                    <>
                      <dt>Bounds</dt>
                      <dd>
                        {[
                          boundsReadout.x,
                          boundsReadout.y,
                          boundsReadout.width,
                          boundsReadout.height,
                        ]
                          .map((value) => Number(value.toFixed(3)))
                          .join(', ')}
                      </dd>
                    </>
                  )}
                  <dt>Pivot</dt>
                  <dd>
                    {(readout?.pivot ?? selection.node.transform?.pivot ?? [0, 0, 0])
                      .map((value) => Number(value.toFixed(3)))
                      .join(', ')}
                  </dd>
                </dl>
                {!composition &&
                  edit &&
                  selectedKeys.length === 1 &&
                  !selection.compositionId &&
                  project &&
                  captureStageVisualFocus(project, {
                    stageId,
                    nodePath: JSON.parse(selection.key) as string[],
                  }) && (
                    <button
                      type="button"
                      className="mt-3 rounded border px-2 py-1"
                      onClick={() => {
                        useHotspotFocusStore.getState().startStageVisual(tab.id, {
                          stageId,
                          nodePath: JSON.parse(selection.key) as string[],
                        });
                      }}
                    >
                      {t('hotspots.focus.editRegions')}
                    </button>
                  )}
                {space === 'world-3d' &&
                  project &&
                  (!selection.compositionId || selection.node.model) && (
                    <StageNodePickerContext.Provider
                      value={{ nodes: layers, picking, begin: beginPick, cancel: cancelPick }}
                    >
                      <StageModelInspector
                        key={`model:${selection.key}`}
                        node={selection.node}
                        pickedNode={
                          modelDrill?.key === selection.key &&
                          modelDrill.revision === proof?.result.revision
                            ? modelDrill.index
                            : undefined
                        }
                        project={project}
                        auditionLayers={
                          layeredAudition &&
                          JSON.stringify(layeredAudition.nodePath) === selection.key &&
                          layeredAudition.assetId === selection.node.model?.asset.$ref.id
                            ? layeredAudition.layers
                            : undefined
                        }
                        onAuditionLayers={
                          selection.compositionId || selectedKeys.length !== 1
                            ? undefined
                            : (layers, assetId, sourceRevision, durationMs) => {
                                setAudition({
                                  request: {
                                    nodePath: JSON.parse(selection.key) as string[],
                                    assetId,
                                    sourceRevision,
                                    layers,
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
                                    nodePath: JSON.parse(selection.key) as string[],
                                    assetId,
                                    sourceRevision,
                                    clip,
                                  },
                                  durationMs,
                                });
                                setEdit(false);
                              }
                        }
                        disabled={!edit || !!selection.compositionId || selectedKeys.length !== 1}
                        transientScrub={
                          edit && !selection.compositionId && selectedKeys.length === 1
                            ? transientScrub
                            : undefined
                        }
                        onError={setError}
                        onCommit={async (model, transform) => {
                          if (selection.compositionId || !edit) return false;
                          const result = await commitSpatialNodeField(
                            collection,
                            stageId,
                            JSON.parse(selection.key) as string[],
                            'model',
                            selection.node.model,
                            model,
                            t('stageModel.editCommand'),
                            transform
                              ? { before: selection.node.transform, after: transform }
                              : undefined,
                          );
                          if (!result.ok)
                            setError(result.diagnostics[0]?.message ?? t('stageModel.unavailable'));
                          return result.ok;
                        }}
                        onRegion={async (field, value) => {
                          if (selection.compositionId || !edit) return false;
                          const result = await commitSpatialNodeField(
                            collection,
                            stageId,
                            JSON.parse(selection.key) as string[],
                            field,
                            selection.node[field],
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
                  )}
                {!selection.compositionId && project && (
                  <StageAttachmentInspector
                    key={`attachments:${selection.key}`}
                    node={selection.node}
                    nodePath={JSON.parse(selection.key) as string[]}
                    roots={stage.data.nodes}
                    space={space}
                    project={project}
                    lightingOnly={!!composition}
                    disabled={!edit || selectedKeys.length !== 1}
                    onWorldField={(field, value) => {
                      const path = JSON.parse(selection.key) as string[];
                      void commitSpatialNodeField(
                        collection,
                        stageId,
                        path,
                        field,
                        selection.node[field],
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
                    }}
                    onChange={(change) => {
                      const path = JSON.parse(selection.key) as string[];
                      void commitSpatialNodes(
                        collection,
                        stageId,
                        stage.data.nodes,
                        (nodes) =>
                          editSpatialChildren(nodes, path.slice(0, -1), (siblings) =>
                            siblings.map((node) => (node.id === path.at(-1) ? change(node) : node)),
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
                    }}
                  />
                )}
                {!selection.compositionId && project && (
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
                        ...(JSON.parse(selection.key) as string[]).flatMap((id, index) => [
                          index === 0 ? 'nodes' : 'children',
                          '@' + id,
                        ]),
                        'controller',
                      ],
                    }}
                    value={selection.node.controller}
                    project={project}
                    allowActivity={
                      !composition && stageActivityContracts(stage.data.nodes).length === 0
                    }
                    disabled={!edit || selectedKeys.length !== 1}
                    onError={setError}
                    onCommit={async (controller) => {
                      const path = JSON.parse(selection.key) as string[];
                      const result = await commitSpatialController(
                        collection,
                        stageId,
                        path,
                        selection.node.controller,
                        controller,
                        t('stageController.edit'),
                      );
                      if (!result.ok)
                        setError(result.diagnostics[0]?.message ?? t('stageController.invalid'));
                      return result.ok;
                    }}
                  />
                )}
                {!selection.compositionId && project && (
                  <StageReactiveDriverInspector
                    key={`reactive:${selection.key}`}
                    node={selection.node}
                    project={project}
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
                        ...(JSON.parse(selection.key) as string[]).flatMap((id, index) => [
                          index === 0 ? 'nodes' : 'children',
                          '@' + id,
                        ]),
                        'reactiveDrivers',
                      ],
                    }}
                    disabled={!edit || selectedKeys.length !== 1}
                    onCommit={async (drivers) => {
                      try {
                        const result = await commitSpatialReactiveDrivers(
                          collection,
                          stageId,
                          JSON.parse(selection.key) as string[],
                          selection.node.reactiveDrivers,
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
                )}
                {selection.node.text && project && (
                  <StageTextInspector
                    key={selection.key}
                    text={selection.node.text}
                    project={project}
                    disabled={!edit || !!selection.compositionId || selectedKeys.length !== 1}
                    onError={setError}
                    onChange={(text) => {
                      if (!stage || selection.compositionId || !edit) return;
                      const path = JSON.parse(selection.key) as string[];
                      void commitSpatialNodes(
                        collection,
                        stageId,
                        stage.data.nodes,
                        (nodes) =>
                          editSpatialChildren(nodes, path.slice(0, -1), (siblings) =>
                            siblings.map((node) =>
                              node.id === path.at(-1) ? { ...node, text } : node,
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
                )}
                {mountedComposition && project && (
                  <div className="mt-4 space-y-3">
                    <h3 className="font-medium">Composition inputs</h3>
                    {Object.entries(mountedComposition.data.inputs ?? {}).map(
                      ([name, declaration]) => (
                        <div key={name} className="space-y-1">
                          <CompositionInputControl
                            key={selection.key + name}
                            name={name}
                            declaration={declaration}
                            value={selection.node.inputs?.[name] ?? declaration.default}
                            project={project}
                            disabled={!edit}
                            onValue={(value) => setMountedInput(name, value)}
                          />
                          {mountedHandles
                            .filter((handle) => handle.name === name)
                            .map((handle) => (
                              <button
                                key={handle.name}
                                type="button"
                                disabled={!edit}
                                className="block text-muted-foreground"
                                onClick={() => {
                                  setTool(handleTool(handle.field));
                                  setAxis('free');
                                  selectNode(JSON.stringify(handle.nodePath));
                                }}
                              >
                                Edit {declaration.label ?? name} in viewport
                              </button>
                            ))}
                          {Object.hasOwn(selection.node.inputs ?? {}, name) && (
                            <button
                              type="button"
                              disabled={!edit}
                              className="text-muted-foreground"
                              onClick={() => setMountedInput(name, undefined)}
                            >
                              Reset {declaration.label ?? name}
                            </button>
                          )}
                        </div>
                      ),
                    )}
                  </div>
                )}
              </>
            ) : null}
            {composition?.inspector(
              selection && !selection.compositionId
                ? (JSON.parse(selection.key) as string[])
                : null,
              setError,
            )}
          </aside>
        </Panel>
      </Group>
    </div>
  );
}
