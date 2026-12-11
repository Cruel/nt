import {
  forwardRef,
  useCallback,
  useEffect,
  useImperativeHandle,
  useLayoutEffect,
  useMemo,
  useRef,
  useState,
} from 'react';
import { useTranslation } from 'react-i18next';
import { HotspotImageStage } from '@/components/image-stage/HotspotImageStage';
import {
  fitImageStageZoom,
  type StageRect,
  type StageSize,
} from '@/components/image-stage/image-stage-transforms';
import { Button } from '@/components/ui/button';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { parseAssetData } from '../../../shared/project-schema/authoring-assets';
import { animationDataSchema } from '../../../shared/project-schema/authoring-animations';
import {
  advanceAnimationTime,
  animationDuration,
  animationFrameAt,
  animationFrameTime,
  type MotionPolicy,
} from '../../../shared/animation-timeline';
import { sampleHotspotMotionTrack } from '../../../shared/project-schema/authoring-hotspots';
import { parseInteractableData } from '../../../shared/project-schema/authoring-interactables';
import { resolveGameplayInstanceRecord } from '../../../shared/project-schema/authoring-archetypes';
import { isAuthoringProjectView } from '../../../shared/project-schema/authoring-project-view';
import { useProjectStore } from '@/project/project-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { isTextEntryKeyboardTarget } from '@/components/image-stage/keyboard-target';
import { useHotspotFocusStore } from './hotspot-focus-store';
import type { EditableHotspot } from './hotspot-types';
import { stageFocusGeometry, stageFocusItem } from './stage-visual-focus-items';
import { StageVisualFocusFields } from './StageVisualFocusFields';
import { projectStageVisualFocus, type StageVisualRegion } from './stage-visual-focus-session';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import type { AppliedPreviewDocumentResult } from '../../../shared/focused-preview-contracts';
import { useFocusedPreviewSampleTime } from '@/preview/use-focused-preview-sample-time';
import { useStageMaskFeedback } from './use-stage-mask-feedback';
import { interactableRegionGeometry } from './interactable-visual-focus';
import type { FocusTransitionImagePresentation } from '@/components/focus-transition/focus-transition-presentation';

export interface HotspotFocusWorkspaceHandle {
  getImagePresentation: () => FocusTransitionImagePresentation | null;
}

interface Props {
  tabId: string;
  projectAssets: Record<string, { data: unknown }>;
  createHotspot: (
    id: string,
    inputOrder: number,
    bounds: { x: number; y: number; width: number; height: number },
  ) => EditableHotspot;
  onDone?: (selectedHotspotId: string | null) => void;
  onImagePresentationChange?: (presentation: FocusTransitionImagePresentation | null) => void;
  onImageUrlChange?: (imageUrl: string | null) => void;
  onRequestClose?: (action: () => boolean | Promise<boolean>) => void;
}

export const HotspotFocusWorkspace = forwardRef<HotspotFocusWorkspaceHandle, Props>(
  function HotspotFocusWorkspace(
    {
      tabId,
      projectAssets,
      createHotspot,
      onDone,
      onImagePresentationChange,
      onImageUrlChange,
      onRequestClose,
    },
    ref,
  ) {
    const { t } = useTranslation('workspace');
    const projectSessionId = useProjectStore((state) => state.projectSessionId);
    const project = useProjectStore((state) => state.document);
    const session = useHotspotFocusStore((state) => state.sessionsByTabId[tabId]);
    const setSelection = useHotspotFocusStore((state) => state.setSelection);
    const setTool = useHotspotFocusStore((state) => state.setTool);
    const setCamera = useHotspotFocusStore((state) => state.setCamera);
    const initializeCamera = useHotspotFocusStore((state) => state.initializeCamera);
    const setSnapToPixels = useHotspotFocusStore((state) => state.setSnapToPixels);
    const add = useHotspotFocusStore((state) => state.add);
    const setBounds = useHotspotFocusStore((state) => state.setBounds);
    const setMotionKeyframe = useHotspotFocusStore((state) => state.setMotionKeyframe);
    const setStageRegion = useHotspotFocusStore((state) => state.setStageRegion);
    const remove = useHotspotFocusStore((state) => state.delete);
    const undo = useHotspotFocusStore((state) => state.undo);
    const redo = useHotspotFocusStore((state) => state.redo);
    const commit = useHotspotFocusStore((state) => state.commit);
    const discard = useHotspotFocusStore((state) => state.discard);
    const activeFocusTab = useWorkbenchStore(
      (state) => state.groupsById[state.activeGroupId]?.activeTabId === tabId,
    );
    const [viewport, setViewport] = useState<StageSize>({ width: 0, height: 0 });
    const [imageUrl, setImageUrl] = useState<string | null>(null);
    const [physicalRevisions, setPhysicalRevisions] = useState<Record<string, number>>({});
    useEffect(() => {
      setPhysicalRevisions({});
      if (!projectSessionId) return;
      return window.noveltea.onProjectWorkspaceChanged((event) => {
        if (event.projectSessionId !== projectSessionId || !event.assetChangedPaths.length) return;
        setPhysicalRevisions((previous) => {
          const next = { ...previous };
          for (const path of event.assetChangedPaths) next[path] = (next[path] ?? 0) + 1;
          return next;
        });
      });
    }, [projectSessionId]);
    const [imageRect, setImageRect] = useState<StageRect | null>(null);
    const [motionTimeMs, setMotionTimeMs] = useState(0);
    const [showNativeFocusPreview, setShowNativeFocusPreview] = useState(true);
    const [focusLease, setFocusLease] = useState<PreviewHostLease | null>(null);
    const [focusGeneration, setFocusGeneration] = useState<number>();
    const [focusSampleError, setFocusSampleError] = useState<string | null>(null);
    const handleFocusLease = useCallback((lease: PreviewHostLease | null) => {
      setFocusLease(lease);
      setFocusGeneration(undefined);
      setFocusSampleError(null);
    }, []);
    const handleFocusApplied = useCallback((result: AppliedPreviewDocumentResult) => {
      if (result.disposition === 'superseded') return;
      setFocusGeneration(result.sampleGeneration);
      setFocusSampleError(null);
    }, []);
    const [motionPlaying, setMotionPlaying] = useState(false);
    const [selectedMotionId, setSelectedMotionId] = useState<string | null>(null);
    const [motionInterpolation, setMotionInterpolation] = useState<'hold' | 'linear'>('hold');
    const workspaceRef = useRef<HTMLDivElement | null>(null);

    const animation = useMemo(() => {
      if (!session || !isAuthoringProjectView(project)) return null;
      const record =
        session.ownerKind === 'interactable' ? project.interactables[session.ownerId] : undefined;
      const interactable = record
        ? parseInteractableData(
            resolveGameplayInstanceRecord(project, 'interactable', record)?.data,
          )
        : null;
      const visual = session.stageVisual?.baseline.visual ?? interactable?.presentation.visual;
      if (visual?.kind !== 'animation') return null;
      const parsed = animationDataSchema.safeParse(
        project.animations[visual.animation.$ref.id]?.data,
      );
      if (!parsed.success) return null;
      return {
        animationId: visual.animation.$ref.id,
        data: parsed.data,
        initialMotionId: visual.motionId ?? parsed.data.defaultMotionId,
      };
    }, [project, session]);
    const motion = useMemo(() => {
      if (!animation) return null;
      const selected = animation.data.motions.find(
        (candidate) => candidate.id === (selectedMotionId ?? animation.initialMotionId),
      );
      return selected ? { animation: animation.data, motion: selected } : null;
    }, [animation, selectedMotionId]);
    const motionDurationMs = motion ? animationDuration(motion.motion) : 0;
    const spriteMotion = motion?.motion.kind === 'sprite-sequence' ? motion.motion : null;
    const motionFrameIndex = spriteMotion ? animationFrameAt(spriteMotion, motionTimeMs) : 0;
    const displayAssetId =
      (motion?.motion.kind === 'video'
        ? motion.motion.video.$ref.id
        : spriteMotion?.frames[motionFrameIndex]?.image.$ref.id) ??
      session?.assetId ??
      null;

    const assetData = useMemo(() => {
      if (!displayAssetId) return null;
      return parseAssetData(projectAssets[displayAssetId]?.data);
    }, [displayAssetId, projectAssets]);
    const visualRevision = physicalRevisions[assetData?.source.path ?? ''] ?? 0;
    const imageSize = useMemo(
      () =>
        motion
          ? { width: motion.animation.canvas.width, height: motion.animation.canvas.height }
          : assetData?.kind === 'image' && assetData.imageMetadata
            ? { width: assetData.imageMetadata.width, height: assetData.imageMetadata.height }
            : null,
      [assetData, motion],
    );

    useEffect(() => {
      setSelectedMotionId(null);
      setMotionTimeMs(0);
      setMotionPlaying(false);
    }, [animation?.animationId, animation?.initialMotionId, session?.ownerId]);

    useEffect(() => {
      setMotionTimeMs(0);
      setMotionPlaying(false);
    }, [motion?.motion.id]);

    useEffect(() => {
      if (!motionPlaying || !motion || motionDurationMs <= 0) return undefined;
      const policy: MotionPolicy = {
        repeat: 'loop',
        rate: 1,
        clock: 'unscaled-presentation',
        initialMarker: null,
      };
      let frame = 0;
      let previous = performance.now();
      const tick = (now: number) => {
        const delta = Math.max(0, now - previous);
        previous = now;
        setMotionTimeMs((current) => advanceAnimationTime(motion.motion, policy, current, delta));
        frame = requestAnimationFrame(tick);
      };
      frame = requestAnimationFrame(tick);
      return () => cancelAnimationFrame(frame);
    }, [motion, motionDurationMs, motionPlaying]);

    useEffect(() => {
      let cancelled = false;
      setImageUrl(null);
      if (
        !projectSessionId ||
        !displayAssetId ||
        (assetData?.kind !== 'image' && assetData?.kind !== 'video')
      )
        return undefined;
      void window.noveltea
        .resolveProjectOriginalAssetUrl(projectSessionId, displayAssetId)
        .then((result) => {
          if (!cancelled) setImageUrl(result.ok ? result.url : null);
        })
        .catch(() => {
          if (!cancelled) setImageUrl(null);
        });
      return () => {
        cancelled = true;
      };
    }, [assetData?.kind, assetData?.source.path, displayAssetId, projectSessionId, visualRevision]);

    useEffect(() => onImageUrlChange?.(imageUrl), [imageUrl, onImageUrlChange]);

    useEffect(() => {
      if (
        !session ||
        session.cameraInitialized ||
        !imageSize ||
        viewport.width <= 0 ||
        viewport.height <= 0
      )
        return;
      initializeCamera(tabId, {
        zoom: fitImageStageZoom(viewport, imageSize, 'native'),
        pan: { x: 0, y: 0 },
      });
    }, [imageSize, initializeCamera, session, tabId, viewport]);

    const getImagePresentation = useCallback((): FocusTransitionImagePresentation | null => {
      if (!imageUrl || !imageSize) return null;
      const imageLayer = workspaceRef.current?.querySelector<HTMLElement>('[data-image-layer]');
      if (!imageLayer) return null;
      const bounds = imageLayer.getBoundingClientRect();
      if (bounds.width <= 0 || bounds.height <= 0) return null;
      return {
        rect: {
          x: bounds.left,
          y: bounds.top,
          width: bounds.width,
          height: bounds.height,
        },
        rotationDegrees: 0,
      };
    }, [imageSize, imageUrl]);

    useImperativeHandle(ref, () => ({ getImagePresentation }), [getImagePresentation]);

    useLayoutEffect(() => {
      if (!onImagePresentationChange) return;
      const stageViewport = workspaceRef.current?.querySelector<HTMLElement>(
        '[data-hotspot-image-stage] > div[tabindex]',
      );
      if (!stageViewport || !imageUrl || !imageSize || !imageRect) {
        onImagePresentationChange(null);
        return;
      }
      const bounds = stageViewport.getBoundingClientRect();
      onImagePresentationChange({
        rect: {
          x: bounds.left + imageRect.x,
          y: bounds.top + imageRect.y,
          width: imageRect.width,
          height: imageRect.height,
        },
        rotationDegrees: 0,
      });
    }, [imageRect, imageSize, imageUrl, onImagePresentationChange]);

    useEffect(() => {
      const onKeyDown = (event: KeyboardEvent) => {
        if (!(event.ctrlKey || event.metaKey) || event.altKey) return;
        const key = event.key.toLowerCase();
        const undoShortcut = key === 'z' && !event.shiftKey;
        const redoShortcut = key === 'y' || (key === 'z' && event.shiftKey);
        if (!undoShortcut && !redoShortcut) return;
        const target = event.target instanceof Element ? event.target : null;
        if (target?.closest('[data-terminal-panel]')) return;
        if (isTextEntryKeyboardTarget(event.target)) return;
        const workbench = useWorkbenchStore.getState();
        const activeTabId = workbench.groupsById[workbench.activeGroupId]?.activeTabId;
        if (activeTabId !== tabId || !useHotspotFocusStore.getState().sessionsByTabId[tabId])
          return;

        event.preventDefault();
        event.stopImmediatePropagation();
        const focus = useHotspotFocusStore.getState();
        if (undoShortcut) focus.undo(tabId);
        else focus.redo(tabId);
      };
      window.addEventListener('keydown', onKeyDown, true);
      return () => window.removeEventListener('keydown', onKeyDown, true);
    }, [tabId]);

    const regionVisual = session?.stageVisual ?? session?.interactableVisual;
    const selectedItem = session?.history.present.find(
      (item) => item.id === session.selectedHotspotId,
    );
    const selectedSample =
      selectedItem?.shape && motion
        ? sampleHotspotMotionTrack(
            selectedItem.shape.bounds,
            selectedItem.shape.motionTracks,
            motion.motion.id,
            motionTimeMs,
          )
        : selectedItem?.shape?.bounds;
    const selectedRegion = selectedItem?.interactableRegion
      ? selectedSample
        ? interactableRegionGeometry(selectedItem.interactableRegion, selectedSample)
        : undefined
      : selectedItem?.stageRegion;
    const selectedMaskAsset = selectedRegion?.alphaMask?.$ref.id;
    const feedbackAsset = selectedMaskAsset ?? displayAssetId;
    const feedbackAssetData = feedbackAsset
      ? parseAssetData(projectAssets[feedbackAsset]?.data)
      : null;
    const maskAssetRevision = JSON.stringify([
      feedbackAssetData,
      physicalRevisions[feedbackAssetData?.source.path ?? ''] ?? 0,
    ]);
    const maskFeedback = useStageMaskFeedback(
      projectSessionId,
      selectedRegion,
      regionVisual?.baseline.bounds,
      assetData?.kind === 'image' ? displayAssetId : null,
      maskAssetRevision,
    );
    const focusProjection = useMemo(() => {
      if (!session?.stageVisual || !isAuthoringProjectView(project)) return null;
      return projectStageVisualFocus(
        project,
        session.stageVisual.baseline,
        session.history.present.map((item) => item.stageRegion!),
        session.stageVisual.maskSources,
      );
    }, [project, session?.stageVisual, session?.history.present]);
    const focusPreviewRoot = useMemo(
      () => ({
        kind: 'stage-preview' as const,
        recordId: session?.stageVisual?.baseline.origin.stageId ?? '',
      }),
      [session?.stageVisual?.baseline.origin.stageId],
    );
    useFocusedPreviewSampleTime(
      focusLease,
      focusGeneration,
      motion ? Math.round(motionTimeMs) : null,
      setFocusSampleError,
    );
    const focusPreviewInputs = useMemo(() => {
      if (!session?.stageVisual || !focusProjection?.ok) return null;
      return {
        sampleTimeMs: null,
        hotspotFocus: {
          nodePath: session.stageVisual.baseline.origin.nodePath,
          storage: session.stageVisual.baseline.storage,
          regions: focusProjection.regions,
          selectedRegion: focusProjection.regions.some(
            (region) => region.id === session.selectedHotspotId,
          )
            ? session.selectedHotspotId
            : null,
          ...(motion?.motion.id ? { motionId: motion.motion.id } : {}),
        },
      };
    }, [session?.stageVisual, session?.selectedHotspotId, focusProjection, motion?.motion.id]);
    if (!session) return null;
    const hotspots = session.history.present;
    const stageVisual = session.stageVisual;
    const interactableVisual = session.interactableVisual;
    const canDraw = true;
    const canCreate =
      canDraw &&
      (!regionVisual ||
        (hotspots.length +
          (interactableVisual?.baseline.regions.filter((region) => region.shape.kind === 'box')
            .length ?? 0) <
          128 &&
          (!stageVisual || stageVisual.baseline.storage === 'named' || hotspots.length === 0)));
    const sampledHotspots = hotspots.flatMap((item) => {
      if (stageVisual) return [stageFocusGeometry(item, stageVisual.baseline.bounds)];
      if (!item.shape) return [{ id: item.id, label: item.label, inputOrder: item.inputOrder }];
      const bounds = motion
        ? sampleHotspotMotionTrack(
            item.shape.bounds,
            item.shape.motionTracks,
            motion.motion.id,
            motionTimeMs,
          )
        : item.shape.bounds;
      return bounds
        ? [
            interactableVisual
              ? stageFocusGeometry(
                  {
                    ...item,
                    shape: { ...item.shape, bounds },
                    stageRegion: interactableRegionGeometry(item.interactableRegion!, bounds),
                  },
                  interactableVisual.baseline.bounds,
                )
              : { id: item.id, label: item.label, inputOrder: item.inputOrder, bounds },
          ]
        : [];
    });
    const requestClose = (action: () => boolean | Promise<boolean>) => {
      if (onRequestClose) onRequestClose(action);
      else void action();
    };
    const nextId = () => {
      if (stageVisual?.baseline.storage === 'single')
        return stageVisual.baseline.origin.nodePath.at(-1)!;
      const ids = new Set([
        ...hotspots.map((item) => item.id),
        ...(interactableVisual?.baseline.regions
          .filter((region) => region.shape.kind === 'box')
          .map((region) => region.id) ?? []),
      ]);
      for (let index = 1; ; index += 1) {
        const id = index === 1 ? 'hotspot' : `hotspot-${index}`;
        if (!ids.has(id)) return id;
      }
    };
    const nextInputOrder = () =>
      Math.min(
        2147483647,
        hotspots.reduce((maximum, item) => Math.max(maximum, item.inputOrder), -1) + 1,
      );
    const addStageRegion = (region: Omit<StageVisualRegion, 'id'>) => {
      if (!regionVisual || !canCreate) return;
      add(
        tabId,
        stageFocusItem(
          { ...region, id: nextId(), inputOrder: nextInputOrder() },
          regionVisual.baseline.bounds,
        ),
      );
    };

    return (
      <div
        ref={workspaceRef}
        className="relative flex h-full min-h-0 flex-col overflow-hidden bg-background"
        data-hotspot-focus=""
        tabIndex={-1}
      >
        <div
          className="relative z-20 flex flex-wrap items-center gap-2 border-b bg-background px-3 py-2"
          data-testid="hotspot-focus-toolbar"
        >
          <div className="mr-auto min-w-0">
            <div className="truncate text-sm font-medium">{t('hotspots.focus.title')}</div>
            <div className="truncate text-xs text-muted-foreground">
              {regionVisual
                ? t('hotspots.focus.regionHelp')
                : canDraw
                  ? t('hotspots.focus.rectangleHelp')
                  : t('hotspots.focus.alphaHelp')}
            </div>
          </div>
          <Button
            type="button"
            size="sm"
            variant={session.tool === 'select' ? 'default' : 'outline'}
            aria-pressed={session.tool === 'select'}
            onClick={() => setTool(tabId, 'select')}
          >
            {t('hotspots.focus.select')}
          </Button>
          {motion && canDraw ? (
            <div className="flex basis-full items-center gap-2 border-t pt-2 text-xs">
              <Select
                items={motion.animation.motions.map((candidate) => ({
                  value: candidate.id,
                  label: candidate.id,
                }))}
                value={motion.motion.id}
                onValueChange={(value) => {
                  if (value) setSelectedMotionId(value);
                }}
              >
                <SelectTrigger className="w-36" aria-label={t('hotspots.focus.motion')}>
                  <SelectValue />
                </SelectTrigger>
                <SelectContent>
                  {motion.animation.motions.map((candidate) => (
                    <SelectItem key={candidate.id} value={candidate.id}>
                      {candidate.id}
                    </SelectItem>
                  ))}
                </SelectContent>
              </Select>
              <Button
                type="button"
                size="sm"
                variant="outline"
                onClick={() => setMotionPlaying((value) => !value)}
              >
                {motionPlaying ? t('hotspots.focus.pause') : t('hotspots.focus.play')}
              </Button>
              <Button
                type="button"
                size="sm"
                variant="outline"
                disabled={!spriteMotion || motionFrameIndex === 0}
                onClick={() =>
                  spriteMotion &&
                  setMotionTimeMs(animationFrameTime(spriteMotion, motionFrameIndex - 1))
                }
              >
                {t('hotspots.focus.previousFrame')}
              </Button>
              <Button
                type="button"
                size="sm"
                variant="outline"
                disabled={!spriteMotion || motionFrameIndex >= spriteMotion.frames.length - 1}
                onClick={() =>
                  spriteMotion &&
                  setMotionTimeMs(animationFrameTime(spriteMotion, motionFrameIndex + 1))
                }
              >
                {t('hotspots.focus.nextFrame')}
              </Button>
              <input
                className="min-w-24 flex-1"
                type="range"
                min={0}
                max={motionDurationMs}
                step={1}
                value={Math.min(motionTimeMs, motionDurationMs)}
                aria-label={t('hotspots.focus.timeline')}
                onChange={(event) => {
                  setMotionPlaying(false);
                  setMotionTimeMs(Number(event.currentTarget.value));
                }}
              />
              <span className="tabular-nums">
                {Math.round(motionTimeMs)} / {motionDurationMs} ms
              </span>
              {!stageVisual && (
                <Button
                  type="button"
                  size="sm"
                  variant={motionInterpolation === 'hold' ? 'default' : 'outline'}
                  onClick={() => setMotionInterpolation('hold')}
                >
                  {t('hotspots.focus.hold')}
                </Button>
              )}
              {!stageVisual && (
                <Button
                  type="button"
                  size="sm"
                  variant={motionInterpolation === 'linear' ? 'default' : 'outline'}
                  onClick={() => setMotionInterpolation('linear')}
                >
                  {t('hotspots.focus.linear')}
                </Button>
              )}
              {!stageVisual && session.selectedHotspotId ? (
                <>
                  <Button
                    type="button"
                    size="sm"
                    variant="outline"
                    onClick={() => {
                      const selected = hotspots.find(
                        (item) => item.id === session.selectedHotspotId,
                      );
                      if (!selected?.shape) return;
                      const bounds =
                        sampleHotspotMotionTrack(
                          selected.shape.bounds,
                          selected.shape.motionTracks,
                          motion.motion.id,
                          motionTimeMs,
                        ) ?? selected.shape.bounds;
                      setMotionKeyframe(
                        tabId,
                        selected.id,
                        motion.motion.id,
                        Math.round(motionTimeMs),
                        bounds,
                        true,
                        motionInterpolation,
                      );
                    }}
                  >
                    {t('hotspots.focus.keyGeometry')}
                  </Button>
                  <Button
                    type="button"
                    size="sm"
                    variant="outline"
                    onClick={() => {
                      const selected = hotspots.find(
                        (item) => item.id === session.selectedHotspotId,
                      );
                      if (!selected?.shape) return;
                      const bounds =
                        sampleHotspotMotionTrack(
                          selected.shape.bounds,
                          selected.shape.motionTracks,
                          motion.motion.id,
                          motionTimeMs,
                        ) ?? selected.shape.bounds;
                      setMotionKeyframe(
                        tabId,
                        selected.id,
                        motion.motion.id,
                        Math.round(motionTimeMs),
                        bounds,
                        false,
                        motionInterpolation,
                      );
                    }}
                  >
                    {t('hotspots.focus.inactive')}
                  </Button>
                </>
              ) : null}
              <div className="flex gap-1">
                {[
                  { id: 'start', timeMs: 0 },
                  ...motion.motion.markers,
                  { id: 'end', timeMs: motionDurationMs },
                ].map((marker) => (
                  <Button
                    key={marker.id}
                    type="button"
                    size="sm"
                    variant="ghost"
                    onClick={() => setMotionTimeMs(marker.timeMs)}
                  >
                    {marker.id}
                  </Button>
                ))}
              </div>
            </div>
          ) : null}
          {canCreate ? (
            <Button
              type="button"
              size="sm"
              variant={session.tool === 'draw-rect' ? 'default' : 'outline'}
              aria-pressed={session.tool === 'draw-rect'}
              onClick={() => setTool(tabId, 'draw-rect')}
            >
              {t('hotspots.focus.rectangle')}
            </Button>
          ) : null}
          {regionVisual && canCreate && (
            <Button
              type="button"
              size="sm"
              variant={session.tool === 'draw-polygon' ? 'default' : 'outline'}
              aria-pressed={session.tool === 'draw-polygon'}
              onClick={() => setTool(tabId, 'draw-polygon')}
              title={t('hotspots.focus.polygonHelp')}
            >
              {t('hotspots.focus.polygon')}
            </Button>
          )}
          <Button
            type="button"
            size="sm"
            variant={session.tool === 'pan' ? 'default' : 'outline'}
            aria-pressed={session.tool === 'pan'}
            onClick={() => setTool(tabId, 'pan')}
          >
            {t('hotspots.focus.pan')}
          </Button>
          {canDraw ? (
            <Button
              type="button"
              size="sm"
              variant={session.snapToPixels ? 'default' : 'outline'}
              aria-pressed={session.snapToPixels}
              title={t('hotspots.focus.pixelSnapHelp')}
              onClick={() => setSnapToPixels(tabId, !session.snapToPixels)}
            >
              {t('hotspots.focus.pixelSnap')}
            </Button>
          ) : null}
          <Button
            type="button"
            size="sm"
            variant="outline"
            disabled={!imageSize || viewport.width <= 0 || viewport.height <= 0}
            onClick={() =>
              imageSize &&
              setCamera(tabId, {
                zoom: fitImageStageZoom(viewport, imageSize, 'native'),
                pan: { x: 0, y: 0 },
              })
            }
          >
            {t('hotspots.focus.fit')}
          </Button>
          <Button
            type="button"
            size="sm"
            variant="outline"
            onClick={() => setCamera(tabId, { zoom: 1, pan: { x: 0, y: 0 } })}
          >
            {t('hotspots.focus.native')}
          </Button>
          <Button
            type="button"
            size="sm"
            variant="outline"
            disabled={session.history.past.length === 0}
            onClick={() => undo(tabId)}
          >
            {t('hotspots.focus.undo')}
          </Button>
          <Button
            type="button"
            size="sm"
            variant="outline"
            disabled={session.history.future.length === 0}
            onClick={() => redo(tabId)}
          >
            {t('hotspots.focus.redo')}
          </Button>
          <Button
            type="button"
            size="sm"
            variant="outline"
            onClick={() => requestClose(() => discard(tabId))}
          >
            {t('hotspots.focus.cancel')}
          </Button>
          <Button
            type="button"
            size="sm"
            onClick={() => {
              const selectedHotspotId = session.selectedHotspotId;
              requestClose(async () => {
                const committed = await commit(tabId);
                if (committed) onDone?.(selectedHotspotId);
                return committed;
              });
            }}
          >
            {t('hotspots.focus.done')}
          </Button>
        </div>
        {!imageSize ? (
          <div className="p-4 text-sm text-destructive">{t('hotspots.invalidImage')}</div>
        ) : (
          <div className="relative z-10 flex min-h-0 flex-1 overflow-visible">
            <HotspotImageStage
              className="h-full min-h-0 min-w-0 flex-1"
              imageUrl={assetData?.kind === 'image' ? imageUrl : null}
              videoUrl={assetData?.kind === 'video' ? imageUrl : null}
              videoTimeMs={
                motion?.motion.kind === 'video'
                  ? (motion.motion.sourceRange?.startMs ?? 0) + motionTimeMs
                  : undefined
              }
              imageSize={imageSize}
              zoomBasis="native"
              hotspots={sampledHotspots}
              selectedHotspotId={session.selectedHotspotId}
              tool={session.tool}
              camera={session.camera}
              maskFeedback={maskFeedback}
              snapToImagePixels={session.snapToPixels}
              onViewportChange={setViewport}
              onImageRectChange={setImageRect}
              onSelectionChange={(selectedHotspotId) => setSelection(tabId, selectedHotspotId)}
              onCameraChange={(camera) => setCamera(tabId, camera)}
              onCreate={(bounds) => {
                if (!canCreate) return;
                if (regionVisual) {
                  addStageRegion({ shape: 'normalized-rect', rect: bounds });
                  return;
                }
                add(tabId, createHotspot(nextId(), nextInputOrder(), bounds));
              }}
              onCreatePolygon={
                regionVisual
                  ? (vertices) =>
                      addStageRegion({
                        shape: 'polygon',
                        polygon: vertices.map(({ x, y }) => [x, y]),
                      })
                  : undefined
              }
              onCommitPolygon={
                regionVisual
                  ? (id, vertices) => {
                      const region = hotspots.find((item) => item.id === id)?.stageRegion;
                      if (region?.shape === 'polygon') {
                        const item = hotspots.find((item) => item.id === id);
                        // Vertex edits on an animated occurrence are authored in
                        // the base envelope, not baked into a sampled pose.
                        const sampled =
                          item?.shape && motion
                            ? sampleHotspotMotionTrack(
                                item.shape.bounds,
                                item.shape.motionTracks,
                                motion.motion.id,
                                motionTimeMs,
                              )
                            : null;
                        const base = item?.shape?.bounds;
                        const normalized =
                          interactableVisual && sampled && base
                            ? vertices.map(({ x, y }) => ({
                                x: Math.max(
                                  0,
                                  Math.min(
                                    1,
                                    base.x + ((x - sampled.x) / sampled.width) * base.width,
                                  ),
                                ),
                                y: Math.max(
                                  0,
                                  Math.min(
                                    1,
                                    base.y + ((y - sampled.y) / sampled.height) * base.height,
                                  ),
                                ),
                              }))
                            : vertices;
                        setStageRegion(tabId, {
                          ...region,
                          polygon: normalized.map(({ x, y }) => [x, y]),
                        });
                      }
                    }
                  : undefined
              }
              onCancelCreate={() => setTool(tabId, 'select')}
              onCommitBounds={(id, bounds) => {
                if (motion && !stageVisual)
                  setMotionKeyframe(
                    tabId,
                    id,
                    motion.motion.id,
                    Math.round(motionTimeMs),
                    bounds,
                    true,
                    motionInterpolation,
                  );
                else setBounds(tabId, id, bounds);
              }}
              onDelete={(id) => remove(tabId, id)}
              captureWindowKeyboard={activeFocusTab}
              keyboardDeleteEnabled={canDraw}
              deferSpatialLayersUntilImageReady
            />
            {regionVisual && isAuthoringProjectView(project) && (
              <div className="flex min-h-0 w-72 shrink-0 flex-col overflow-y-auto border-l">
                {selectedRegion &&
                  (selectedRegion.alphaMask || selectedRegion.sampleVisualAlpha) && (
                    <p
                      className="px-3 py-2 text-xs text-muted-foreground"
                      data-mask-feedback-status=""
                    >
                      {maskFeedback
                        ? t('hotspots.focus.maskFeedbackLegend')
                        : t('hotspots.focus.maskFeedbackUnavailable')}
                    </p>
                  )}
                {stageVisual && (
                  <Button
                    variant="ghost"
                    size="sm"
                    aria-pressed={showNativeFocusPreview}
                    onClick={() => setShowNativeFocusPreview((value) => !value)}
                  >
                    {t('hotspots.focus.nativePreview')}
                  </Button>
                )}
                {stageVisual &&
                  showNativeFocusPreview &&
                  (focusPreviewInputs ? (
                    <DerivedPreviewPane
                      ownerTabId={tabId}
                      paneId="hotspot-focus"
                      previewMode="stage"
                      root={focusPreviewRoot}
                      inputs={focusPreviewInputs}
                      onLease={handleFocusLease}
                      onFocusedDocumentApplied={handleFocusApplied}
                      className="h-44 shrink-0 bg-zinc-950"
                    />
                  ) : (
                    <p className="px-3 py-2 text-xs text-muted-foreground">
                      {t('hotspots.focus.previewUnavailable')}
                    </p>
                  ))}
                {stageVisual && showNativeFocusPreview && focusSampleError && (
                  <p role="alert" className="px-3 py-2 text-xs text-destructive">
                    {focusSampleError}
                  </p>
                )}
                <StageVisualFocusFields
                  project={project}
                  regions={hotspots.map((item) => item.stageRegion!)}
                  selectedId={session.selectedHotspotId}
                  onSelect={(id) => setSelection(tabId, id)}
                  onChange={(region) => setStageRegion(tabId, region)}
                  onDelete={(id) => remove(tabId, id)}
                />
              </div>
            )}
          </div>
        )}
      </div>
    );
  },
);
