import { useNativeProjectDiagnostics } from '@/project/native-project-diagnostics';
import { projectEdits } from '@/commands/project-editing';
import { useBufferedRecordData } from '@/commands/buffered-record-data';
import { resolveEditorPreviewSplitOrientation } from '@/components/editor-preview-layout';
import { EditorPreviewSplit } from '@/components/editor-preview-split';
import { LuaExplicitFallbackEditor } from '@/components/lua-explicit-fallback-editor';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import type { MaterialApplication } from '../../../shared/project-schema/authoring-material-applications';
import { SourceEditor } from '@/components/source/SourceEditor';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { useProjectSourceStore } from '@/project/project-source-store';
import { useProjectStore } from '@/project/project-store';
import { MUTATION_SURFACE_ATTRIBUTIONS, recordSaveUnitId } from '@/project/save-unit-registry';
import { usePreferencesStore } from '@/stores/preferences-store';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import { recordTabPreviewVisible } from '@/workbench/preview-visibility-command';
import {
  captureScrollViewState,
  captureSourceEditorViewStates,
  isScrollViewState,
  parseSourceEditorViewStates,
  restoreScrollViewState,
  restoreSourceEditorViewStates,
  useSourceEditorViewStateRefs,
  useWorkbenchEditorTabState,
  useWorkbenchTabStateStore,
  type ScrollViewState,
  type SourceEditorViewStates,
  type WorkbenchTabStatePayload,
} from '@/workbench/workbench-tab-state';
import { useEffect, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { z } from 'zod';
import { parseAssetData } from '../../../shared/project-schema/authoring-assets';
import {
  defaultLayoutData,
  getSystemLayoutSetting,
  hudValueMatchesShape,
  isSystemLayoutCompatible,
  layoutContractDataSchema,
  layoutKindValues,
  layoutPersistableValueSchema,
  layoutPreviewBackgroundValues,
  layoutScaleInheritanceValues,
  layoutSourceModeValues,
  layoutTargetUsesWorldOverlay,
  layoutTargetValues,
  MAX_FEED_CONTRACT_PORTS,
  MAX_HUD_SHAPE_DEPTH,
  MAX_HUD_SNAPSHOT_BYTES,
  parseLayoutData,
  persistableValueLogicalBytes,
  resolveLayoutScalePolicy,
  type LayoutAssetRef,
  type LayoutContractData,
  type LayoutData,
  type LayoutPersistableValue,
  type LayoutSourceData,
} from '../../../shared/project-schema/authoring-layouts';
import { isValidLayoutContractId } from '../../../shared/project-schema/authoring-common';
import { type AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { projectSettingsFromProject } from '../../../shared/project-schema/authoring-project-settings';
import { isAuthoringProjectView } from '../../../shared/project-schema/authoring-project-view';
import { parseScriptModuleData } from '../../../shared/project-schema/authoring-script-modules';

function assetRef(assetId: string): LayoutAssetRef {
  return { $ref: { collection: 'assets', id: assetId } };
}

const LAYOUT_FIELDS = [
  'layoutKind',
  'target',
  'scalePolicy',
  'preview',
  'script',
  'mount',
  'dependencies',
  'contract',
  'sampleState',
] as const;

function refIds<T extends { $ref: { id: string } }>(refs: T[]): string[] {
  return refs.map((ref) => ref.$ref.id);
}

function toggleRef<T extends { $ref: { id: string } }>(refs: T[], ref: T): T[] {
  const id = ref.$ref.id;
  return refs.some((item) => item.$ref.id === id)
    ? refs.filter((item) => item.$ref.id !== id)
    : [...refs, ref];
}

const jsonValueSchema = z.json();
type JsonValue = z.infer<typeof jsonValueSchema>;

function parseLayoutContract(
  text: string,
): { ok: true; value: LayoutContractData } | { ok: false; message: string } {
  try {
    const parsed = layoutContractDataSchema.safeParse(JSON.parse(text));
    if (parsed.success) return { ok: true, value: parsed.data };
    const issue = parsed.error.issues[0];
    const path = issue?.path.map(String).join('.');
    return {
      ok: false,
      message: issue
        ? path
          ? `${path}: ${issue.message}`
          : issue.message
        : 'Invalid Layout contract.',
    };
  } catch (error) {
    return {
      ok: false,
      message: error instanceof Error ? error.message : 'Invalid Layout contract JSON.',
    };
  }
}

function validateHudSampleState(
  sampleState: Record<string, JsonValue>,
  contract: LayoutContractData,
): string | null {
  if (sampleState.hud === undefined) return null;
  const hudSample = sampleState.hud;
  if (!contract.hud) return 'hud: sampleState.hud requires a declared contract.hud.';
  if (typeof hudSample !== 'object' || hudSample === null || Array.isArray(hudSample))
    return 'hud: sampleState.hud must be a JSON object.';
  const merged: Record<string, LayoutPersistableValue> = {};
  for (const [fieldId, shape] of Object.entries(contract.hud.fields)) {
    if (shape.defaultValue !== undefined) merged[fieldId] = shape.defaultValue;
  }
  for (const [name, value] of Object.entries(hudSample)) {
    const shape = contract.hud.fields[name];
    if (!shape) return `hud.${name}: sampleState.hud contains undeclared field '${name}'.`;
    const parsedValue = layoutPersistableValueSchema.safeParse(value);
    if (!parsedValue.success || !hudValueMatchesShape(shape, parsedValue.data))
      return `hud.${name}: value does not match its declared HUD field shape or depth limit of ${MAX_HUD_SHAPE_DEPTH}.`;
    merged[name] = parsedValue.data;
  }
  if (persistableValueLogicalBytes(merged) > MAX_HUD_SNAPSHOT_BYTES)
    return 'hud: resolved HUD preview snapshot exceeds the 64 KiB logical byte limit.';
  return null;
}

function parseSampleState(
  text: string,
): { ok: true; value: Record<string, JsonValue> } | { ok: false; message: string } {
  try {
    const parsed = jsonValueSchema.safeParse(JSON.parse(text));
    if (
      parsed.success &&
      typeof parsed.data === 'object' &&
      parsed.data !== null &&
      !Array.isArray(parsed.data)
    )
      return { ok: true, value: parsed.data };
    return { ok: false, message: 'Sample state must be a JSON object.' };
  } catch (error) {
    return {
      ok: false,
      message: error instanceof Error ? error.message : 'Invalid sample state JSON.',
    };
  }
}

const LAYOUT_EDITOR_TAB_STATE_SCHEMA = 'noveltea.editor.tab-state.layout';

interface LayoutEditorTabStatePayload {
  leftScroll?: ScrollViewState;
  sourceViewStates?: SourceEditorViewStates;
  sampleStateDraft?: string;
  message?: string | null;
  previewCollapsed: boolean;
}

type LayoutEditorTabState = WorkbenchTabStatePayload & {
  schema: typeof LAYOUT_EDITOR_TAB_STATE_SCHEMA;
  payload: LayoutEditorTabStatePayload;
};

function parseLayoutEditorTabState(
  value: WorkbenchTabStatePayload,
): LayoutEditorTabStatePayload | null {
  if (
    value.schema !== LAYOUT_EDITOR_TAB_STATE_SCHEMA ||
    typeof value.payload !== 'object' ||
    value.payload === null ||
    Array.isArray(value.payload) ||
    typeof (value.payload as Record<string, unknown>).previewCollapsed !== 'boolean'
  )
    return null;
  const payload = value.payload as Record<string, unknown>;
  return {
    leftScroll: isScrollViewState(payload.leftScroll) ? payload.leftScroll : undefined,
    sourceViewStates: parseSourceEditorViewStates(payload.sourceViewStates),
    sampleStateDraft:
      typeof payload.sampleStateDraft === 'string' ? payload.sampleStateDraft : undefined,
    message:
      typeof payload.message === 'string' || payload.message === null ? payload.message : undefined,
    previewCollapsed: payload.previewCollapsed as boolean,
  };
}

function layoutUpdateCommand(layoutId: string, next: LayoutData, label: string) {
  return {
    type: 'layout.replaceData',
    label,
    payload: { layoutId, data: next },
    originSaveUnitId: recordSaveUnitId('layouts', layoutId),
    persistencePolicy: 'manual-save' as const,
  };
}

function updateLayout(layoutId: string, before: LayoutData, next: LayoutData, label: string) {
  const action = projectEdits.rebasedProjectRecordData({
    collection: 'layouts',
    id: layoutId,
    before,
    after: next,
    makeCommand: (data) => layoutUpdateCommand(layoutId, data as LayoutData, label),
  });
  return action
    ? projectEdits.execute(action)
    : Promise.resolve({ ok: true, projectChanged: false, diagnostics: [] });
}

function selectableAssets(
  project: AuthoringProject,
  predicate: (kind: string | null, extension: string | null) => boolean,
) {
  return Object.entries(project.assets)
    .map(([id, record]) => {
      const data = parseAssetData(record.data);
      return {
        id,
        label: record.label,
        kind: data?.kind ?? null,
        extension: data?.extension?.toLowerCase() ?? null,
      };
    })
    .filter((asset) => predicate(asset.kind, asset.extension));
}

function DependencySelector({
  title,
  options,
  selectedIds,
  onToggle,
}: {
  title: string;
  options: Array<{ id: string; label: string; detail?: string | null }>;
  selectedIds: string[];
  onToggle: (id: string) => void;
}) {
  return (
    <div className="space-y-2 rounded border p-3">
      <div className="flex items-center justify-between gap-2">
        <h3 className="text-sm font-medium">{title}</h3>
        <Badge variant="outline">{selectedIds.length}</Badge>
      </div>
      {options.length === 0 ? (
        <p className="text-xs text-muted-foreground">No matching records yet.</p>
      ) : null}
      <div className="flex max-h-32 flex-wrap gap-2 overflow-auto">
        {options.map((option) => {
          const selected = selectedIds.includes(option.id);
          return (
            <Button
              key={option.id}
              size="sm"
              variant={selected ? 'default' : 'outline'}
              onClick={() => onToggle(option.id)}
            >
              {option.label} <span className="font-mono text-[10px] opacity-70">({option.id})</span>
            </Button>
          );
        })}
      </div>
    </div>
  );
}

function uint8ToBase64(bytes: Uint8Array): string {
  const chunkSize = 0x8000;
  let binary = '';
  for (let offset = 0; offset < bytes.length; offset += chunkSize) {
    binary += String.fromCharCode(...bytes.subarray(offset, offset + chunkSize));
  }
  return btoa(binary);
}

async function loadPreviewFeedRgba(
  projectSessionId: string,
  assetId: string,
): Promise<{ width: number; height: number; rgbaBase64: string } | null> {
  const result = await window.noveltea?.resolveProjectOriginalAssetUrl?.(projectSessionId, assetId);
  if (!result || !result.ok) return null;
  const response = await fetch(result.url);
  if (!response.ok) return null;
  const bitmap = await createImageBitmap(await response.blob());
  try {
    const scale = Math.min(1, 2048 / Math.max(1, bitmap.width, bitmap.height));
    const width = Math.max(1, Math.round(bitmap.width * scale));
    const height = Math.max(1, Math.round(bitmap.height * scale));
    const canvas = document.createElement('canvas');
    canvas.width = width;
    canvas.height = height;
    const ctx = canvas.getContext('2d');
    if (!ctx) return null;
    ctx.drawImage(bitmap, 0, 0, width, height);
    const data = ctx.getImageData(0, 0, width, height).data;
    return {
      width,
      height,
      rgbaBase64: uint8ToBase64(new Uint8Array(data.buffer, data.byteOffset, data.byteLength)),
    };
  } finally {
    bitmap.close();
  }
}

export function LayoutEditor({ tab }: WorkbenchEditorProps) {
  const { t } = useTranslation('workspace');
  const projectDocument = useProjectStore((state) => state.document);
  const projectSessionId = useProjectStore((state) => state.projectSessionId);
  const sourceSessionId = useProjectSourceStore((state) => state.projectSessionId);
  const sourceFiles = useProjectSourceStore((state) => state.files);
  const sourceBuffers = useProjectSourceStore((state) => state.buffersById);
  const setProjectSourceText = useProjectSourceStore((state) => state.setText);
  const executeCommand = projectEdits.execute;
  const editorPreviewLayout = usePreferencesStore((state) => state.editorPreviewLayout);
  const layoutId = tab.resource?.entityId;
  const project = isAuthoringProjectView(projectDocument) ? projectDocument : null;
  const record = layoutId && project ? project.layouts[layoutId] : null;
  const parsedData = useMemo(() => parseLayoutData(record?.data), [record?.data]);
  const fallbackData = useMemo(
    () => defaultLayoutData(record?.label ?? layoutId ?? 'Layout'),
    [layoutId, record?.label],
  );
  const {
    data,
    commit: bufferCommit,
    errors: fieldErrors,
  } = useBufferedRecordData({
    collection: 'layouts',
    id: layoutId ?? '',
    tabId: tab.id,
    data: parsedData ?? fallbackData,
    fields: LAYOUT_FIELDS,
  });
  const resolvedScalePolicy = resolveLayoutScalePolicy(data.target, data.scalePolicy);
  const contractText = useMemo(() => JSON.stringify(data.contract, null, 2), [data.contract]);
  const sampleStateText = useMemo(
    () => JSON.stringify(data.sampleState, null, 2),
    [data.sampleState],
  );
  const [contractDraft, setContractDraft] = useState(contractText);
  const [sampleStateDraft, setSampleStateDraft] = useState(sampleStateText);
  const [newFeedPortId, setNewFeedPortId] = useState('');
  const [feedPreviewAssets, setFeedPreviewAssets] = useState<Record<string, string>>({});
  const [feedDiagnostic, setFeedDiagnostic] = useState<string | null>(null);
  const [previewLease, setPreviewLease] = useState<PreviewHostLease | null>(null);
  const [message, setMessage] = useState<string | null>(null);
  const [previewCollapsed, setPreviewCollapsed] = useState(() => {
    const savedState = useWorkbenchTabStateStore.getState().tabStatesById[tab.id];
    return savedState ? (parseLayoutEditorTabState(savedState)?.previewCollapsed ?? false) : false;
  });
  const leftPaneRef = useRef<HTMLDivElement | null>(null);
  const sourceEditors = useSourceEditorViewStateRefs<'rml' | 'rcss' | 'lua' | 'sampleState'>();
  const pendingRestoreRef = useRef<LayoutEditorTabStatePayload | null>(null);

  useEffect(() => {
    setContractDraft(contractText);
    setSampleStateDraft(sampleStateText);
    setMessage(null);
  }, [contractText, layoutId, sampleStateText]);

  useEffect(() => {
    setFeedPreviewAssets({});
    setFeedDiagnostic(null);
    return () => {
      if (previewLease) {
        void previewLease.send((controller) => controller.clearFocusedLayoutFeedImages());
      }
    };
  }, [layoutId, previewLease]);

  useWorkbenchEditorTabState<LayoutEditorTabState>(
    tab.id,
    useMemo(
      () => ({
        schema: LAYOUT_EDITOR_TAB_STATE_SCHEMA,
        captureTabState: () => ({
          schema: LAYOUT_EDITOR_TAB_STATE_SCHEMA,
          payload: {
            leftScroll: captureScrollViewState(leftPaneRef.current),
            sourceViewStates: captureSourceEditorViewStates(sourceEditors.refs.current),
            sampleStateDraft,
            message,
            previewCollapsed,
          },
        }),
        restoreTabState: (state: LayoutEditorTabState) => {
          const parsed = parseLayoutEditorTabState(state);
          if (!parsed) return;
          pendingRestoreRef.current = parsed;
          if (parsed.sampleStateDraft !== undefined) setSampleStateDraft(parsed.sampleStateDraft);
          if (parsed.message !== undefined) setMessage(parsed.message);
          setPreviewCollapsed(parsed.previewCollapsed);
          window.requestAnimationFrame(() => {
            restoreScrollViewState(leftPaneRef.current, pendingRestoreRef.current?.leftScroll);
            restoreSourceEditorViewStates(
              sourceEditors.refs.current,
              pendingRestoreRef.current?.sourceViewStates,
            );
          });
        },
      }),
      [message, previewCollapsed, sampleStateDraft, sourceEditors.refs],
    ),
  );

  const validationDiagnostics = useNativeProjectDiagnostics(`/layouts/${layoutId}`);
  const titleLayout = project ? getSystemLayoutSetting(project, 'title') : null;
  const isTitleLayout = !!layoutId && titleLayout?.$ref.id === layoutId;
  const systemLayoutCompatible = isSystemLayoutCompatible(data);
  const sourceAssetOptions = useMemo(
    () =>
      project
        ? selectableAssets(
            project,
            (kind, extension) =>
              kind === 'text' ||
              kind === 'data' ||
              ['.rml', 'rml', '.rcss', 'rcss', '.css', 'css', '.lua', 'lua'].includes(
                extension ?? '',
              ),
          )
        : [],
    [project],
  );
  const imageAssets = useMemo(
    () => (project ? selectableAssets(project, (kind) => kind === 'image') : []),
    [project],
  );
  const fontAssets = useMemo(
    () => (project ? selectableAssets(project, (kind) => kind === 'font') : []),
    [project],
  );
  const stylesheetAssets = useMemo(
    () =>
      project
        ? selectableAssets(project, (_kind, extension) =>
            ['.rcss', 'rcss', '.css', 'css'].includes(extension ?? ''),
          )
        : [],
    [project],
  );
  const scriptFiles = useMemo(() => {
    if (!project) return [];
    const byPath = new Map<string, { id: string; label: string; detail: string }>();
    for (const [scriptId, script] of Object.entries(project.scripts)) {
      const source = parseScriptModuleData(script.data)?.source;
      if (source?.kind !== 'project-file') continue;
      byPath.set(source.path, { id: source.path, label: script.label, detail: scriptId });
    }
    for (const path of data.dependencies.scripts)
      if (!byPath.has(path))
        byPath.set(path, { id: path, label: path, detail: 'Project Lua file' });
    return [...byPath.values()].sort((left, right) => left.id.localeCompare(right.id));
  }, [data.dependencies.scripts, project]);
  const dataAssets = useMemo(
    () =>
      project
        ? selectableAssets(
            project,
            (kind, extension) => kind === 'data' && ['.json', 'json'].includes(extension ?? ''),
          )
        : [],
    [project],
  );
  if (!layoutId || !record || !project)
    return <div className="p-4 text-sm text-muted-foreground">Layout record not found.</div>;
  const activeLayoutId: string = layoutId;
  const activeRecord = record;
  const activeProject: AuthoringProject = project;
  const previewSplitOrientation = resolveEditorPreviewSplitOrientation(
    editorPreviewLayout,
    projectSettingsFromProject(activeProject).display,
  );
  function commit(next: LayoutData, label = 'Update layout') {
    if (next.rml === data.rml && next.rcss === data.rcss && next.lua === data.lua) {
      bufferCommit(next, label);
      return;
    }
    void updateLayout(activeLayoutId, data, next, label).then((result) => {
      const failure = result.diagnostics.find((diagnostic) => diagnostic.severity === 'error');
      setMessage(failure?.message ?? null);
    });
  }

  function setSourceMode(which: 'rml' | 'rcss', sourceMode: LayoutSourceData['sourceMode']) {
    commit(
      { ...data, [which]: { ...data[which], sourceMode } },
      `Set ${which.toUpperCase()} source mode`,
    );
  }

  function setSourceAsset(which: 'rml' | 'rcss', assetId: string) {
    commit(
      {
        ...data,
        [which]: { ...data[which], sourceAsset: assetId === '__none__' ? null : assetRef(assetId) },
      },
      `Set ${which.toUpperCase()} source asset`,
    );
  }

  function setInlineSource(which: 'rml' | 'rcss' | 'lua', sourceText: string) {
    const companion = companionSource(which);
    if (companion && sourceBuffers[companion.id]) {
      setProjectSourceText(companion.id, sourceText);
      return;
    }
    commit(
      { ...data, [which]: { ...data[which], sourceText } },
      `Update ${which.toUpperCase()} source`,
    );
  }

  function companionSource(which: 'rml' | 'rcss' | 'lua') {
    if (!projectSessionId || sourceSessionId !== projectSessionId) return undefined;
    return sourceFiles.find(
      (file) => file.layout?.id === activeLayoutId && file.layout.channel === which,
    );
  }

  function sourceText(which: 'rml' | 'rcss' | 'lua') {
    const file = companionSource(which);
    return file ? (sourceBuffers[file.id]?.text ?? data[which].sourceText) : data[which].sourceText;
  }

  function setContractSource(sourceText: string) {
    setContractDraft(sourceText);
    const parsed = parseLayoutContract(sourceText);
    if (!parsed.ok) {
      setMessage(parsed.message);
      return;
    }
    commit({ ...data, contract: parsed.value }, 'Update layout contract');
  }

  function setSampleStateSource(sourceText: string) {
    setSampleStateDraft(sourceText);
    const parsed = parseSampleState(sourceText);
    if (!parsed.ok) {
      setMessage(parsed.message);
      return;
    }
    const hudError = validateHudSampleState(parsed.value, data.contract);
    if (hudError) {
      setMessage(hudError);
      return;
    }
    commit({ ...data, sampleState: parsed.value }, 'Update layout sample state');
  }

  async function setTitleSystemLayout(layoutId: string | null) {
    const result = await executeCommand({
      type: 'project.setSystemLayout',
      label: layoutId ? `Set title system layout ${layoutId}` : 'Clear title system layout',
      payload: { role: 'title', layoutId },
      ...MUTATION_SURFACE_ATTRIBUTIONS.layoutSystemRole,
    });
    const failure = result.diagnostics.find((diagnostic) => diagnostic.severity === 'error');
    setMessage(failure?.message ?? null);
  }

  function addFeedPort() {
    const port = newFeedPortId.trim();
    if (!isValidLayoutContractId(port)) {
      setFeedDiagnostic(t('layouts.cameraFeeds.invalidPortId'));
      return;
    }
    const existing = data.contract.feeds ?? {};
    if (Object.hasOwn(existing, port)) {
      setFeedDiagnostic(t('layouts.cameraFeeds.duplicatePortId', { port }));
      return;
    }
    if (Object.keys(existing).length >= MAX_FEED_CONTRACT_PORTS) {
      setFeedDiagnostic(t('layouts.cameraFeeds.limitReached', { max: MAX_FEED_CONTRACT_PORTS }));
      return;
    }
    setFeedDiagnostic(null);
    setNewFeedPortId('');
    commit(
      {
        ...data,
        contract: { ...data.contract, feeds: { ...existing, [port]: {} } },
      },
      'Add layout camera feed port',
    );
  }

  function setFeedPortForwarding(port: string, forwardInput: boolean) {
    commit(
      {
        ...data,
        contract: {
          ...data.contract,
          feeds: { ...data.contract.feeds, [port]: forwardInput ? { forwardInput } : {} },
        },
      },
      'Edit layout camera feed port',
    );
  }

  function removeFeedPort(port: string) {
    const existing = { ...(data.contract.feeds ?? {}) };
    delete existing[port];
    setFeedDiagnostic(null);
    setFeedPreviewAssets((prev) => {
      if (!Object.hasOwn(prev, port)) return prev;
      const next = { ...prev };
      delete next[port];
      return next;
    });
    if (previewLease) {
      void previewLease.send((controller) => controller.setFocusedLayoutFeedImage(port, null));
    }
    const nextContract: LayoutContractData = { ...data.contract };
    if (Object.keys(existing).length > 0) nextContract.feeds = existing;
    else delete nextContract.feeds;
    commit({ ...data, contract: nextContract }, 'Remove layout camera feed port');
  }

  async function selectFeedPreviewAsset(port: string, assetId: string) {
    setFeedDiagnostic(null);
    setFeedPreviewAssets((prev) => {
      const next = { ...prev };
      if (assetId) next[port] = assetId;
      else delete next[port];
      return next;
    });
    if (!previewLease) return;
    if (!assetId) {
      void previewLease.send((controller) => controller.setFocusedLayoutFeedImage(port, null));
      return;
    }
    if (!projectSessionId) return;
    try {
      const payload = await loadPreviewFeedRgba(projectSessionId, assetId);
      if (!payload) {
        setFeedDiagnostic(t('layouts.cameraFeeds.previewLoadFailed', { port }));
        return;
      }
      void previewLease.send((controller) => controller.setFocusedLayoutFeedImage(port, payload));
    } catch {
      setFeedDiagnostic(t('layouts.cameraFeeds.previewLoadFailed', { port }));
    }
  }

  async function syncPreviewFeedImages(lease: PreviewHostLease | null) {
    if (!lease || !projectSessionId) return;
    const declared = Object.keys(data.contract.feeds ?? {});
    for (const port of declared) {
      const assetId = feedPreviewAssets[port];
      if (!assetId) {
        void lease.send((controller) => controller.setFocusedLayoutFeedImage(port, null));
        continue;
      }
      try {
        const payload = await loadPreviewFeedRgba(projectSessionId, assetId);
        if (payload)
          void lease.send((controller) => controller.setFocusedLayoutFeedImage(port, payload));
      } catch {
        setFeedDiagnostic(t('layouts.cameraFeeds.previewLoadFailed', { port }));
      }
    }
  }

  function setDependency(
    kind: Exclude<keyof LayoutData['dependencies'], 'materials'>,
    ids: string[],
  ) {
    const dependencies = {
      ...data.dependencies,
      [kind]: kind === 'scripts' ? ids : ids.map(assetRef),
    } as LayoutData['dependencies'];
    commit({ ...data, dependencies }, 'Update layout dependencies');
  }

  const rmlDiagnostics = validationDiagnostics
    .filter((diagnostic) => diagnostic.path.includes('/rml/'))
    .map((diagnostic) => ({ message: diagnostic.message, severity: diagnostic.severity }));
  const rcssDiagnostics = validationDiagnostics
    .filter((diagnostic) => diagnostic.path.includes('/rcss/'))
    .map((diagnostic) => ({ message: diagnostic.message, severity: diagnostic.severity }));
  const luaDiagnostics = validationDiagnostics
    .filter(
      (diagnostic) => diagnostic.path.includes('/lua/') || diagnostic.path.includes('/script/'),
    )
    .map((diagnostic) => ({ message: diagnostic.message, severity: diagnostic.severity }));

  return (
    <EditorPreviewSplit
      groupKey={`layout-preview-split:${previewSplitOrientation}`}
      orientation={previewSplitOrientation}
      resizeLabel="Resize layout preview"
      previewCollapsed={previewCollapsed}
      onPreviewCollapsedChange={(collapsed) => {
        recordTabPreviewVisible(tab, !collapsed);
        setPreviewCollapsed(collapsed);
      }}
      previewClassName="border-l bg-background"
      preview={
        <DerivedPreviewPane
          ownerTabId={tab.id}
          previewMode="layout"
          shortcutFrameMode="interactive"
          enabled={!previewCollapsed}
          root={{ kind: 'layout-preview', recordId: activeLayoutId }}
          inputs={{}}
          onLease={setPreviewLease}
          onFocusedDocumentApplied={() => {
            void syncPreviewFeedImages(previewLease);
          }}
        />
      }
    >
      <div
        ref={leftPaneRef}
        className="flex h-full min-h-0 flex-col overflow-auto bg-background p-4"
        data-layout-editor-scroll
      >
        <div className="flex items-start gap-3">
          <div className="min-w-0 flex-1">
            <div className="flex flex-wrap items-center gap-2">
              <h2 className="truncate text-lg font-semibold">{activeRecord.label}</h2>
              <Badge variant="outline">{activeLayoutId}</Badge>
              <Badge variant="secondary">{data.layoutKind}</Badge>
              {isTitleLayout ? <Badge>Title UI</Badge> : null}
              <Badge
                variant={
                  validationDiagnostics.some((item) => item.severity === 'error')
                    ? 'destructive'
                    : 'secondary'
                }
              >
                {validationDiagnostics.length} diagnostic
                {validationDiagnostics.length === 1 ? '' : 's'}
              </Badge>
            </div>
            <p className="mt-1 text-xs text-muted-foreground">
              Source-first RmlUi layout authoring with RML, RCSS, Lua behavior, explicit
              dependencies, and live preview.
            </p>
          </div>
          <div className="space-y-1">
            <Button
              size="sm"
              variant="outline"
              disabled={!isTitleLayout && !systemLayoutCompatible}
              onClick={() => setTitleSystemLayout(isTitleLayout ? null : activeLayoutId)}
            >
              {isTitleLayout ? 'Clear Title UI' : 'Set as Title UI'}
            </Button>
            {!systemLayoutCompatible && (
              <p className="max-w-xs text-xs text-muted-foreground">
                {t('layouts.cameraFeeds.systemLayoutBlocked')}
              </p>
            )}
          </div>
        </div>

        {!parsedData ? (
          <div className="mt-3 rounded border border-destructive/40 bg-destructive/10 p-2 text-xs text-destructive">
            Layout data was invalid; showing editable defaults until you apply a change.
          </div>
        ) : null}
        {fieldErrors}
        {message ? (
          <div className="mt-3 rounded border border-destructive/40 bg-destructive/10 p-2 text-xs text-destructive">
            {message}
          </div>
        ) : null}

        <div className="mt-4 grid gap-4 @7xl:grid-cols-[1fr_340px]">
          <div className="space-y-4">
            <section
              className="grid gap-3 rounded border p-3 @3xl:grid-cols-3"
              data-workbench-anchor="layout.summary"
            >
              <div className="space-y-1">
                <Label>Layout kind</Label>
                <Select
                  value={data.layoutKind}
                  onValueChange={(value) =>
                    commit(
                      { ...data, layoutKind: value as LayoutData['layoutKind'] },
                      'Set layout kind',
                    )
                  }
                >
                  {layoutKindValues.map((kind) => (
                    <SelectItem key={kind} value={kind}>
                      {kind}
                    </SelectItem>
                  ))}
                </Select>
              </div>
              <div className="space-y-1">
                <Label>Target</Label>
                <Select
                  value={data.target}
                  onValueChange={(value) =>
                    commit({ ...data, target: value as LayoutData['target'] }, 'Set layout target')
                  }
                >
                  {layoutTargetValues.map((target) => (
                    <SelectItem key={target} value={target}>
                      {target}
                    </SelectItem>
                  ))}
                </Select>
              </div>
              <div className="space-y-1">
                <Label>UI scale</Label>
                <Select
                  value={resolvedScalePolicy.ui}
                  onValueChange={(value) =>
                    commit(
                      {
                        ...data,
                        scalePolicy: {
                          ...resolvedScalePolicy,
                          ui: value as NonNullable<LayoutData['scalePolicy']>['ui'],
                        },
                      },
                      'Set layout UI scale inheritance',
                    )
                  }
                >
                  {layoutScaleInheritanceValues.map((inheritance) => (
                    <SelectItem key={inheritance} value={inheritance}>
                      {inheritance}
                    </SelectItem>
                  ))}
                </Select>
              </div>
              <div className="space-y-1">
                <Label>Text scale</Label>
                <Select
                  value={resolvedScalePolicy.text}
                  onValueChange={(value) =>
                    commit(
                      {
                        ...data,
                        scalePolicy: {
                          ...resolvedScalePolicy,
                          text: value as NonNullable<LayoutData['scalePolicy']>['text'],
                        },
                      },
                      'Set layout text scale inheritance',
                    )
                  }
                >
                  {layoutScaleInheritanceValues.map((inheritance) => (
                    <SelectItem key={inheritance} value={inheritance}>
                      {inheritance}
                    </SelectItem>
                  ))}
                </Select>
              </div>
              <div className="flex items-end">
                <Button
                  type="button"
                  variant="outline"
                  size="sm"
                  disabled={!data.scalePolicy}
                  onClick={() => {
                    const next = { ...data };
                    delete next.scalePolicy;
                    commit(next, 'Use layout target scale defaults');
                  }}
                >
                  Use target defaults
                </Button>
              </div>
              <div className="space-y-1">
                <Label>Title system layout</Label>
                <Select
                  value={titleLayout?.$ref.id ?? '__none__'}
                  onValueChange={(value) =>
                    setTitleSystemLayout(value === '__none__' ? null : String(value))
                  }
                >
                  <SelectItem value="__none__">Built-in title UI</SelectItem>
                  {Object.entries(activeProject.layouts)
                    .filter(([, layout]) => isSystemLayoutCompatible(layout.data))
                    .map(([id, layout]) => (
                      <SelectItem key={id} value={id}>
                        {layout.label} ({id})
                      </SelectItem>
                    ))}
                </Select>
              </div>
              <div className="space-y-1">
                <Label>Preview background</Label>
                <Select
                  value={data.preview.background}
                  onValueChange={(value) =>
                    commit(
                      {
                        ...data,
                        preview: {
                          ...data.preview,
                          background: value as LayoutData['preview']['background'],
                        },
                      },
                      'Set layout preview background',
                    )
                  }
                >
                  {layoutPreviewBackgroundValues.map((background) => (
                    <SelectItem key={background} value={background}>
                      {background}
                    </SelectItem>
                  ))}
                </Select>
              </div>
            </section>

            <section
              className="space-y-3 rounded border p-3"
              data-workbench-anchor="layout.source.rml"
            >
              <div className="flex flex-wrap items-center gap-2">
                <h3 className="text-sm font-medium">RML Source</h3>
                <Select
                  value={data.rml.sourceMode}
                  onValueChange={(value) =>
                    setSourceMode('rml', value as LayoutSourceData['sourceMode'])
                  }
                >
                  {layoutSourceModeValues.map((mode) => (
                    <SelectItem key={mode} value={mode}>
                      {mode}
                    </SelectItem>
                  ))}
                </Select>
                {data.rml.sourceMode === 'asset' ? (
                  <Select
                    value={data.rml.sourceAsset?.$ref.id ?? '__none__'}
                    onValueChange={(value) => setSourceAsset('rml', String(value))}
                  >
                    <SelectItem value="__none__">No RML asset</SelectItem>
                    {sourceAssetOptions.map((asset) => (
                      <SelectItem key={asset.id} value={asset.id}>
                        {asset.label} ({asset.id})
                      </SelectItem>
                    ))}
                  </Select>
                ) : null}
              </div>
              {data.rml.sourceMode === 'inline' ? (
                <SourceEditor
                  ref={sourceEditors.refFor('rml')}
                  language="rml"
                  value={sourceText('rml')}
                  onChange={(value) => setInlineSource('rml', value)}
                  diagnostics={rmlDiagnostics}
                  className="h-72"
                />
              ) : (
                <p className="rounded border p-3 text-xs text-muted-foreground">
                  RML source is loaded from the selected asset. Inline source is preserved for
                  switching back.
                </p>
              )}
            </section>

            <section
              className="space-y-3 rounded border p-3"
              data-workbench-anchor="layout.source.rcss"
            >
              <div className="flex flex-wrap items-center gap-2">
                <h3 className="text-sm font-medium">RCSS Source</h3>
                <Select
                  value={data.rcss.sourceMode}
                  onValueChange={(value) =>
                    setSourceMode('rcss', value as LayoutSourceData['sourceMode'])
                  }
                >
                  {layoutSourceModeValues.map((mode) => (
                    <SelectItem key={mode} value={mode}>
                      {mode}
                    </SelectItem>
                  ))}
                </Select>
                {data.rcss.sourceMode === 'asset' ? (
                  <Select
                    value={data.rcss.sourceAsset?.$ref.id ?? '__none__'}
                    onValueChange={(value) => setSourceAsset('rcss', String(value))}
                  >
                    <SelectItem value="__none__">No RCSS asset</SelectItem>
                    {sourceAssetOptions.map((asset) => (
                      <SelectItem key={asset.id} value={asset.id}>
                        {asset.label} ({asset.id})
                      </SelectItem>
                    ))}
                  </Select>
                ) : null}
              </div>
              {data.rcss.sourceMode === 'inline' ? (
                <SourceEditor
                  ref={sourceEditors.refFor('rcss')}
                  language="rcss"
                  value={sourceText('rcss')}
                  onChange={(value) => setInlineSource('rcss', value)}
                  diagnostics={rcssDiagnostics}
                  className="h-64"
                />
              ) : (
                <p className="rounded border p-3 text-xs text-muted-foreground">
                  RCSS source is loaded from the selected asset. Inline source is preserved for
                  switching back.
                </p>
              )}
            </section>

            <section
              className="space-y-3 rounded border p-3"
              data-workbench-anchor="layout.source.lua"
            >
              <div className="flex flex-wrap items-center gap-2">
                <h3 className="text-sm font-medium">Lua Source</h3>
                <Badge variant="outline">project file</Badge>
                <label className="ml-auto flex items-center gap-2 text-xs text-muted-foreground">
                  Script enabled
                  <Switch
                    checked={data.script.enabled}
                    onCheckedChange={(checked) =>
                      commit(
                        { ...data, script: { ...data.script, enabled: Boolean(checked) } },
                        'Toggle layout script',
                      )
                    }
                  />
                </label>
              </div>
              <div className="grid gap-3 @3xl:grid-cols-2">
                <div className="space-y-1">
                  <Label>Namespace</Label>
                  <Input
                    value={data.script.namespace ?? ''}
                    onChange={(event) =>
                      commit(
                        {
                          ...data,
                          script: {
                            ...data.script,
                            namespace: event.currentTarget.value.trim() || undefined,
                          },
                        },
                        'Set layout Lua namespace',
                      )
                    }
                    placeholder="layout_preview"
                  />
                </div>
                <div className="space-y-1">
                  <Label>Fragment parent</Label>
                  <Input
                    value={data.mount.defaultParent ?? ''}
                    onChange={(event) =>
                      commit(
                        {
                          ...data,
                          mount: {
                            ...data.mount,
                            defaultParent: event.currentTarget.value.trim() || undefined,
                          },
                        },
                        'Set layout mount parent',
                      )
                    }
                    placeholder="nt-layout-preview-mount"
                  />
                </div>
              </div>
              <LuaExplicitFallbackEditor
                value={data.script.additionalDependencies}
                onChange={(additionalDependencies) =>
                  commit(
                    { ...data, script: { ...data.script, additionalDependencies } },
                    'Update layout script dependencies',
                  )
                }
              />
              <SourceEditor
                ref={sourceEditors.refFor('lua')}
                language="lua"
                value={sourceText('lua')}
                onChange={(value) => setInlineSource('lua', value)}
                diagnostics={luaDiagnostics}
                className="h-56"
              />
            </section>

            <section
              className="space-y-3 rounded border p-3"
              data-workbench-anchor="layout.contract"
            >
              <div>
                <h3 className="text-sm font-medium">Mount Contract JSON</h3>
                <p className="text-xs text-muted-foreground">
                  Declare typed read-only inputs, typed signals, the recursive State Shape used by
                  engine-owned Layout Slots, and optional disposable <code>hud</code> fields and
                  events. HUD fields allow <code>any</code> (bounded depth 16, 64 fields, 64 events,
                  64 KiB defaults) and never create saved slots.
                </p>
              </div>
              <SourceEditor
                language="json"
                value={contractDraft}
                onChange={setContractSource}
                className="h-48"
              />
            </section>

            <section
              className="space-y-3 rounded border p-3"
              data-workbench-anchor="layout.cameraFeeds"
            >
              <div>
                <h3 className="text-sm font-medium">{t('layouts.cameraFeeds.title')}</h3>
                <p className="text-xs text-muted-foreground">
                  {t('layouts.cameraFeeds.description')}
                </p>
                <p className="mt-1 text-xs text-muted-foreground">
                  {t('layouts.cameraFeeds.help')}
                </p>
                {layoutTargetUsesWorldOverlay(data.target) && (
                  <p className="mt-1 text-xs text-destructive">
                    {t('layouts.cameraFeeds.worldOverlayBlocked')}
                  </p>
                )}
              </div>
              <div className="flex flex-wrap items-end gap-2">
                <div className="min-w-[180px] flex-1 space-y-1">
                  <Label htmlFor="layout-feed-port-id">
                    {t('layouts.cameraFeeds.portIdLabel')}
                  </Label>
                  <Input
                    id="layout-feed-port-id"
                    value={newFeedPortId}
                    placeholder={t('layouts.cameraFeeds.portIdPlaceholder')}
                    onChange={(event) => {
                      setNewFeedPortId(event.target.value);
                      setFeedDiagnostic(null);
                    }}
                  />
                </div>
                <Button size="sm" variant="outline" onClick={addFeedPort}>
                  {t('layouts.cameraFeeds.addPort')}
                </Button>
              </div>
              {feedDiagnostic && <p className="text-xs text-destructive">{feedDiagnostic}</p>}
              {Object.keys(data.contract.feeds ?? {}).length === 0 ? (
                <p className="text-xs text-muted-foreground">{t('layouts.cameraFeeds.empty')}</p>
              ) : (
                <div className="space-y-2">
                  {Object.keys(data.contract.feeds ?? {})
                    .sort((a, b) => a.localeCompare(b))
                    .map((port) => (
                      <div
                        key={port}
                        className="flex flex-wrap items-center gap-2 rounded border p-2"
                      >
                        <Badge variant="outline" className="font-mono">
                          {port}
                        </Badge>
                        <div className="min-w-[200px] flex-1">
                          <Select
                            aria-label={`${t('layouts.cameraFeeds.previewImageLabel')} (${port})`}
                            value={feedPreviewAssets[port] ?? ''}
                            onValueChange={(value) => {
                              void selectFeedPreviewAsset(port, value ?? '');
                            }}
                          >
                            <SelectItem value="">
                              {t('layouts.cameraFeeds.disconnected')}
                            </SelectItem>
                            {imageAssets.map((asset) => (
                              <SelectItem key={asset.id} value={asset.id}>
                                {asset.label} ({asset.id})
                              </SelectItem>
                            ))}
                          </Select>
                        </div>
                        <label className="flex items-center gap-2 text-xs">
                          <input
                            type="checkbox"
                            aria-label={`${t('layouts.cameraFeeds.forwardInput')} (${port})`}
                            title={t('layouts.cameraFeeds.forwardInputHint')}
                            checked={data.contract.feeds?.[port]?.forwardInput ?? false}
                            onChange={(event) =>
                              setFeedPortForwarding(port, event.currentTarget.checked)
                            }
                          />
                          {t('layouts.cameraFeeds.forwardInput')}
                        </label>
                        <Button size="sm" variant="ghost" onClick={() => removeFeedPort(port)}>
                          {t('layouts.cameraFeeds.removePort')}
                        </Button>
                      </div>
                    ))}
                </div>
              )}
            </section>

            <section
              className="space-y-3 rounded border p-3"
              data-workbench-anchor="layout.sampleState"
            >
              <div>
                <h3 className="text-sm font-medium">Sample State JSON</h3>
                <p className="text-xs text-muted-foreground">
                  Seed focused preview with contract inputs under <code>inputs</code>, Layout State
                  under <code>state</code>, and isolated HUD mocks under <code>hud</code> (bound to{' '}
                  <code>hud.*</code> in the <code>noveltea</code> model with{' '}
                  <code>hud_connected = false</code>). Preview mocks never publish to gameplay or
                  game saves.
                </p>
              </div>
              <SourceEditor
                ref={sourceEditors.refFor('sampleState')}
                language="json"
                value={sampleStateDraft}
                onChange={setSampleStateSource}
                className="h-40"
              />
            </section>
          </div>

          <aside className="space-y-4" data-workbench-anchor="layout.dependencies">
            <DependencySelector
              title="Image Assets"
              options={imageAssets}
              selectedIds={refIds(data.dependencies.images)}
              onToggle={(id) =>
                setDependency(
                  'images',
                  toggleRef(data.dependencies.images, assetRef(id)).map((ref) => ref.$ref.id),
                )
              }
            />
            <DependencySelector
              title="Font Assets"
              options={fontAssets}
              selectedIds={refIds(data.dependencies.fonts)}
              onToggle={(id) =>
                setDependency(
                  'fonts',
                  toggleRef(data.dependencies.fonts, assetRef(id)).map((ref) => ref.$ref.id),
                )
              }
            />
            <DependencySelector
              title="Stylesheet Assets"
              options={stylesheetAssets}
              selectedIds={refIds(data.dependencies.stylesheets)}
              onToggle={(id) =>
                setDependency(
                  'stylesheets',
                  toggleRef(data.dependencies.stylesheets, assetRef(id)).map((ref) => ref.$ref.id),
                )
              }
            />
            <DependencySelector
              title="Lua Source Files"
              options={scriptFiles}
              selectedIds={data.dependencies.scripts}
              onToggle={(id) =>
                setDependency(
                  'scripts',
                  data.dependencies.scripts.includes(id)
                    ? data.dependencies.scripts.filter((path) => path !== id)
                    : [...data.dependencies.scripts, id],
                )
              }
            />
            <DependencySelector
              title={t('layoutDataAssets')}
              options={dataAssets}
              selectedIds={refIds(data.dependencies.data ?? [])}
              onToggle={(id) =>
                setDependency(
                  'data',
                  toggleRef(data.dependencies.data ?? [], assetRef(id)).map((ref) => ref.$ref.id),
                )
              }
            />
            <section className="space-y-3 rounded border p-3">
              <div>
                <h3 className="text-sm font-medium">RmlUi Material Applications</h3>
                <p className="text-xs text-muted-foreground">
                  Configure the Materials referenced by <code>shader()</code> decorators, including
                  sparse author-owned parameter and texture overrides.
                </p>
              </div>
              {data.dependencies.materials.map((application, index) => (
                <div
                  key={`${application.material.$ref.id}-${index}`}
                  className="rounded border p-2"
                >
                  <MaterialApplicationEditor
                    project={project}
                    value={application}
                    expectedRole="rmlui-decorator"
                    onChange={(next) => {
                      const materials = [...data.dependencies.materials];
                      if (next) materials[index] = next;
                      else materials.splice(index, 1);
                      commit(
                        { ...data, dependencies: { ...data.dependencies, materials } },
                        'Update Layout Material Application',
                      );
                    }}
                  />
                </div>
              ))}
              <div className="rounded border border-dashed p-2">
                <MaterialApplicationEditor<MaterialApplication>
                  project={project}
                  value={null}
                  expectedRole="rmlui-decorator"
                  allowClear={false}
                  ariaLabel="Add Layout Material"
                  onChange={(application) => {
                    if (!application) return;
                    commit(
                      {
                        ...data,
                        dependencies: {
                          ...data.dependencies,
                          materials: [...data.dependencies.materials, application],
                        },
                      },
                      'Add Layout Material Application',
                    );
                  }}
                />
              </div>
            </section>
          </aside>
        </div>
      </div>
    </EditorPreviewSplit>
  );
}
