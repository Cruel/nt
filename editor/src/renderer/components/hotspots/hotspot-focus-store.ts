import {
  visualImageAssetId,
  visualSchema,
} from '../../../shared/project-schema/authoring-animations';
import { create } from 'zustand';
import { z } from 'zod';
import type { HotspotTool } from '@/components/image-stage/hotspot-view-state';
import type { ImageStageCamera } from '@/components/image-stage/image-stage-transforms';
import { editorI18n } from '@/i18n';
import { useProjectStore } from '@/project/project-store';
import { toJsonValue, type JsonValue } from '@/project/json-value';
import { useDraftDirtyStore } from '@/workbench/draft-dirty-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { isAuthoringProjectView } from '../../../shared/project-schema/authoring-project-view';
import {
  imageAssetMetadataSchema,
  parseAssetData,
} from '../../../shared/project-schema/authoring-assets';
import type { ImageNormalizedRect } from '../../../shared/project-schema/authoring-hotspots';
import { interactableInputRegionSchema } from '../../../shared/project-schema/authoring-interactables';
import type { EditableHotspot } from './hotspot-types';
import { stageNamedInputRegionSchema } from '../../../shared/project-schema/authoring-spatial';
import {
  captureStageVisualFocus,
  captureStageVisualMasks,
  type StageVisualFocusBaseline,
  type StageVisualFocusOrigin,
  type StageVisualMaskSources,
  type StageVisualRegion,
} from './stage-visual-focus-session';
import { stageFocusItem, stageFocusRect } from './stage-visual-focus-items';
import { commitStageVisualFocus } from './stage-visual-focus-commit';
import {
  captureInteractableVisualFocus,
  commitInteractableVisualFocus,
  interactableFocusItem,
  updateInteractableFocusGeometry,
  type InteractableVisualFocusBaseline,
} from './interactable-visual-focus';
import {
  addHotspotGeometry,
  createHotspotFocusHistory,
  deleteHotspotGeometry,
  hotspotGeometryChanged,
  redoHotspotGeometry,
  replaceHotspotFocusItem,
  setHotspotMotionKeyframe,
  undoHotspotGeometry,
  type HotspotFocusHistory,
} from './hotspot-focus-session';

export type HotspotFocusOwnerKind = 'interactable' | 'stage';
export type HotspotFocusMode = 'regions';

interface StageVisualFocusState {
  baseline: StageVisualFocusBaseline;
  maskSources: StageVisualMaskSources;
  physicalSources?: Record<string, string | null>;
}
interface InteractableVisualFocusState {
  baseline: InteractableVisualFocusBaseline;
  maskSources: StageVisualMaskSources;
  physicalSources?: Record<string, string | null>;
}

export interface HotspotFocusReturnViewportScreenRect {
  x: number;
  y: number;
  width: number;
  height: number;
}

const hotspotFocusSourceIdentitySchema = z
  .object({
    sourcePath: z.string().min(1),
    contentHash: z.string().nullable(),
    byteSize: z.number().nonnegative().nullable(),
    importedAt: z.string().nullable(),
    thumbnailRevision: z.string().nullable(),
    imageMetadata: imageAssetMetadataSchema,
  })
  .strict();
export type HotspotFocusSourceIdentity = z.infer<typeof hotspotFocusSourceIdentitySchema>;

export interface HotspotFocusSession {
  tabId: string;
  ownerKind: HotspotFocusOwnerKind;
  ownerId: string;
  assetId: string | null;
  sourceIdentity: HotspotFocusSourceIdentity | null;
  mode: HotspotFocusMode;
  initialItems: readonly EditableHotspot[];
  history: HotspotFocusHistory;
  selectedHotspotId: string | null;
  tool: HotspotTool;
  camera: ImageStageCamera;
  cameraInitialized: boolean;
  snapToPixels: boolean;
  returnViewportScreenRect: HotspotFocusReturnViewportScreenRect | null;
  entryTransitionPending: boolean;
  stageVisual?: StageVisualFocusState;
  interactableVisual?: InteractableVisualFocusState;
}

interface RememberedFocusView {
  camera: ImageStageCamera;
  cameraInitialized: boolean;
  snapToPixels: boolean;
}

interface StartHotspotFocusSession {
  tabId: string;
  ownerKind: HotspotFocusOwnerKind;
  ownerId: string;
  assetId: string | null;
  mode: HotspotFocusMode;
  items: readonly EditableHotspot[];
  selectedHotspotId?: string | null;
  returnViewportScreenRect?: HotspotFocusReturnViewportScreenRect | null;
  stageVisual?: StageVisualFocusState;
  interactableVisual?: InteractableVisualFocusState;
}

interface HotspotFocusStoreState {
  sessionsByTabId: Record<string, HotspotFocusSession>;
  rememberedViewsByTarget: Record<string, RememberedFocusView>;
  start: (input: StartHotspotFocusSession) => void;
  startStageVisual: (tabId: string, origin: StageVisualFocusOrigin) => boolean;
  startInteractableVisual: (tabId: string, ownerId: string, selectedId?: string) => boolean;
  restoreStageVisual: (tabId: string, stageId: string) => boolean;
  setStageRegion: (tabId: string, region: StageVisualRegion) => void;
  restore: (input: StartHotspotFocusSession) => boolean;
  setSelection: (tabId: string, selectedHotspotId: string | null) => void;
  setTool: (tabId: string, tool: HotspotTool) => void;
  setCamera: (tabId: string, camera: ImageStageCamera) => void;
  initializeCamera: (tabId: string, camera: ImageStageCamera) => void;
  setSnapToPixels: (tabId: string, snapToPixels: boolean) => void;
  consumeEntryTransition: (tabId: string) => void;
  add: (tabId: string, hotspot: EditableHotspot) => void;
  setBounds: (tabId: string, hotspotId: string, bounds: ImageNormalizedRect) => void;
  setMotionKeyframe: (
    tabId: string,
    hotspotId: string,
    motionId: string,
    timeMs: number,
    bounds: ImageNormalizedRect,
    active: boolean,
    interpolation: 'hold' | 'linear',
  ) => void;
  delete: (tabId: string, hotspotId: string) => void;
  undo: (tabId: string) => void;
  redo: (tabId: string) => void;
  commit: (tabId: string) => Promise<boolean>;
  discard: (tabId: string) => boolean;
  reset: () => void;
}

export const HOTSPOT_FOCUS_DRAFT_SCHEMA = 'noveltea.editor.draft.hotspot-focus';

const stageVisualFocusStateSchema = z
  .object({
    baseline: z
      .object({
        origin: z
          .object({ stageId: z.string().min(1), nodePath: z.array(z.string().min(1)).min(1) })
          .strict(),
        storage: z.enum(['single', 'named']),
        source: z.json(),
        visual: visualSchema,
        bounds: z
          .object({
            x: z.number().finite(),
            y: z.number().finite(),
            width: z.number().positive(),
            height: z.number().positive(),
          })
          .strict(),
        regions: z.array(stageNamedInputRegionSchema).max(128),
      })
      .strict(),
    maskSources: z.record(z.string(), z.json()),
    physicalSources: z.record(z.string(), z.string().nullable()).optional(),
  })
  .strict();
const interactableVisualFocusStateSchema = stageVisualFocusStateSchema.extend({
  baseline: stageVisualFocusStateSchema.shape.baseline
    .omit({ origin: true, storage: true, regions: true })
    .extend({
      ownerId: z.string().min(1),
      regions: interactableInputRegionSchema.array().max(128),
    }),
});

const hotspotFocusDraftPayloadSchema = z
  .object({
    ownerKind: z.enum(['interactable', 'stage']),
    ownerId: z.string(),
    assetId: z.string().nullable(),
    sourceIdentity: hotspotFocusSourceIdentitySchema.nullable(),
    mode: z.literal('regions'),
    stageVisual: stageVisualFocusStateSchema.optional(),
    interactableVisual: interactableVisualFocusStateSchema.optional(),
    initialItems: z.array(z.unknown()),
    currentItems: z.array(z.unknown()),
    selectedHotspotId: z.string().nullable(),
    tool: z.enum(['select', 'draw-rect', 'draw-polygon', 'pan']),
    camera: z
      .object({
        zoom: z.number(),
        pan: z.object({ x: z.number(), y: z.number() }).strict(),
      })
      .strict(),
    cameraInitialized: z.boolean(),
    snapToPixels: z.boolean(),
  })
  .strict();

const draftKey = (tabId: string) => `hotspot-focus:${tabId}`;
const targetKey = (
  session: Pick<HotspotFocusSession, 'ownerKind' | 'ownerId' | 'assetId' | 'stageVisual'>,
) =>
  session.stageVisual
    ? JSON.stringify([
        'stage',
        session.ownerId,
        session.stageVisual.baseline.origin.nodePath,
        session.assetId,
      ])
    : `${session.ownerKind}:${session.ownerId}:${session.assetId ?? 'none'}`;

function sourceIdentityForAsset(
  document: ReturnType<typeof useProjectStore.getState>['document'],
  assetId: string | null,
): HotspotFocusSourceIdentity | null {
  if (!assetId || !isAuthoringProjectView(document)) return null;
  const data = parseAssetData(document.assets[assetId]?.data);
  if (data?.kind !== 'image' || !data.imageMetadata) return null;
  return {
    sourcePath: data.source.path,
    contentHash: data.contentHash ?? null,
    byteSize: data.byteSize ?? null,
    importedAt: data.importedAt ?? null,
    thumbnailRevision: data.preview?.thumbnailRevision ?? null,
    imageMetadata: {
      width: data.imageMetadata.width,
      height: data.imageMetadata.height,
      hasAlpha: data.imageMetadata.hasAlpha,
      orientation: data.imageMetadata.orientation,
    },
  };
}

function stagePhysicalAssetIds(session: HotspotFocusSession): string[] {
  const stage = session.stageVisual ?? session.interactableVisual;
  const project = useProjectStore.getState().admittedProject;
  if (!stage || !project) return [];
  const visual = stage.baseline.visual;
  const visualIds =
    visual.kind === 'image'
      ? [visual.image.$ref.id]
      : visual.kind === 'video'
        ? [visual.video.$ref.id]
        : (project.animations[visual.animation.$ref.id]?.data.motions ?? []).flatMap((motion) =>
            motion.kind === 'sprite-sequence'
              ? motion.frames.map((frame) => frame.image.$ref.id)
              : [motion.video.$ref.id],
          );
  return [...new Set([...visualIds, ...Object.keys(stage.maskSources)])];
}

const stagePhysicalReads = new WeakMap<
  StageVisualFocusBaseline | InteractableVisualFocusBaseline,
  Map<string, Promise<string | null>>
>();

function captureStagePhysicalSources(session: HotspotFocusSession | undefined) {
  const stage = session?.stageVisual ?? session?.interactableVisual;
  const projectSessionId = useProjectStore.getState().projectSessionId;
  if (!session || !stage || !projectSessionId) return;
  let reads = stagePhysicalReads.get(stage.baseline);
  if (!reads) {
    reads = new Map();
    stagePhysicalReads.set(stage.baseline, reads);
  }
  for (const id of stagePhysicalAssetIds(session)) {
    if (Object.hasOwn(stage.physicalSources ?? {}, id) || reads.has(id)) continue;
    const read = window.noveltea.resolveProjectOriginalAssetUrl(projectSessionId, id).then(
      (result) => (result.ok ? result.contentHash : null),
      () => null,
    );
    reads.set(id, read);
    void read.then((hash) => {
      const current = useHotspotFocusStore.getState().sessionsByTabId[session.tabId];
      if (
        (current?.stageVisual ?? current?.interactableVisual)?.baseline !== stage.baseline ||
        useProjectStore.getState().projectSessionId !== projectSessionId
      )
        return;
      if (!current) return;
      const physicalSources = { [id]: hash };
      const next = current.stageVisual
        ? {
            ...current,
            stageVisual: {
              ...current.stageVisual,
              physicalSources: {
                ...current.stageVisual.physicalSources,
                ...physicalSources,
              },
            },
          }
        : {
            ...current,
            interactableVisual: {
              ...current.interactableVisual!,
              physicalSources: {
                ...current.interactableVisual?.physicalSources,
                ...physicalSources,
              },
            },
          };
      useHotspotFocusStore.setState((state) => ({
        sessionsByTabId: { ...state.sessionsByTabId, [session.tabId]: next },
      }));
      syncDraftEntry(next);
    });
  }
}

async function verifyStagePhysicalSources(session: HotspotFocusSession) {
  const projectSessionId = useProjectStore.getState().projectSessionId;
  const stage = session.stageVisual ?? session.interactableVisual;
  if (!stage || !projectSessionId) return;
  const reads = stagePhysicalReads.get(stage.baseline);
  for (const id of stagePhysicalAssetIds(session)) {
    const expected = Object.hasOwn(stage.physicalSources ?? {}, id)
      ? stage.physicalSources![id]
      : await reads?.get(id);
    const result = await window.noveltea.resolveProjectOriginalAssetUrl(projectSessionId, id);
    if (
      !expected ||
      !result.ok ||
      result.contentHash !== expected ||
      useProjectStore.getState().projectSessionId !== projectSessionId
    )
      throw new Error('stale-source');
  }
}

function syncDraftEntry(session: HotspotFocusSession | undefined) {
  if (!session) return;
  const dirty = hotspotGeometryChanged(session.initialItems, session.history.present);
  useDraftDirtyStore.getState().setDraftDirty(draftKey(session.tabId), {
    tabId: session.tabId,
    dirty,
    label: editorI18n.t('workspace:hotspots.focus.draftLabel'),
    schema: HOTSPOT_FOCUS_DRAFT_SCHEMA,
    payload: toJsonValue({
      ownerKind: session.ownerKind,
      ownerId: session.ownerId,
      assetId: session.assetId,
      sourceIdentity: session.sourceIdentity,
      mode: session.mode,
      ...(session.stageVisual ? { stageVisual: session.stageVisual } : {}),
      ...(session.interactableVisual ? { interactableVisual: session.interactableVisual } : {}),
      initialItems: session.stageVisual
        ? session.initialItems.map((item) => item.stageRegion)
        : session.interactableVisual
          ? session.initialItems.map((item) => item.interactableRegion)
          : session.initialItems,
      currentItems: session.stageVisual
        ? session.history.present.map((item) => item.stageRegion)
        : session.interactableVisual
          ? session.history.present.map((item) => item.interactableRegion)
          : session.history.present,
      selectedHotspotId: session.selectedHotspotId,
      tool: session.tool,
      camera: session.camera,
      cameraInitialized: session.cameraInitialized,
      snapToPixels: session.snapToPixels,
    }),
    apply: () => useHotspotFocusStore.getState().commit(session.tabId),
    discard: () => useHotspotFocusStore.getState().discard(session.tabId),
  });
}

function parseDraftPayload(value: JsonValue | undefined) {
  const parsedPayload = hotspotFocusDraftPayloadSchema.safeParse(value);
  if (!parsedPayload.success) return null;
  const payload = parsedPayload.data;
  if (payload.ownerKind === 'stage') {
    if (
      payload.mode !== 'regions' ||
      !payload.stageVisual ||
      payload.interactableVisual ||
      payload.stageVisual.baseline.origin.stageId !== payload.ownerId
    )
      return null;
  } else {
    if (
      !payload.interactableVisual ||
      payload.stageVisual ||
      payload.mode !== 'regions' ||
      payload.interactableVisual.baseline.ownerId !== payload.ownerId
    )
      return null;
  }
  const parseItems = (items: unknown[]): readonly EditableHotspot[] | null => {
    if (payload.interactableVisual) {
      const parsed = interactableInputRegionSchema.array().max(128).safeParse(items);
      return parsed.success && parsed.data.every((region) => region.shape.kind !== 'box')
        ? parsed.data.map(interactableFocusItem)
        : null;
    }
    if (payload.stageVisual) {
      const parsed = stageNamedInputRegionSchema.array().max(128).safeParse(items);
      if (!parsed.success) return null;
      return parsed.data.map((region) =>
        stageFocusItem(region, payload.stageVisual!.baseline.bounds),
      );
    }
    return null;
  };
  const initialItems = parseItems(payload.initialItems);
  const currentItems = parseItems(payload.currentItems);
  if (!initialItems || !currentItems) return null;
  return {
    ownerKind: payload.ownerKind,
    ownerId: payload.ownerId,
    assetId: payload.assetId,
    sourceIdentity: payload.sourceIdentity,
    mode: payload.mode,
    initialItems,
    currentItems,
    selectedHotspotId: payload.selectedHotspotId,
    tool: payload.tool,
    camera: payload.camera,
    cameraInitialized: payload.cameraInitialized,
    snapToPixels: payload.snapToPixels,
    ...(payload.stageVisual ? { stageVisual: payload.stageVisual } : {}),
    ...(payload.interactableVisual ? { interactableVisual: payload.interactableVisual } : {}),
  } satisfies Omit<
    HotspotFocusSession,
    'tabId' | 'history' | 'returnViewportScreenRect' | 'entryTransitionPending'
  > & {
    currentItems: readonly EditableHotspot[];
  };
}

function closeSession(tabId: string, session: HotspotFocusSession | undefined) {
  if (session) {
    useHotspotFocusStore.setState((state) => ({
      sessionsByTabId: Object.fromEntries(
        Object.entries(state.sessionsByTabId).filter(([key]) => key !== tabId),
      ),
      rememberedViewsByTarget: {
        ...state.rememberedViewsByTarget,
        [targetKey(session)]: {
          camera: session.camera,
          cameraInitialized: session.cameraInitialized,
          snapToPixels: session.snapToPixels,
        },
      },
    }));
  }
  useDraftDirtyStore.getState().clearDraftDirty(draftKey(tabId));
}

const pendingStageFocusCommits = new Set<string>();

export const useHotspotFocusStore = create<HotspotFocusStoreState>()((set, get) => ({
  sessionsByTabId: {},
  rememberedViewsByTarget: {},
  start: (input) => {
    if (pendingStageFocusCommits.has(input.tabId)) return;
    if (
      input.mode !== 'regions' ||
      (input.ownerKind === 'stage'
        ? !input.stageVisual ||
          !!input.interactableVisual ||
          input.stageVisual.baseline.origin.stageId !== input.ownerId
        : input.ownerKind !== 'interactable' ||
          !input.interactableVisual ||
          !!input.stageVisual ||
          input.interactableVisual.baseline.ownerId !== input.ownerId)
    )
      return;
    const existing = get().sessionsByTabId[input.tabId];
    if (
      existing &&
      existing.ownerKind === input.ownerKind &&
      existing.ownerId === input.ownerId &&
      existing.assetId === input.assetId &&
      existing.mode === input.mode &&
      targetKey(existing) === targetKey(input)
    )
      return;
    const key = targetKey(input);
    const remembered = get().rememberedViewsByTarget[key];
    const session: HotspotFocusSession = {
      tabId: input.tabId,
      ownerKind: input.ownerKind,
      ownerId: input.ownerId,
      assetId: input.assetId,
      sourceIdentity: sourceIdentityForAsset(useProjectStore.getState().document, input.assetId),
      mode: input.mode,
      initialItems: input.items,
      history: createHotspotFocusHistory(input.items),
      selectedHotspotId: input.selectedHotspotId ?? null,
      tool: 'select',
      camera: remembered?.camera ?? { zoom: 1, pan: { x: 0, y: 0 } },
      cameraInitialized: remembered?.cameraInitialized ?? false,
      snapToPixels: remembered?.snapToPixels ?? true,
      returnViewportScreenRect: input.returnViewportScreenRect ?? null,
      entryTransitionPending: true,
      ...(input.stageVisual ? { stageVisual: input.stageVisual } : {}),
      ...(input.interactableVisual ? { interactableVisual: input.interactableVisual } : {}),
    };
    set((state) => ({
      sessionsByTabId: { ...state.sessionsByTabId, [input.tabId]: session },
    }));
    syncDraftEntry(session);
  },
  startStageVisual: (tabId, origin) => {
    const project = useProjectStore.getState().admittedProject;
    if (!project) return false;
    const baseline = captureStageVisualFocus(project, origin);
    if (!baseline) return false;
    get().start({
      tabId,
      ownerKind: 'stage',
      ownerId: origin.stageId,
      assetId: visualImageAssetId(project, baseline.visual),
      mode: 'regions',
      items: baseline.regions.map((region) => stageFocusItem(region, baseline.bounds)),
      stageVisual: { baseline, maskSources: captureStageVisualMasks(project, baseline.regions) },
    });
    captureStagePhysicalSources(get().sessionsByTabId[tabId]);
    return true;
  },
  startInteractableVisual: (tabId, ownerId, selectedId) => {
    const project = useProjectStore.getState().admittedProject;
    if (!project) return false;
    const baseline = captureInteractableVisualFocus(project, ownerId);
    if (!baseline) return false;
    const items = baseline.regions
      .filter((region) => region.shape.kind !== 'box')
      .map(interactableFocusItem);
    get().start({
      tabId,
      ownerKind: 'interactable',
      ownerId,
      assetId: visualImageAssetId(project, baseline.visual),
      mode: 'regions',
      items,
      selectedHotspotId: selectedId,
      interactableVisual: {
        baseline,
        maskSources: captureStageVisualMasks(
          project,
          items.map((item) => item.stageRegion!),
        ),
      },
    });
    captureStagePhysicalSources(get().sessionsByTabId[tabId]);
    return true;
  },
  restoreStageVisual: (tabId, stageId) =>
    get().restore({
      tabId,
      ownerKind: 'stage',
      ownerId: stageId,
      assetId: null,
      mode: 'regions',
      items: [],
    }),
  setStageRegion: (tabId, region) => {
    if (pendingStageFocusCommits.has(tabId)) return;
    const project = useProjectStore.getState().admittedProject;
    if (!project) return;
    set((state) => {
      const session = state.sessionsByTabId[tabId];
      if (session?.interactableVisual) {
        const item = session.history.present.find((candidate) => candidate.id === region.id);
        if (!item) return state;
        const history = replaceHotspotFocusItem(
          session.history,
          updateInteractableFocusGeometry(item, region),
        );
        if (history === session.history) return state;
        return {
          sessionsByTabId: {
            ...state.sessionsByTabId,
            [tabId]: {
              ...session,
              history,
              interactableVisual: {
                ...session.interactableVisual,
                maskSources: captureStageVisualMasks(
                  project,
                  [region],
                  session.interactableVisual.maskSources,
                ),
              },
            },
          },
        };
      }
      if (!session?.stageVisual || !session.history.present.some((item) => item.id === region.id))
        return state;
      const history = replaceHotspotFocusItem(
        session.history,
        stageFocusItem(region, session.stageVisual.baseline.bounds),
      );
      if (history === session.history) return state;
      const stageVisual = {
        ...session.stageVisual,
        maskSources: captureStageVisualMasks(project, [region], session.stageVisual.maskSources),
      };
      return {
        sessionsByTabId: {
          ...state.sessionsByTabId,
          [tabId]: { ...session, history, stageVisual },
        },
      };
    });
    captureStagePhysicalSources(get().sessionsByTabId[tabId]);
    syncDraftEntry(get().sessionsByTabId[tabId]);
  },
  restore: (input) => {
    if (get().sessionsByTabId[input.tabId]) return true;
    const drafts = useDraftDirtyStore.getState();
    const entry = drafts.entriesByKey[draftKey(input.tabId)];
    if (!entry || entry.schema !== HOTSPOT_FOCUS_DRAFT_SCHEMA) return false;
    const payload = parseDraftPayload(entry.payload);
    if (!payload || payload.ownerKind !== input.ownerKind || payload.ownerId !== input.ownerId) {
      drafts.clearDraftDirty(draftKey(input.tabId));
      return false;
    }
    const session: HotspotFocusSession = {
      tabId: input.tabId,
      ownerKind: payload.ownerKind,
      ownerId: payload.ownerId,
      assetId: payload.assetId,
      sourceIdentity: payload.sourceIdentity,
      mode: payload.mode,
      initialItems: payload.initialItems,
      history: hotspotGeometryChanged(payload.initialItems, payload.currentItems)
        ? { past: [payload.initialItems], present: payload.currentItems, future: [] }
        : createHotspotFocusHistory(payload.initialItems),
      selectedHotspotId: payload.selectedHotspotId,
      tool: payload.tool,
      camera: payload.camera,
      cameraInitialized: payload.cameraInitialized,
      snapToPixels: payload.snapToPixels,
      returnViewportScreenRect: input.returnViewportScreenRect ?? null,
      entryTransitionPending: false,
      ...(payload.stageVisual ? { stageVisual: payload.stageVisual } : {}),
      ...(payload.interactableVisual ? { interactableVisual: payload.interactableVisual } : {}),
    };
    set((state) => ({
      sessionsByTabId: { ...state.sessionsByTabId, [input.tabId]: session },
    }));
    syncDraftEntry(session);
    return true;
  },
  consumeEntryTransition: (tabId) => {
    set((state) => {
      const session = state.sessionsByTabId[tabId];
      if (!session || !session.entryTransitionPending) return state;
      return {
        sessionsByTabId: {
          ...state.sessionsByTabId,
          [tabId]: { ...session, entryTransitionPending: false },
        },
      };
    });
  },
  setSelection: (tabId, selectedHotspotId) => {
    set((state) => {
      const session = state.sessionsByTabId[tabId];
      return session
        ? {
            sessionsByTabId: {
              ...state.sessionsByTabId,
              [tabId]: { ...session, selectedHotspotId },
            },
          }
        : state;
    });
    syncDraftEntry(get().sessionsByTabId[tabId]);
  },
  setTool: (tabId, tool) => {
    set((state) => {
      const session = state.sessionsByTabId[tabId];
      return session &&
        (tool !== 'draw-polygon' || !!session.stageVisual || !!session.interactableVisual)
        ? { sessionsByTabId: { ...state.sessionsByTabId, [tabId]: { ...session, tool } } }
        : state;
    });
    syncDraftEntry(get().sessionsByTabId[tabId]);
  },
  setCamera: (tabId, camera) => {
    set((state) => {
      const session = state.sessionsByTabId[tabId];
      if (!session) return state;
      const next = { ...session, camera, cameraInitialized: true };
      return {
        sessionsByTabId: { ...state.sessionsByTabId, [tabId]: next },
        rememberedViewsByTarget: {
          ...state.rememberedViewsByTarget,
          [targetKey(session)]: {
            camera,
            cameraInitialized: true,
            snapToPixels: session.snapToPixels,
          },
        },
      };
    });
    syncDraftEntry(get().sessionsByTabId[tabId]);
  },
  initializeCamera: (tabId, camera) => {
    set((state) => {
      const session = state.sessionsByTabId[tabId];
      if (!session || session.cameraInitialized) return state;
      const next = { ...session, camera, cameraInitialized: true };
      return {
        sessionsByTabId: { ...state.sessionsByTabId, [tabId]: next },
        rememberedViewsByTarget: {
          ...state.rememberedViewsByTarget,
          [targetKey(session)]: {
            camera,
            cameraInitialized: true,
            snapToPixels: session.snapToPixels,
          },
        },
      };
    });
    syncDraftEntry(get().sessionsByTabId[tabId]);
  },
  setSnapToPixels: (tabId, snapToPixels) => {
    set((state) => {
      const session = state.sessionsByTabId[tabId];
      if (!session) return state;
      const next = { ...session, snapToPixels };
      return {
        sessionsByTabId: { ...state.sessionsByTabId, [tabId]: next },
        rememberedViewsByTarget: {
          ...state.rememberedViewsByTarget,
          [targetKey(session)]: {
            camera: session.camera,
            cameraInitialized: session.cameraInitialized,
            snapToPixels,
          },
        },
      };
    });
    syncDraftEntry(get().sessionsByTabId[tabId]);
  },
  add: (tabId, hotspot) => {
    if (pendingStageFocusCommits.has(tabId)) return;
    set((state) => {
      const session = state.sessionsByTabId[tabId];
      if (!session) return state;
      if (session.interactableVisual) {
        const project = useProjectStore.getState().admittedProject;
        const boxes = session.interactableVisual.baseline.regions.filter(
          (region) => region.shape.kind === 'box',
        );
        if (
          !project ||
          !hotspot.stageRegion ||
          boxes.length + session.history.present.length >= 128 ||
          boxes.some((region) => region.id === hotspot.id) ||
          session.history.present.some((item) => item.id === hotspot.id)
        )
          return state;
        const item = updateInteractableFocusGeometry(hotspot, hotspot.stageRegion);
        return {
          sessionsByTabId: {
            ...state.sessionsByTabId,
            [tabId]: {
              ...session,
              selectedHotspotId: item.id,
              history: addHotspotGeometry(session.history, item),
              interactableVisual: {
                ...session.interactableVisual,
                maskSources: captureStageVisualMasks(
                  project,
                  [item.stageRegion!],
                  session.interactableVisual.maskSources,
                ),
              },
            },
          },
        };
      }
      if (
        session.stageVisual &&
        (!hotspot.stageRegion ||
          session.history.present.length >= 128 ||
          session.history.present.some((item) => item.id === hotspot.id) ||
          (session.stageVisual.baseline.storage === 'single' && session.history.present.length))
      )
        return state;
      if (!session.stageVisual && hotspot.stageRegion) return state;
      const project = useProjectStore.getState().admittedProject;
      if (session.stageVisual && !project) return state;
      const item = session.stageVisual
        ? stageFocusItem(hotspot.stageRegion!, session.stageVisual.baseline.bounds)
        : hotspot;
      const stageVisual =
        session.stageVisual && project
          ? {
              ...session.stageVisual,
              maskSources: captureStageVisualMasks(
                project,
                [item.stageRegion!],
                session.stageVisual.maskSources,
              ),
            }
          : undefined;
      const next = {
        ...session,
        history: addHotspotGeometry(session.history, item),
        selectedHotspotId: item.id,
        ...(stageVisual ? { stageVisual } : {}),
      };
      return { sessionsByTabId: { ...state.sessionsByTabId, [tabId]: next } };
    });
    captureStagePhysicalSources(get().sessionsByTabId[tabId]);
    syncDraftEntry(get().sessionsByTabId[tabId]);
  },
  setBounds: (tabId, hotspotId, bounds) => {
    const item = get().sessionsByTabId[tabId]?.history.present.find(
      (candidate) => candidate.id === hotspotId,
    );
    if (item?.stageRegion) {
      get().setStageRegion(tabId, stageFocusRect(item.stageRegion, bounds));
      return;
    }
  },
  setMotionKeyframe: (tabId, hotspotId, motionId, timeMs, bounds, active, interpolation) => {
    set((state) => {
      const session = state.sessionsByTabId[tabId];
      if (!session || session.stageVisual) return state;
      let history = setHotspotMotionKeyframe(
        session.history,
        hotspotId,
        motionId,
        timeMs,
        bounds,
        active,
        interpolation,
      );
      if (session.interactableVisual && history !== session.history) {
        history = {
          ...history,
          present: history.present.map((item) =>
            item.id === hotspotId && item.interactableRegion && item.shape
              ? interactableFocusItem({ ...item.interactableRegion, shape: item.shape })
              : item,
          ),
        };
      }
      if (history === session.history) return state;
      return {
        sessionsByTabId: {
          ...state.sessionsByTabId,
          [tabId]: { ...session, history },
        },
      };
    });
    syncDraftEntry(get().sessionsByTabId[tabId]);
  },
  delete: (tabId, hotspotId) => {
    if (pendingStageFocusCommits.has(tabId)) return;
    set((state) => {
      const session = state.sessionsByTabId[tabId];
      if (!session) return state;
      const history = deleteHotspotGeometry(session.history, hotspotId);
      const next = {
        ...session,
        history,
        selectedHotspotId:
          session.selectedHotspotId === hotspotId ? null : session.selectedHotspotId,
      };
      return { sessionsByTabId: { ...state.sessionsByTabId, [tabId]: next } };
    });
    syncDraftEntry(get().sessionsByTabId[tabId]);
  },
  undo: (tabId) => {
    if (pendingStageFocusCommits.has(tabId)) return;
    set((state) => {
      const session = state.sessionsByTabId[tabId];
      if (!session) return state;
      const history = undoHotspotGeometry(session.history);
      const selectedHotspotId = history.present.some(
        (item) => item.id === session.selectedHotspotId,
      )
        ? session.selectedHotspotId
        : null;
      return {
        sessionsByTabId: {
          ...state.sessionsByTabId,
          [tabId]: { ...session, history, selectedHotspotId },
        },
      };
    });
    syncDraftEntry(get().sessionsByTabId[tabId]);
  },
  redo: (tabId) => {
    if (pendingStageFocusCommits.has(tabId)) return;
    set((state) => {
      const session = state.sessionsByTabId[tabId];
      if (!session) return state;
      return {
        sessionsByTabId: {
          ...state.sessionsByTabId,
          [tabId]: { ...session, history: redoHotspotGeometry(session.history) },
        },
      };
    });
    syncDraftEntry(get().sessionsByTabId[tabId]);
  },
  commit: async (tabId) => {
    if (pendingStageFocusCommits.has(tabId)) return false;
    const session = get().sessionsByTabId[tabId];
    if (!session) return true;
    if (!hotspotGeometryChanged(session.initialItems, session.history.present)) {
      closeSession(tabId, session);
      return true;
    }
    if (session.stageVisual || session.interactableVisual) {
      pendingStageFocusCommits.add(tabId);
      try {
        await verifyStagePhysicalSources(session);
        const result = session.interactableVisual
          ? await commitInteractableVisualFocus(
              session.interactableVisual.baseline,
              session.history.present.map((item) => item.interactableRegion!),
              session.interactableVisual.maskSources,
              editorI18n.t('workspace:hotspots.focus.interactableCommandLabel'),
            )
          : await commitStageVisualFocus(
              session.stageVisual!.baseline,
              session.history.present.map((item) => item.stageRegion!),
              session.stageVisual!.maskSources,
              editorI18n.t('workspace:hotspots.focus.draftLabel'),
            );
        if (!result.ok) {
          useWorkspaceStore
            .getState()
            .setStatusMessage(
              result.diagnostics[0]?.message ??
                editorI18n.t('workspace:hotspots.focus.staleSourceStatus'),
            );
          return false;
        }
        const current = get().sessionsByTabId[tabId];
        if (current?.history === session.history) closeSession(tabId, current);
        return true;
      } catch {
        useWorkspaceStore
          .getState()
          .setStatusMessage(editorI18n.t('workspace:hotspots.focus.staleSourceStatus'));
        return false;
      } finally {
        pendingStageFocusCommits.delete(tabId);
      }
    }
    return false;
  },
  discard: (tabId) => {
    if (pendingStageFocusCommits.has(tabId)) return false;
    closeSession(tabId, get().sessionsByTabId[tabId]);
    return true;
  },
  reset: () => {
    const tabIds = Object.keys(get().sessionsByTabId);
    set({ sessionsByTabId: {}, rememberedViewsByTarget: {} });
    const drafts = useDraftDirtyStore.getState();
    for (const tabId of tabIds) drafts.clearDraftDirty(draftKey(tabId));
  },
}));

useProjectStore.subscribe((state, previousState) => {
  if (state.projectInstanceId !== previousState.projectInstanceId)
    useHotspotFocusStore.getState().reset();
});

useWorkbenchStore.subscribe((state, previousState) => {
  const focus = useHotspotFocusStore.getState();
  for (const tabId of Object.keys(focus.sessionsByTabId)) {
    if (!previousState.tabsById[tabId] || state.tabsById[tabId]) continue;
    const dirty = useDraftDirtyStore.getState().entriesByKey[draftKey(tabId)]?.dirty === true;
    if (!dirty) focus.discard(tabId);
  }
});
