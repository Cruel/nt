import {
  focusedRecordPreviewDocumentSchema,
  stageTransformDeltaSchema,
  type AppliedPreviewDocumentResult,
  type FocusedRecordPreviewDocument,
  type StageTransformDelta,
} from '../../shared/focused-preview-contracts';
import type { StageNodeWire } from '../../shared/project-schema/compiled-project';
import { effectiveViewportShortcutBindings } from '../../shared/preview-protocol';
import type {
  StageViewportEditConfig,
  StageViewportEvent,
  StageViewportDragEvent,
  StageViewportShortcutBindings,
  ViewportTransform,
  ViewportBounds,
} from '../../shared/preview-protocol';
import { sha256PrefixedUtf8 } from '../../shared/web-crypto';
import type { EnginePreviewController } from '@/hooks/use-engine-preview';

export const BUILTIN_VIEWPORT_STAGE = 'viewport-demo';
export type BuiltinViewportTool = 'select' | 'move' | 'rotate' | 'scale' | 'pivot';
export type BuiltinViewportSpace = 'canvas-2d' | 'world-3d';
export type BuiltinViewportOrientation = 'local' | 'world';
export type BuiltinViewportProjection = 'perspective-3d' | 'orthographic-3d';

function initialNodes(
  projection: BuiltinViewportProjection,
  space: BuiltinViewportSpace,
): StageNodeWire[] {
  if (space === 'canvas-2d') {
    return [
      { id: 'camera', camera: { projection: 'canvas-2d', referenceSize: [1920, 1080] } },
      {
        id: 'box',
        transform: { position: [960, 540, 0] },
        bounds: { x: -360, y: -240, width: 720, height: 480 },
        visualColor: '#707c8d',
      },
      {
        id: 'other',
        transform: { position: [360, 300, 0], rotationDeg: [0, 0, -18] },
        bounds: { x: -140, y: -90, width: 280, height: 180 },
        visualColor: '#556475',
      },
    ];
  }
  return [
    {
      id: 'camera',
      camera:
        projection === 'perspective-3d'
          ? { projection, fovDeg: 60, near: 0.1, far: 100 }
          : { projection, verticalSize: 6, near: 0.1, far: 100 },
    },
    {
      id: 'box',
      transform: { position: [0, 0, -5] },
      mesh: { primitive: 'box', size: [1.6, 1.6, 1.6] },
    },
    {
      id: 'small-box',
      transform: { position: [-2, -0.35, -5], rotationDeg: [0, 30, 0] },
      composition: { kind: 'composition', id: 'readonly-box' },
    },
    {
      id: 'occluder',
      transform: { position: [0.75, -0.5, -3.7] },
      mesh: { primitive: 'plane', size: [0.65, 1.6, 1] },
    },
    {
      id: 'dark-box',
      transform: { position: [2, 0, -5] },
      mesh: { primitive: 'box', size: [1.2, 1.6, 1], transparent: true },
      motion: [{ id: 'dark-opacity', track: { kind: 'record', id: 'dark-opacity' } }],
    },
  ];
}

async function makeDocument(
  identity: string,
  localRevision: number,
  nodes: StageNodeWire[],
  space: BuiltinViewportSpace,
): Promise<FocusedRecordPreviewDocument> {
  const resolution = { width: 1920, height: 1080 };
  const data = {
    schema: 'noveltea.stage-preview',
    environment: {
      profile: {
        name: 'project',
        nativeResolution: resolution,
        scalePolicy: { ui: 'inherit', text: 'inherit' },
      },
      project: {
        referenceResolution: resolution,
        worldRasterPolicy: 'capped',
        barColor: '#20242b',
        accessibility: {
          uiScale: { enabled: true, minimum: 1, maximum: 2 },
          textScale: { enabled: true, minimum: 1, maximum: 2 },
        },
      },
    },
    stages: [
      {
        id: BUILTIN_VIEWPORT_STAGE,
        space,
        outputs: [
          {
            camera: { compositionInstances: [], terminal: ['camera'] },
            target: { kind: 'viewport' },
          },
        ],
        nodes,
      },
    ],
    mounts: [{ slotId: BUILTIN_VIEWPORT_STAGE, stageId: BUILTIN_VIEWPORT_STAGE }],
    compositions:
      space === 'canvas-2d'
        ? []
        : [
            {
              id: 'readonly-box',
              nodes: [{ id: 'box', mesh: { primitive: 'box', size: [0.9, 0.9, 0.9] } }],
            },
          ],
    animations: [],
    layouts: [],
    shaderMaterials: { schema: 'noveltea.shader-materials', shaders: {}, materials: {} },
    motionTracks:
      space === 'canvas-2d'
        ? []
        : [
            {
              id: 'dark-opacity',
              durationMs: 0,
              root: {
                type: 'keyframes',
                durationMs: 0,
                target: 'self',
                property: 'opacity',
                frames: [{ timeMs: 0, value: 0.2 }],
              },
            },
          ],
    sampleTimeMs: 0,
  };
  return focusedRecordPreviewDocumentSchema.parse({
    kind: 'stage-preview',
    recordId: BUILTIN_VIEWPORT_STAGE,
    projectInstanceId: identity,
    projectRevision: localRevision,
    revision: await sha256PrefixedUtf8(JSON.stringify({ identity, localRevision, data })),
    inputRevision: await sha256PrefixedUtf8(identity),
    resourceRevision: await sha256PrefixedUtf8('[]'),
    resources: [],
    data,
  });
}

type Transport = Pick<
  EnginePreviewController,
  | 'applyFocusedEditorDocument'
  | 'applyStageTransformDelta'
  | 'setStageViewportEdit'
  | 'clearStageViewportOverlays'
  | 'finishStageViewportDrag'
  | 'resetStageWorkspaceCamera'
  | 'setPreviewMode'
  | 'setPreviewActivity'
>;

export interface BuiltinViewportState {
  ready: boolean;
  error: string | null;
  tool: BuiltinViewportTool;
  orientation: BuiltinViewportOrientation;
  projection: BuiltinViewportProjection;
  selection: string[][];
  revision: string | null;
}

type ReleasedGesture =
  | {
      id: string;
      transforms: { nodePath: string[]; transform: ViewportTransform }[];
      bounds?: never;
    }
  | { id: string; bounds: { nodePath: string[]; bounds: ViewportBounds }; transforms?: never };

/** The native overlay owns gesture math and speculative presentation. This
 * destination serializes only released intents and never opens a Project. */
export class BuiltinViewportScene {
  readonly routeId = `builtin-viewport:${crypto.randomUUID()}`;
  readonly identity = `builtin:viewport-demo:${crypto.randomUUID()}`;
  private configurationId = crypto.randomUUID();
  private sequence = 0;
  private localRevision = 0;
  private epoch = 0;
  private disposed = false;
  private visible = true;
  private pumping = false;
  private configuring = false;
  private needsConfiguration = false;
  private active: { id: string; paths: string[][] } | null = null;
  private queue: ReleasedGesture[] = [];
  private nodes: StageNodeWire[];
  private viewportShortcuts: StageViewportShortcutBindings;
  private state: BuiltinViewportState = {
    ready: false,
    error: null,
    tool: 'select',
    orientation: 'world',
    projection: 'perspective-3d',
    selection: [['box']],
    revision: null,
  };

  constructor(
    private readonly transport: Transport,
    private readonly changed: (state: BuiltinViewportState) => void,
    private readonly space: BuiltinViewportSpace = 'world-3d',
    viewportShortcuts: StageViewportShortcutBindings = effectiveViewportShortcutBindings(
      {},
      'linux',
    ),
  ) {
    this.nodes = initialNodes('perspective-3d', space);
    this.viewportShortcuts = viewportShortcuts;
  }

  setViewportShortcuts(viewportShortcuts: StageViewportShortcutBindings) {
    if (this.disposed) return;
    this.viewportShortcuts = viewportShortcuts;
    if (!this.state.ready) return;
    this.needsConfiguration = true;
    void this.flush();
  }

  snapshot(): BuiltinViewportState {
    return this.state;
  }

  private publish(update: Partial<BuiltinViewportState>) {
    if (this.disposed) return;
    this.state = { ...this.state, ...update };
    this.changed(this.state);
  }

  private current(epoch: number) {
    return !this.disposed && this.epoch === epoch;
  }

  private verify(result: AppliedPreviewDocumentResult, revision: string) {
    if (
      result.disposition === 'superseded' ||
      result.projectInstanceId !== this.identity ||
      result.kind !== 'stage-preview' ||
      result.recordId !== BUILTIN_VIEWPORT_STAGE ||
      result.revision !== revision
    )
      throw new Error('Built-in viewport acknowledgment did not match the local document.');
  }

  private configuration(): StageViewportEditConfig {
    const selection = this.state.selection;
    const primary = selection.at(-1) ?? [];
    return {
      configurationId: this.configurationId,
      routeId: this.routeId,
      projectInstanceId: this.identity,
      recordId: BUILTIN_VIEWPORT_STAGE,
      revision: this.state.revision!,
      nodePath: this.writablePath(primary) ? primary : [],
      selectionPath: primary,
      selectionPaths: selection,
      space: this.space,
      tool: this.state.tool === 'pivot' && this.space === 'canvas-2d' ? 'select' : this.state.tool,
      pivotEdit: this.state.tool === 'pivot' && this.space === 'canvas-2d',
      orientation: this.state.orientation,
      showGrid: true,
      viewportShortcuts: this.viewportShortcuts,
    };
  }

  private async setConfiguration(epoch: number) {
    if (!this.current(epoch)) return;
    await this.transport.setStageViewportEdit(this.configuration());
  }

  async reset(projection: BuiltinViewportProjection = 'perspective-3d') {
    if (this.disposed) return;
    const epoch = ++this.epoch;
    const oldConfiguration = this.configurationId;
    this.configurationId = crypto.randomUUID();
    this.active = null;
    this.queue = [];
    this.needsConfiguration = false;
    this.pumping = false;
    this.configuring = false;
    this.nodes = initialNodes(projection, this.space);
    this.publish({
      ready: false,
      error: null,
      revision: null,
      selection: [['box']],
      projection,
      tool: 'select',
      orientation: 'world',
    });
    try {
      // Leave the host active while the unpublished native candidate is finalized.
      await this.transport.setPreviewActivity(true, false);
      if (!this.current(epoch)) return;
      await this.transport.clearStageViewportOverlays(oldConfiguration);
      if (!this.current(epoch)) return;
      await this.transport.setStageViewportEdit(null);
      if (!this.current(epoch)) return;
      await this.transport.setPreviewMode('stage');
      if (!this.current(epoch)) return;
      const document = await makeDocument(
        this.identity,
        ++this.localRevision,
        this.nodes,
        this.space,
      );
      if (!this.current(epoch)) return;
      const result = await this.transport.applyFocusedEditorDocument(document, ++this.sequence);
      if (!this.current(epoch)) return;
      this.verify(result, document.revision);
      this.publish({ revision: document.revision });
      await this.setConfiguration(epoch);
      if (!this.current(epoch)) return;
      await this.transport.resetStageWorkspaceCamera();
      if (!this.current(epoch)) return;
      // Visibility may change while an activation acknowledgment is in
      // flight. Reconcile the latest intent before publishing readiness.
      let activated: boolean;
      do {
        activated = this.visible;
        await this.transport.setPreviewActivity(activated, activated);
        if (!this.current(epoch)) return;
      } while (activated !== this.visible);
      this.publish({ ready: true });
      void this.flush();
    } catch (error) {
      if (this.current(epoch)) this.fail(error);
    }
  }

  async setVisible(visible: boolean) {
    this.visible = visible;
    if (this.disposed || !this.state.ready) return;
    const epoch = this.epoch;
    try {
      await this.transport.setPreviewActivity(visible, visible);
    } catch (error) {
      if (this.current(epoch)) this.fail(error);
    }
  }

  setTool(tool: BuiltinViewportTool) {
    if (this.disposed || this.active || this.state.tool === tool) return;
    this.publish({ tool });
    this.needsConfiguration = true;
    void this.flush();
  }

  toggleOrientation() {
    if (this.disposed || this.active) return;
    this.publish({ orientation: this.state.orientation === 'world' ? 'local' : 'world' });
    this.needsConfiguration = true;
    void this.flush();
  }

  private writablePath(path: string[]) {
    return path.length === 1 && this.nodes.some((node) => node.id === path[0]);
  }

  private validPaths(paths: string[][], writable = false) {
    return (
      paths.every(
        (path) =>
          this.writablePath(path) ||
          (!writable &&
            JSON.stringify(path) === JSON.stringify(['small-box', 'composition:', 'box'])),
      ) && new Set(paths.map((path) => JSON.stringify(path))).size === paths.length
    );
  }

  handle(event: StageViewportEvent): boolean {
    if (
      this.disposed ||
      !this.state.ready ||
      event.configurationId !== this.configurationId ||
      event.routeId !== this.routeId
    )
      return false;
    if (event.type === 'stage-viewport-selection') {
      if (!this.visible) return false;
      const paths =
        event.selectionPaths ?? (event.selectionPath.length ? [event.selectionPath] : []);
      if (!this.active && this.validPaths(paths)) this.publish({ selection: paths });
      return true;
    }
    if (event.type === 'stage-viewport-shortcut') {
      if (event.tool === 'toggleCameraPreview') return true;
      if (!this.visible) return false;
      if (event.tool === 'orientation') this.toggleOrientation();
      else if (event.tool !== 'pivot' || this.space === 'canvas-2d') this.setTool(event.tool);
      return true;
    }
    if (event.type !== 'stage-viewport-drag') return false;
    if (event.phase === 'begin') {
      const paths = event.nodePaths ?? [event.nodePath ?? []];
      if (
        !this.visible ||
        this.active ||
        !paths.length ||
        !this.validPaths(paths, true) ||
        event.intentKind === 'attachment' ||
        (event.intentKind === 'bounds' &&
          (this.space !== 'canvas-2d' ||
            paths.length !== 1 ||
            !this.nodes.find((node) => node.id === paths[0]?.[0])?.bounds))
      ) {
        void this.transport
          .finishStageViewportDrag(this.configurationId, event.dragId)
          .catch(() => {});
        return false;
      }
      this.active = { id: event.dragId, paths };
      this.publish({ selection: paths });
      return true;
    }
    if (this.active?.id !== event.dragId) return false;
    if (event.phase === 'cancel') {
      this.active = null;
      void this.flush();
      return true;
    }
    if (event.phase === 'update') return true;
    const active = this.active;
    this.active = null;
    if (
      event.intent?.kind === 'bounds' &&
      this.space === 'canvas-2d' &&
      active.paths.length === 1
    ) {
      this.queue.push({
        id: event.dragId,
        bounds: { nodePath: active.paths[0]!, bounds: event.intent.bounds },
      });
      void this.flush();
      return true;
    }
    const transforms = this.releaseTransforms(event, active.paths);
    if (!transforms) {
      this.fail(new Error('Invalid built-in viewport transform intent.'));
      return false;
    }
    this.queue.push({ id: event.dragId, transforms });
    void this.flush();
    return true;
  }

  private releaseTransforms(
    event: Extract<StageViewportDragEvent, { phase: 'update' | 'release' }>,
    paths: string[][],
  ) {
    if (event.intent?.kind === 'bounds' || event.intent?.kind === 'attachment') return null;
    const transforms =
      event.intent?.kind === 'group'
        ? event.intent.transforms
        : paths.length === 1
          ? [{ nodePath: paths[0]!, transform: event.transform ?? { position: event.position! } }]
          : [];
    return transforms.length === paths.length &&
      this.validPaths(
        transforms.map((t) => t.nodePath),
        true,
      ) &&
      transforms.every((t) => paths.some((path) => path[0] === t.nodePath[0]))
      ? transforms
      : null;
  }

  private async flush() {
    if (this.disposed || !this.state.ready || this.pumping || this.configuring) return;
    const epoch = this.epoch;
    if (!this.queue.length) {
      if (!this.needsConfiguration || this.active) return;
      this.configuring = true;
      this.needsConfiguration = false;
      try {
        await this.setConfiguration(epoch);
      } catch (error) {
        if (this.current(epoch)) this.fail(error);
      } finally {
        if (this.current(epoch)) {
          this.configuring = false;
          void this.flush();
        }
      }
      return;
    }
    this.pumping = true;
    try {
      while (this.queue.length && this.current(epoch)) {
        const gesture = this.queue[0]!;
        const baseRevision = this.state.revision!;
        if (gesture.bounds) {
          const { nodePath, bounds } = gesture.bounds;
          const nextNodes = this.nodes.map((node) =>
            node.id === nodePath[0] ? { ...node, bounds } : node,
          );
          const document = await makeDocument(
            this.identity,
            ++this.localRevision,
            nextNodes,
            this.space,
          );
          if (!this.current(epoch)) return;
          const result = await this.transport.applyFocusedEditorDocument(
            document,
            ++this.sequence,
            [gesture.id],
          );
          if (!this.current(epoch)) return;
          this.verify(result, document.revision);
          this.nodes = nextNodes;
          this.queue.shift();
          this.publish({ revision: document.revision });
          continue;
        }
        const transforms = gesture.transforms.map(({ nodePath, transform }) => ({
          nodeAddress: { compositionInstances: [] as [], terminal: nodePath },
          transform: {
            ...this.nodes.find((node) => node.id === nodePath[0])!.transform,
            ...transform,
          },
        }));
        const nextRevision = await sha256PrefixedUtf8(
          JSON.stringify({
            baseRevision,
            localRevision: ++this.localRevision,
            transforms,
          }),
        );
        if (!this.current(epoch)) return;
        const delta: StageTransformDelta = stageTransformDeltaSchema.parse({
          projectInstanceId: this.identity,
          recordId: BUILTIN_VIEWPORT_STAGE,
          baseRevision,
          nextRevision,
          transforms,
          retiredOverlayIds: [gesture.id],
        });
        const result = await this.transport.applyStageTransformDelta(delta, ++this.sequence);
        if (!this.current(epoch)) return;
        this.verify(result, nextRevision);
        this.nodes = this.nodes.map((node) => {
          const entry = delta.transforms.find((t) => t.nodeAddress.terminal[0] === node.id);
          return entry ? { ...node, transform: entry.transform } : node;
        });
        this.queue.shift();
        this.publish({ revision: nextRevision });
      }
    } catch (error) {
      if (this.current(epoch)) this.fail(error);
    } finally {
      if (this.current(epoch)) {
        this.pumping = false;
        void this.flush();
      }
    }
  }

  private fail(error: unknown) {
    this.epoch++;
    this.active = null;
    this.queue = [];
    this.publish({ ready: false, error: error instanceof Error ? error.message : String(error) });
    void this.transport.clearStageViewportOverlays(this.configurationId).catch(() => {});
    void this.transport.setStageViewportEdit(null).catch(() => {});
    void this.transport.setPreviewActivity(false, false).catch(() => {});
  }

  dispose() {
    this.disposed = true;
    this.epoch++;
    this.active = null;
    this.queue = [];
  }
}
