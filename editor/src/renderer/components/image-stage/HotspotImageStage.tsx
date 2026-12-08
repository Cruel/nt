import {
  useEffect,
  useRef,
  useState,
  type MouseEvent as ReactMouseEvent,
  type ReactNode,
} from 'react';
import type { ImageNormalizedRect } from '../../../shared/project-schema/authoring-hotspots';
import {
  clampImageStageCamera,
  imageRectToStage,
  imageStageRect,
  imageUvToStage,
  moveNormalizedRect,
  moveNormalizedRectByImagePixels,
  normalizedRectFromPoints,
  resizeNormalizedRect,
  resizeNormalizedRectToImagePixels,
  snapNormalizedRectToImagePixels,
  stageToImageUv,
  type ImageStageCamera,
  type ImageStageZoomBasis,
  type ResizeHandle,
  type StagePoint,
  type StageRect,
  type StageSize,
} from './image-stage-transforms';
import type { HotspotTool } from './hotspot-view-state';
import { isTextEntryKeyboardTarget } from './keyboard-target';

interface HotspotStageItemBase {
  id: string;
  label: string;
  inputOrder?: number;
  /** Neutral logical pixel tolerance, converted through the Visual's logical bounds. */
  hitTolerance?: { x: number; y: number };
  masked?: boolean;
}

export type HotspotStageGeometry =
  | { kind: 'rect'; bounds: ImageNormalizedRect }
  | { kind: 'polygon'; vertices: readonly StagePoint[] };

export type HotspotStageItem = HotspotStageItemBase &
  (
    | { bounds: ImageNormalizedRect; geometry?: never }
    | { bounds?: never; geometry: HotspotStageGeometry }
    | { bounds?: never; geometry?: never }
  );

export const HOTSPOT_STAGE_GEOMETRY_CAPABILITIES = {
  display: ['rect', 'polygon'],
  edit: ['rect', 'polygon'],
} as const;

export interface HotspotImageStageProps {
  imageUrl?: string | null;
  videoUrl?: string | null;
  videoTimeMs?: number;
  imageSize: StageSize;
  hotspots: readonly HotspotStageItem[];
  selectedHotspotId: string | null;
  tool: HotspotTool;
  camera: ImageStageCamera;
  alphaVisualization?: boolean;
  alphaCoverage?: ImageData | null;
  maskFeedback?: {
    regionId: string;
    path: string;
    logicalSize: StageSize;
    tolerance: number;
  } | null;
  visibleImageGuide?: ImageNormalizedRect | null;
  zoomBasis?: ImageStageZoomBasis;
  placedObjectLayer?: ReactNode;
  className?: string;
  onSelectionChange: (id: string | null) => void;
  onCameraChange: (camera: ImageStageCamera) => void;
  onViewportChange?: (viewport: StageSize) => void;
  onImageRectChange?: (rect: StageRect) => void;
  onCreate: (bounds: ImageNormalizedRect) => void;
  onCreatePolygon?: (vertices: readonly StagePoint[]) => void;
  onCommitPolygon?: (id: string, vertices: readonly StagePoint[]) => void;
  onCancelCreate?: () => void;
  onCommitBounds: (id: string, bounds: ImageNormalizedRect) => void;
  onDelete: (id: string) => void;
  captureWindowKeyboard?: boolean;
  keyboardDeleteEnabled?: boolean;
  deferSpatialLayersUntilImageReady?: boolean;
  snapToImagePixels?: boolean;
}

type Gesture =
  | { kind: 'draw'; start: StagePoint; current: StagePoint; snapToPixels: boolean }
  | {
      kind: 'polygon-vertex';
      id: string;
      index: number;
      initial: readonly StagePoint[];
      draft: readonly StagePoint[];
    }
  | {
      kind: 'move';
      id: string;
      start: StagePoint;
      initial: ImageNormalizedRect;
      draft: ImageNormalizedRect;
    }
  | {
      kind: 'resize';
      id: string;
      handle: ResizeHandle;
      start: StagePoint;
      initial: ImageNormalizedRect;
      draft: ImageNormalizedRect;
    }
  | {
      kind: 'pan';
      start: StagePoint;
      initial: StagePoint;
      draft: StagePoint;
      moved: boolean;
    };

const handles: ResizeHandle[] = ['nw', 'n', 'ne', 'e', 'se', 's', 'sw', 'w'];
const handlePosition: Record<ResizeHandle, { left: string; top: string }> = {
  nw: { left: '0%', top: '0%' },
  n: { left: '50%', top: '0%' },
  ne: { left: '100%', top: '0%' },
  e: { left: '100%', top: '50%' },
  se: { left: '100%', top: '100%' },
  s: { left: '50%', top: '100%' },
  sw: { left: '0%', top: '100%' },
  w: { left: '0%', top: '50%' },
};
const handleCursor: Record<ResizeHandle, string> = {
  nw: 'nwse-resize',
  n: 'ns-resize',
  ne: 'nesw-resize',
  e: 'ew-resize',
  se: 'nwse-resize',
  s: 'ns-resize',
  sw: 'nesw-resize',
  w: 'ew-resize',
};
const resizeHandleVisualSize = 8;
const resizeHandleHitSize = 20;
const minimumPanDistancePixels = 3;

function pointInElement(element: HTMLElement | null, clientX: number, clientY: number): StagePoint {
  const rect = element?.getBoundingClientRect();
  return { x: clientX - (rect?.left ?? 0), y: clientY - (rect?.top ?? 0) };
}

export function HotspotImageStage(props: HotspotImageStageProps) {
  const [loadedImageUrl, setLoadedImageUrl] = useState<string | null>(null);
  const [loadedVideoUrl, setLoadedVideoUrl] = useState<string | null>(null);
  const videoRef = useRef<HTMLVideoElement | null>(null);
  const seekVideo = (video: HTMLVideoElement, timeMs: number) => {
    if (video.readyState < 1) return;
    const time = Math.min(Math.max(0, timeMs / 1000), video.duration);
    if (Number.isFinite(time) && video.currentTime !== time) video.currentTime = time;
  };
  useEffect(() => {
    if (videoRef.current) seekVideo(videoRef.current, props.videoTimeMs ?? 0);
  }, [props.videoUrl, props.videoTimeMs]);
  const spatialLayersVisible =
    !props.deferSpatialLayersUntilImageReady ||
    (props.videoUrl
      ? loadedVideoUrl === props.videoUrl
      : Boolean(props.imageUrl && loadedImageUrl === props.imageUrl));
  const rootRef = useRef<HTMLDivElement | null>(null);
  const onViewportChange = props.onViewportChange;
  const gestureRef = useRef<Gesture | null>(null);
  const [viewport, setViewport] = useState<StageSize>({ width: 0, height: 0 });
  const [gesture, setGestureState] = useState<Gesture | null>(null);
  const [polygonDraft, setPolygonDraftState] = useState<readonly StagePoint[]>([]);
  const polygonDraftRef = useRef<readonly StagePoint[]>([]);
  const setPolygonDraft = (next: readonly StagePoint[]) => {
    polygonDraftRef.current = next;
    setPolygonDraftState(next);
  };
  useEffect(() => {
    if (props.tool !== 'draw-polygon') setPolygonDraft([]);
  }, [props.tool]);
  const finishPolygon = () => {
    if (polygonDraftRef.current.length < 3) return;
    props.onCreatePolygon?.(polygonDraftRef.current);
    setPolygonDraft([]);
  };
  const setGesture = (next: Gesture | null) => {
    gestureRef.current = next;
    setGestureState(next);
  };
  const keyboardStateRef = useRef({
    selectedHotspotId: props.selectedHotspotId,
    tool: props.tool,
    onCancelCreate: props.onCancelCreate,
    onDelete: props.onDelete,
    keyboardDeleteEnabled: props.keyboardDeleteEnabled !== false,
  });
  keyboardStateRef.current = {
    selectedHotspotId: props.selectedHotspotId,
    tool: props.tool,
    onCancelCreate: props.onCancelCreate,
    onDelete: props.onDelete,
    keyboardDeleteEnabled: props.keyboardDeleteEnabled !== false,
  };
  const handleKeyboardCommand = (event: KeyboardEvent | React.KeyboardEvent<HTMLDivElement>) => {
    if (isTextEntryKeyboardTarget(event.target)) return false;
    const keyboard = keyboardStateRef.current;
    if (
      event.key === 'Enter' &&
      keyboard.tool === 'draw-polygon' &&
      polygonDraftRef.current.length >= 3
    ) {
      event.preventDefault();
      event.stopPropagation();
      finishPolygon();
      return true;
    }
    if (
      event.key === 'Escape' &&
      (gestureRef.current || keyboard.tool === 'draw-rect' || keyboard.tool === 'draw-polygon')
    ) {
      event.preventDefault();
      event.stopPropagation();
      setGesture(null);
      setPolygonDraft([]);
      if (keyboard.tool === 'draw-rect' || keyboard.tool === 'draw-polygon')
        keyboard.onCancelCreate?.();
      return true;
    }
    if (
      (event.key === 'Delete' || event.key === 'Backspace') &&
      keyboard.keyboardDeleteEnabled &&
      keyboard.selectedHotspotId
    ) {
      event.preventDefault();
      event.stopPropagation();
      keyboard.onDelete(keyboard.selectedHotspotId);
      return true;
    }
    return false;
  };
  useEffect(() => {
    const element = rootRef.current;
    if (!element) return;
    const update = () => setViewport({ width: element.clientWidth, height: element.clientHeight });
    update();
    const observer = new ResizeObserver(update);
    observer.observe(element);
    return () => observer.disconnect();
  }, []);
  useEffect(() => onViewportChange?.(viewport), [onViewportChange, viewport]);
  useEffect(() => {
    if (!props.captureWindowKeyboard) return undefined;
    const onKeyDown = (event: KeyboardEvent) => {
      if (handleKeyboardCommand(event)) event.stopImmediatePropagation();
    };
    window.addEventListener('keydown', onKeyDown, true);
    return () => window.removeEventListener('keydown', onKeyDown, true);
  });
  const restoredCamera = clampImageStageCamera(
    viewport,
    props.imageSize,
    props.camera,
    32,
    props.zoomBasis,
  );
  useEffect(() => {
    if (viewport.width <= 0 || viewport.height <= 0) return;
    if (
      restoredCamera.zoom !== props.camera.zoom ||
      restoredCamera.pan.x !== props.camera.pan.x ||
      restoredCamera.pan.y !== props.camera.pan.y
    )
      props.onCameraChange(restoredCamera);
  }, [props, restoredCamera, viewport]);
  const cameraPan =
    gesture?.kind === 'pan'
      ? clampImageStageCamera(
          viewport,
          props.imageSize,
          {
            zoom: restoredCamera.zoom,
            pan: gesture.draft,
          },
          32,
          props.zoomBasis,
        ).pan
      : restoredCamera.pan;
  const imageRect = imageStageRect(
    viewport,
    props.imageSize,
    {
      zoom: restoredCamera.zoom,
      pan: cameraPan,
    },
    props.zoomBasis,
  );
  const onImageRectChange = props.onImageRectChange;
  const imageRectX = imageRect.x;
  const imageRectY = imageRect.y;
  const imageRectWidth = imageRect.width;
  const imageRectHeight = imageRect.height;
  useEffect(
    () =>
      onImageRectChange?.({
        x: imageRectX,
        y: imageRectY,
        width: imageRectWidth,
        height: imageRectHeight,
      }),
    [imageRectHeight, imageRectWidth, imageRectX, imageRectY, onImageRectChange],
  );
  const stageStateRef = useRef({
    viewport,
    imageSize: props.imageSize,
    restoredCamera,
    imageRect,
    zoomBasis: props.zoomBasis,
    onSelectionChange: props.onSelectionChange,
    onCameraChange: props.onCameraChange,
    onCreate: props.onCreate,
    onCommitBounds: props.onCommitBounds,
    onCommitPolygon: props.onCommitPolygon,
    snapToImagePixels: props.snapToImagePixels === true,
  });
  stageStateRef.current = {
    viewport,
    imageSize: props.imageSize,
    restoredCamera,
    imageRect,
    zoomBasis: props.zoomBasis,
    onSelectionChange: props.onSelectionChange,
    onCameraChange: props.onCameraChange,
    onCreate: props.onCreate,
    onCommitBounds: props.onCommitBounds,
    onCommitPolygon: props.onCommitPolygon,
    snapToImagePixels: props.snapToImagePixels === true,
  };

  useEffect(() => {
    const move = (event: MouseEvent) => {
      const active = gestureRef.current;
      if (!active) return;
      event.preventDefault();
      const state = stageStateRef.current;
      const current = pointInElement(rootRef.current, event.clientX, event.clientY);
      if (active.kind === 'polygon-vertex') {
        const raw = stageToImageUv(current, state.imageRect);
        const uv = { x: Math.max(0, Math.min(1, raw.x)), y: Math.max(0, Math.min(1, raw.y)) };
        const snap = state.snapToImagePixels !== event.altKey;
        const point = snap
          ? {
              x: Math.round(uv.x * state.imageSize.width) / state.imageSize.width,
              y: Math.round(uv.y * state.imageSize.height) / state.imageSize.height,
            }
          : uv;
        setGesture({
          ...active,
          draft: active.initial.map((vertex, index) => (index === active.index ? point : vertex)),
        });
        return;
      }
      if (active.kind === 'draw') {
        setGesture({
          ...active,
          current: stageToImageUv(current, state.imageRect),
          snapToPixels: state.snapToImagePixels !== event.altKey,
        });
        return;
      }
      if (active.kind === 'pan') {
        const delta = { x: current.x - active.start.x, y: current.y - active.start.y };
        const next = clampImageStageCamera(
          state.viewport,
          state.imageSize,
          {
            zoom: state.restoredCamera.zoom,
            pan: {
              x: active.initial.x + delta.x,
              y: active.initial.y + delta.y,
            },
          },
          32,
          state.zoomBasis,
        );
        setGesture({
          ...active,
          draft: next.pan,
          moved: active.moved || Math.hypot(delta.x, delta.y) >= minimumPanDistancePixels,
        });
        return;
      }
      const startUv = stageToImageUv(active.start, state.imageRect);
      const currentUv = stageToImageUv(current, state.imageRect);
      const delta = { x: currentUv.x - startUv.x, y: currentUv.y - startUv.y };
      const snapToPixels = state.snapToImagePixels !== event.altKey;
      const minimumSize = {
        x: Math.min(1, 4 / Math.max(1, state.imageRect.width)),
        y: Math.min(1, 4 / Math.max(1, state.imageRect.height)),
      };
      const draft =
        active.kind === 'move'
          ? snapToPixels
            ? moveNormalizedRectByImagePixels(active.initial, delta, state.imageSize)
            : moveNormalizedRect(active.initial, delta)
          : snapToPixels
            ? resizeNormalizedRectToImagePixels(
                active.initial,
                active.handle,
                delta,
                minimumSize,
                state.imageSize,
              )
            : resizeNormalizedRect(active.initial, active.handle, delta, minimumSize);
      setGesture({ ...active, draft });
    };
    const finish = (event: MouseEvent) => {
      const active = gestureRef.current;
      if (!active) return;
      event.preventDefault();
      const state = stageStateRef.current;
      if (active.kind === 'draw') {
        const rawBounds = normalizedRectFromPoints(active.start, active.current);
        const bounds = active.snapToPixels
          ? snapNormalizedRectToImagePixels(rawBounds, state.imageSize)
          : rawBounds;
        if (
          bounds.width * state.imageRect.width >= 4 &&
          bounds.height * state.imageRect.height >= 4
        )
          state.onCreate(bounds);
      } else if (active.kind === 'polygon-vertex') {
        if (
          active.draft.some(
            (vertex, index) =>
              vertex.x !== active.initial[index]?.x || vertex.y !== active.initial[index]?.y,
          )
        )
          state.onCommitPolygon?.(active.id, active.draft);
      } else if (active.kind === 'pan') {
        if (active.moved)
          state.onCameraChange({ zoom: state.restoredCamera.zoom, pan: active.draft });
        else state.onSelectionChange(null);
      } else if (
        active.draft.x !== active.initial.x ||
        active.draft.y !== active.initial.y ||
        active.draft.width !== active.initial.width ||
        active.draft.height !== active.initial.height
      ) {
        state.onCommitBounds(active.id, active.draft);
      }
      setGesture(null);
    };
    const cancel = () => setGesture(null);
    window.addEventListener('mousemove', move, { passive: false });
    window.addEventListener('mouseup', finish, { passive: false });
    window.addEventListener('blur', cancel);
    return () => {
      window.removeEventListener('mousemove', move);
      window.removeEventListener('mouseup', finish);
      window.removeEventListener('blur', cancel);
    };
  }, []);

  const startBackgroundGesture = (event: ReactMouseEvent<HTMLDivElement>) => {
    if (event.button !== 0) return;
    event.preventDefault();
    event.currentTarget.focus();
    const start = pointInElement(rootRef.current, event.clientX, event.clientY);
    if (props.tool === 'draw-polygon') {
      if (!props.onCreatePolygon || event.detail > 1 || polygonDraftRef.current.length >= 128)
        return;
      if (
        start.x < imageRect.x ||
        start.y < imageRect.y ||
        start.x > imageRect.x + imageRect.width ||
        start.y > imageRect.y + imageRect.height
      )
        return;
      const uv = stageToImageUv(start, imageRect);
      const point =
        Boolean(props.snapToImagePixels) !== event.altKey
          ? {
              x: Math.round(uv.x * props.imageSize.width) / props.imageSize.width,
              y: Math.round(uv.y * props.imageSize.height) / props.imageSize.height,
            }
          : uv;
      const last = polygonDraftRef.current.at(-1);
      if (!last || last.x !== point.x || last.y !== point.y)
        setPolygonDraft([...polygonDraftRef.current, point]);
      return;
    }
    if (props.tool === 'draw-rect') {
      setGesture({
        kind: 'draw',
        start: stageToImageUv(start, imageRect),
        current: stageToImageUv(start, imageRect),
        snapToPixels: Boolean(props.snapToImagePixels) !== event.altKey,
      });
      return;
    }
    setGesture({
      kind: 'pan',
      start,
      initial: restoredCamera.pan,
      draft: restoredCamera.pan,
      moved: false,
    });
  };

  const wheelStateRef = useRef({
    zoom: props.camera.zoom,
    imageSize: props.imageSize,
    pan: restoredCamera.pan,
    viewport,
    zoomBasis: props.zoomBasis,
    onCameraChange: (camera: ImageStageCamera) => props.onCameraChange(camera),
  });
  wheelStateRef.current = {
    zoom: props.camera.zoom,
    imageSize: props.imageSize,
    pan: restoredCamera.pan,
    viewport,
    zoomBasis: props.zoomBasis,
    onCameraChange: (camera: ImageStageCamera) => props.onCameraChange(camera),
  };

  useEffect(() => {
    const element = rootRef.current;
    if (!element) return;
    const wheel = (event: WheelEvent) => {
      event.preventDefault();
      const state = wheelStateRef.current;
      const nextZoom = Math.min(
        16,
        Math.max(
          state.zoomBasis === 'native' ? 0.001 : 0.1,
          state.zoom * Math.exp(-event.deltaY * 0.001),
        ),
      );
      state.onCameraChange(
        clampImageStageCamera(
          state.viewport,
          state.imageSize,
          {
            zoom: nextZoom,
            pan: state.pan,
          },
          32,
          state.zoomBasis,
        ),
      );
    };

    // React's delegated wheel listener may be passive in Chromium. The stage owns
    // the gesture, so install an explicitly non-passive listener at its boundary.
    element.addEventListener('wheel', wheel, { passive: false });
    return () => element.removeEventListener('wheel', wheel);
  }, []);

  const geometry = (item: HotspotStageItem): HotspotStageGeometry | null =>
    item.geometry ?? (item.bounds ? { kind: 'rect', bounds: item.bounds } : null);
  const draftBounds = (item: HotspotStageItem, itemGeometry: HotspotStageGeometry | null) =>
    gesture && (gesture.kind === 'move' || gesture.kind === 'resize') && gesture.id === item.id
      ? gesture.draft
      : itemGeometry?.kind === 'rect'
        ? itemGeometry.bounds
        : null;

  return (
    <div className={`flex min-h-0 ${props.className ?? ''}`} data-hotspot-image-stage="">
      <div
        ref={rootRef}
        className={`relative min-h-64 flex-1 touch-none overflow-hidden rounded border bg-muted/30 outline-none ${
          props.tool === 'draw-rect' || props.tool === 'draw-polygon'
            ? 'cursor-crosshair'
            : gesture?.kind === 'pan'
              ? 'cursor-grabbing'
              : 'cursor-grab'
        }`}
        tabIndex={0}
        onMouseDown={startBackgroundGesture}
        onDoubleClick={() => {
          if (props.tool === 'draw-polygon') finishPolygon();
        }}
        onKeyDown={(event) => {
          if (!props.captureWindowKeyboard) handleKeyboardCommand(event);
        }}
      >
        <div
          className="absolute overflow-hidden bg-black/10"
          data-image-layer=""
          style={{
            left: imageRect.x,
            top: imageRect.y,
            width: imageRect.width,
            height: imageRect.height,
            visibility: spatialLayersVisible ? 'visible' : 'hidden',
          }}
        >
          {props.videoUrl ? (
            <video
              key={props.videoUrl}
              ref={videoRef}
              className="pointer-events-none h-full w-full select-none object-fill"
              src={props.videoUrl}
              muted
              playsInline
              preload="auto"
              onLoadedMetadata={(event) => seekVideo(event.currentTarget, props.videoTimeMs ?? 0)}
              onLoadedData={() => setLoadedVideoUrl(props.videoUrl ?? null)}
            />
          ) : props.imageUrl ? (
            <img
              className="h-full w-full select-none object-fill"
              draggable={false}
              src={props.imageUrl}
              onLoad={() => setLoadedImageUrl(props.imageUrl ?? null)}
            />
          ) : null}
          {props.alphaVisualization ? <AlphaCoverageCanvas coverage={props.alphaCoverage} /> : null}
        </div>
        <div
          className="pointer-events-none absolute inset-0"
          data-placed-object-layer=""
          style={{ visibility: spatialLayersVisible ? 'visible' : 'hidden' }}
        >
          {props.placedObjectLayer}
        </div>
        <svg
          className="pointer-events-none absolute inset-0 z-10 size-full overflow-visible"
          data-geometry-layer=""
          style={{ visibility: spatialLayersVisible ? 'visible' : 'hidden' }}
        >
          {props.maskFeedback &&
            !gesture &&
            props.maskFeedback.regionId === props.selectedHotspotId && (
              <g
                data-mask-feedback=""
                opacity={0.55}
                transform={`translate(${imageRect.x} ${imageRect.y}) scale(${imageRect.width / props.maskFeedback.logicalSize.width} ${imageRect.height / props.maskFeedback.logicalSize.height})`}
              >
                {props.maskFeedback.tolerance > 0 && (
                  <path
                    data-mask-hit-tolerance=""
                    d={props.maskFeedback.path}
                    className="fill-amber-400 stroke-amber-400"
                    strokeWidth={2 * props.maskFeedback.tolerance}
                    strokeLinejoin="round"
                    strokeLinecap="round"
                  />
                )}
                <path
                  data-mask-exact-coverage=""
                  d={props.maskFeedback.path}
                  className="fill-cyan-400"
                />
              </g>
            )}
          {props.visibleImageGuide
            ? (() => {
                const guide = imageRectToStage(props.visibleImageGuide, imageRect);
                return (
                  <rect
                    x={guide.x}
                    y={guide.y}
                    width={guide.width}
                    height={guide.height}
                    className="fill-transparent stroke-foreground/70"
                    data-runtime-visible-area-guide=""
                    strokeWidth={2}
                    strokeDasharray="8 5"
                    vectorEffect="non-scaling-stroke"
                  />
                );
              })()
            : null}
          {props.hotspots.map((item) => {
            const itemGeometry = geometry(item);
            const selected = item.id === props.selectedHotspotId;
            const selectOnly = (event: ReactMouseEvent<SVGGElement>) => {
              if (props.tool !== 'select' || event.button !== 0) return;
              event.preventDefault();
              event.stopPropagation();
              props.onSelectionChange(item.id);
            };
            if (!itemGeometry) return null;
            // The dashed stroke is expressed in neutral Visual logical pixels,
            // independently of the zoomed, undilated geometry and native mask.
            const toleranceX = (item.hitTolerance?.x ?? 0) * imageRect.width;
            const toleranceY = (item.hitTolerance?.y ?? 0) * imageRect.height;
            const toleranceTransform = `translate(${imageRect.x} ${imageRect.y}) scale(${toleranceX} ${toleranceY})`;
            if (itemGeometry.kind === 'polygon') {
              const vertices =
                gesture?.kind === 'polygon-vertex' && gesture.id === item.id
                  ? gesture.draft
                  : itemGeometry.vertices;
              const points = vertices
                .map((vertex) => imageUvToStage(vertex, imageRect))
                .map((vertex) => `${vertex.x},${vertex.y}`)
                .join(' ');
              return (
                <g
                  key={item.id}
                  role="button"
                  aria-label={item.label}
                  className="pointer-events-auto"
                  data-hotspot-id={item.id}
                  data-hotspot-geometry="polygon"
                  data-selected={selected ? 'true' : 'false'}
                  onMouseDown={selectOnly}
                >
                  {selected && !item.masked && toleranceX > 0 && toleranceY > 0 && (
                    <polygon
                      data-hit-tolerance-guide=""
                      points={vertices
                        .map(
                          (vertex) =>
                            `${(vertex.x * imageRect.width) / toleranceX},${(vertex.y * imageRect.height) / toleranceY}`,
                        )
                        .join(' ')}
                      transform={toleranceTransform}
                      className="pointer-events-none fill-none stroke-amber-400/70"
                      strokeWidth={2}
                      strokeLinejoin="round"
                      strokeDasharray="1 1"
                    />
                  )}
                  <polygon
                    points={points}
                    className={
                      item.masked
                        ? 'fill-transparent stroke-primary'
                        : 'fill-primary/15 stroke-primary'
                    }
                    strokeWidth={2}
                    vectorEffect="non-scaling-stroke"
                  />
                  {vertices.map((vertex, index) => {
                    const stage = imageUvToStage(vertex, imageRect);
                    return (
                      <circle
                        key={index}
                        cx={stage.x}
                        cy={stage.y}
                        r={selected && props.onCommitPolygon ? 5 : 2}
                        className={
                          selected && props.onCommitPolygon
                            ? 'pointer-events-auto cursor-move fill-primary'
                            : 'pointer-events-none fill-primary'
                        }
                        onMouseDown={(event) => {
                          if (
                            !selected ||
                            props.tool !== 'select' ||
                            !props.onCommitPolygon ||
                            event.button !== 0
                          )
                            return;
                          event.preventDefault();
                          event.stopPropagation();
                          setGesture({
                            kind: 'polygon-vertex',
                            id: item.id,
                            index,
                            initial: vertices,
                            draft: vertices,
                          });
                        }}
                      />
                    );
                  })}
                </g>
              );
            }
            const bounds = draftBounds(item, itemGeometry) ?? itemGeometry.bounds;
            const rect = imageRectToStage(bounds, imageRect);
            const beginMove = (event: ReactMouseEvent<SVGGElement>) => {
              if (props.tool !== 'select' || event.button !== 0) return;
              event.preventDefault();
              event.stopPropagation();
              props.onSelectionChange(item.id);
              setGesture({
                kind: 'move',
                id: item.id,
                start: pointInElement(rootRef.current, event.clientX, event.clientY),
                initial: bounds,
                draft: bounds,
              });
            };
            return (
              <g
                key={item.id}
                role="button"
                aria-label={item.label}
                className="pointer-events-auto"
                data-hotspot-id={item.id}
                data-hotspot-geometry="rect"
                data-selected={selected ? 'true' : 'false'}
                onMouseDown={beginMove}
              >
                {selected && !item.masked && toleranceX > 0 && toleranceY > 0 && (
                  <rect
                    data-hit-tolerance-guide=""
                    x={(rect.x - imageRect.x) / toleranceX}
                    y={(rect.y - imageRect.y) / toleranceY}
                    width={rect.width / toleranceX}
                    height={rect.height / toleranceY}
                    transform={toleranceTransform}
                    className="pointer-events-none fill-none stroke-amber-400/70"
                    strokeWidth={2}
                    strokeLinejoin="round"
                    strokeDasharray="1 1"
                  />
                )}
                <rect
                  x={rect.x}
                  y={rect.y}
                  width={rect.width}
                  height={rect.height}
                  className={
                    item.masked
                      ? 'fill-transparent stroke-primary'
                      : 'fill-primary/15 stroke-primary'
                  }
                  strokeWidth={2}
                  vectorEffect="non-scaling-stroke"
                />
                <text
                  x={rect.x + 4}
                  y={rect.y + 12}
                  className="pointer-events-none fill-foreground text-[10px]"
                >
                  {item.label}
                </text>
              </g>
            );
          })}
          {polygonDraft.length > 0 && (
            <g data-polygon-draft="" className="pointer-events-none">
              <polyline
                points={polygonDraft
                  .map((vertex) => imageUvToStage(vertex, imageRect))
                  .map(({ x, y }) => `${x},${y}`)
                  .join(' ')}
                className="fill-none stroke-primary"
                strokeWidth={2}
              />
              {polygonDraft.map((vertex, index) => {
                const point = imageUvToStage(vertex, imageRect);
                return (
                  <circle key={index} cx={point.x} cy={point.y} r={4} className="fill-primary" />
                );
              })}
            </g>
          )}
        </svg>
        <svg
          className="pointer-events-none absolute inset-0 z-20 size-full overflow-visible"
          data-handles-feedback-layer=""
          style={{ visibility: spatialLayersVisible ? 'visible' : 'hidden' }}
        >
          {props.hotspots.map((item) => {
            if (item.id !== props.selectedHotspotId) return null;
            const itemGeometry = geometry(item);
            const bounds = draftBounds(item, itemGeometry);
            if (!bounds) return null;
            const rect = imageRectToStage(bounds, imageRect);
            return handles.map((handle) => {
              const centerX =
                rect.x + (Number.parseFloat(handlePosition[handle].left) / 100) * rect.width;
              const centerY =
                rect.y + (Number.parseFloat(handlePosition[handle].top) / 100) * rect.height;
              return (
                <g key={`${item.id}-${handle}`}>
                  <rect
                    data-resize-handle={handle}
                    x={centerX - resizeHandleHitSize / 2}
                    y={centerY - resizeHandleHitSize / 2}
                    width={resizeHandleHitSize}
                    height={resizeHandleHitSize}
                    fill="transparent"
                    style={{ cursor: handleCursor[handle], pointerEvents: 'all' }}
                    onMouseDown={(event) => {
                      if (props.tool !== 'select' || event.button !== 0) return;
                      event.preventDefault();
                      event.stopPropagation();
                      setGesture({
                        kind: 'resize',
                        id: item.id,
                        handle,
                        start: pointInElement(rootRef.current, event.clientX, event.clientY),
                        initial: bounds,
                        draft: bounds,
                      });
                    }}
                  />
                  <rect
                    data-resize-handle-visual={handle}
                    x={centerX - resizeHandleVisualSize / 2}
                    y={centerY - resizeHandleVisualSize / 2}
                    width={resizeHandleVisualSize}
                    height={resizeHandleVisualSize}
                    className="pointer-events-none fill-background stroke-foreground"
                  />
                </g>
              );
            });
          })}
          {gesture?.kind === 'draw'
            ? (() => {
                const rawBounds = normalizedRectFromPoints(gesture.start, gesture.current);
                const bounds = gesture.snapToPixels
                  ? snapNormalizedRectToImagePixels(rawBounds, props.imageSize)
                  : rawBounds;
                const rect = imageRectToStage(bounds, imageRect);
                return (
                  <rect
                    className="pointer-events-none fill-primary/10 stroke-primary"
                    data-hotspot-draft="draw"
                    x={rect.x}
                    y={rect.y}
                    width={rect.width}
                    height={rect.height}
                    strokeWidth={2}
                    strokeDasharray="6 4"
                    vectorEffect="non-scaling-stroke"
                  />
                );
              })()
            : null}
        </svg>
      </div>
      <div className="w-48 shrink-0 overflow-auto border-l p-2" aria-label="Hotspots">
        {props.hotspots.length === 0 ? (
          <p className="text-xs text-muted-foreground">No hotspots.</p>
        ) : (
          props.hotspots.map((item) => (
            <button
              key={item.id}
              type="button"
              className="flex w-full items-center gap-2 rounded px-2 py-1 text-left text-sm hover:bg-muted"
              data-selected={item.id === props.selectedHotspotId ? 'true' : 'false'}
              onClick={() => props.onSelectionChange(item.id)}
            >
              <span className="min-w-0 flex-1 truncate">{item.label}</span>
              {item.inputOrder === undefined ? null : (
                <span className="shrink-0 text-[10px] text-muted-foreground">
                  Order {item.inputOrder}
                </span>
              )}
            </button>
          ))
        )}
      </div>
    </div>
  );
}

function AlphaCoverageCanvas({ coverage }: { coverage?: ImageData | null }) {
  const canvasRef = useRef<HTMLCanvasElement | null>(null);
  useEffect(() => {
    const canvas = canvasRef.current;
    if (!canvas || !coverage) return;
    canvas.width = coverage.width;
    canvas.height = coverage.height;
    canvas.getContext('2d')?.putImageData(coverage, 0, 0);
  }, [coverage]);
  return (
    <canvas
      ref={canvasRef}
      className="pointer-events-none absolute inset-0 size-full opacity-50"
      data-alpha-visualization=""
    />
  );
}

export const ImageHotspotEditor = HotspotImageStage;
