import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { z } from 'zod';
import {
  AlertTriangle,
  ArrowRight,
  Braces,
  ChevronsUpDown,
  MousePointerClick,
  Plus,
  Settings2,
  Trash2,
  Waypoints,
  Workflow,
} from 'lucide-react';
import { GameplayArchetypeControls } from '@/components/GameplayArchetypeControls';
import { HookRegistryResolutionInspector } from '@/components/HookRegistryResolutionInspector';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { LuaExplicitFallbackEditor } from '@/components/lua-explicit-fallback-editor';
import { projectEdits } from '@/commands/project-editing';
import {
  ownerLocalPropertyReferences,
  renameOwnerLocalPropertyReferencePatches,
} from '@/project/owner-local-property-references';
import { useEntityUsagesStore } from '@/project/entity-usages-store';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import { useProjectStore } from '@/project/project-store';
import { RoomNativeViewport } from './RoomNativeViewport';
import { StageEditor } from '../stages/StageEditor';
import { spatialEditOwner } from '@/project/spatial-edit-owner';
import {
  roomStageIdentity,
  roomStageSlotId,
} from '../../../shared/project-schema/authoring-spatial';
import {
  buildDefaultRecordTab,
  buildRoomDetailTabForRecord,
  type WorkbenchEditorProps,
} from '@/workbench/editor-registry';
import type { RoomViewportMount } from '../../../shared/preview-protocol';
import { EditorPreviewSplit } from '@/components/editor-preview-split';
import { FeatureAuthoringPanel } from '@/components/features/FeatureAuthoringPanel';
import {
  OwnerLocalPropertiesEditor,
  type OwnerPropertyTraitState,
} from '@/components/properties/OwnerLocalPropertiesEditor';
import { RecordPropertyArrayDrafts } from '@/components/properties/RecordPropertyArrayDrafts';
import { useHotspotFocusStore } from '@/components/hotspots/hotspot-focus-store';
import { RecursiveConditionEditor } from '@/components/conditions/ConditionEditor';
import {
  GameplayCommandListEditor,
  type GameplayCommandKind,
} from '@/components/gameplay-commands/GameplayCommandEditor';
import { RoomExitsField, stageRoomExitSelection } from './RoomExitsField';
import { RoomCollectionIdInput, relocatePendingItem } from './RoomSemanticInputs';
import { toJsonValue } from '@/project/json-value';
import { RoomStageMounts } from './RoomStageMounts';
import { RoomSpatialPolicies } from './RoomSpatialPolicies';
import type { AuthoringEditorProject } from '@/editors/interactions/InteractionProgramEditor';
import { ProjectFieldError } from '@/commands/use-project-field';
import { GameplayFieldInput, useGameplayRecordField } from '@/commands/gameplay-record-fields';
import {
  CategorizedEditorLayout,
  type CategorizedEditorCategory,
} from '@/components/CategorizedEditorLayout';
import { resolveEditorPreviewSplitOrientation } from '@/components/editor-preview-layout';
import { usePreferencesStore } from '@/stores/preferences-store';
import { SearchSelectorDialog } from '@/workspace/SearchSelectorDialog';
import { buildCommandPaletteItems, filterSelectorItems } from '@/workspace/command-palette-search';
import {
  defaultRoomData,
  parseRoomData,
  roomDataSchema,
  roomExitDirectionValues,
  roomRoomRef,
  roomScriptHookKindValues,
  type RoomData,
  type RoomExitData,
} from '../../../shared/project-schema/authoring-rooms';
import { isAuthoringProjectView } from '../../../shared/project-schema/authoring-project-view';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { projectSettingsFromProject } from '../../../shared/project-schema/authoring-project-settings';
import { textContentSchema, type TextContent } from '../../../shared/project-schema/authoring-flow';
import { changeRoomNavigationKind, RoomNavigationPolicyFields } from './RoomNavigationPolicyFields';
import {
  captureScrollViewState,
  isScrollViewState,
  restoreScrollViewState,
  useWorkbenchEditorTabState,
  useWorkbenchTabStateStore,
  type ScrollViewState,
  type WorkbenchTabStatePayload,
} from '@/workbench/workbench-tab-state';
import { recordTabPreviewVisible } from '@/workbench/preview-visibility-command';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { useBottomPanelStore } from '@/workbench/bottom-panel-store';
import {
  registerWorkbenchTargetHandler,
  type PendingWorkbenchRevealTarget,
} from '@/workbench/workbench-navigation';
import { RoomExitDirectionSelector } from './RoomExitDirectionSelector';
import {
  resolveArchetypeConfiguration,
  resolveGameplayInstanceRecord,
} from '../../../shared/project-schema/authoring-archetypes';
import type { OwnerLocalProperty } from '../../../shared/project-schema/authoring-properties';
import { analyzeHookRegistry } from '../../../shared/hook-registry-analysis';

const roomPrecommitGameplayCommandKinds: readonly GameplayCommandKind[] = [
  'unlock-profile-entry',
  'set-profile-property',
  'clear-profile-property',
  'set-global-property',
  'unset-global-property',
  'set-property',
  'unset-property',
  'add-trait',
  'remove-trait',
  'set-enabled',
  'set-visible',
  'move-instance',
  'create-room',
  'create-character',
  'create-interactable',
  'destroy-instance',
  'split-quantity',
  'merge-quantity',
  'transfer-quantity',
  'add-quantity',
  'consume-quantity',
  'present-inventory',
  'if',
];
type RoomEditorCategory = 'general' | 'features' | 'navigation' | 'properties' | 'behavior';
type RoomPresentationMode = 'edit' | 'preview';

const roomEditorCategories: readonly Pick<
  CategorizedEditorCategory<RoomEditorCategory>,
  'id' | 'icon'
>[] = [
  { id: 'general', icon: Settings2 },
  { id: 'features', icon: MousePointerClick },
  { id: 'navigation', icon: Waypoints },
  { id: 'properties', icon: Braces },
  { id: 'behavior', icon: Workflow },
];

function roomEditorCategoryForTarget(targetId: string): RoomEditorCategory {
  if (targetId.startsWith('room.properties') || targetId.startsWith('room.property.'))
    return 'properties';
  if (targetId.startsWith('room.feature')) return 'features';
  if (targetId.startsWith('room.exit')) return 'navigation';
  if (targetId.startsWith('room.lifecycle') || targetId.startsWith('room.script-hooks'))
    return 'behavior';
  return 'general';
}

const ROOM_EDITOR_TAB_STATE_SCHEMA = 'noveltea.editor.tab-state.room';
type RoomEditorTabState = WorkbenchTabStatePayload & {
  schema: typeof ROOM_EDITOR_TAB_STATE_SCHEMA;
  payload: {
    scroll?: ScrollViewState;
    activeCategory: RoomEditorCategory;
    presentationMode: RoomPresentationMode;
    previewCollapsed: boolean;
    editingInlineStageId?: string;
    selectedStageSlot?: string;
  };
};

function parseRoomEditorTabState(
  value: WorkbenchTabStatePayload,
): RoomEditorTabState['payload'] | null {
  if (
    value.schema !== ROOM_EDITOR_TAB_STATE_SCHEMA ||
    typeof value.payload !== 'object' ||
    value.payload === null ||
    Array.isArray(value.payload)
  )
    return null;
  const payload = value.payload as Record<string, unknown>;
  if (
    !roomEditorCategories.some((category) => category.id === payload.activeCategory) ||
    (payload.presentationMode !== 'edit' && payload.presentationMode !== 'preview') ||
    typeof payload.previewCollapsed !== 'boolean'
  )
    return null;
  return {
    scroll: isScrollViewState(payload.scroll) ? payload.scroll : undefined,
    activeCategory: payload.activeCategory as RoomEditorCategory,
    presentationMode: payload.presentationMode,
    previewCollapsed: payload.previewCollapsed,
    editingInlineStageId:
      typeof payload.editingInlineStageId === 'string' &&
      /^room:[^:]+:[^:]+$/.test(payload.editingInlineStageId)
        ? payload.editingInlineStageId
        : undefined,
    selectedStageSlot:
      typeof payload.selectedStageSlot === 'string' ? payload.selectedStageSlot : undefined,
  };
}

const nextId = (ids: Iterable<string>, base: string) => {
  const used = new Set(ids);
  for (let n = 1; n < 1000; n += 1) {
    const value = n === 1 ? base : `${base}-${n}`;
    if (!used.has(value)) return value;
  }
  return `${base}-${Date.now()}`;
};
const numberValue = (value: string, fallback: number) =>
  Number.isFinite(Number(value)) ? Number(value) : fallback;

const oppositeExitDirection: Record<RoomExitData['direction'], RoomExitData['direction']> = {
  northwest: 'southeast',
  north: 'south',
  northeast: 'southwest',
  west: 'east',
  custom: 'custom',
  east: 'west',
  southwest: 'northeast',
  south: 'north',
  southeast: 'northwest',
};

// A localized Message key is temporarily invalid while being cleared or
// rewritten. Preserve the rest of the Room for editing without weakening the
// canonical project/runtime validator or replacing it with defaults.
const editableRoomDataSchema = roomDataSchema.safeExtend({
  description: z.union([
    textContentSchema,
    z.strictObject({
      source: z.strictObject({ kind: z.literal('localized'), key: z.string() }),
      markup: z.enum(['plain', 'active-text']),
    }),
  ]),
});

function editableRoomData(value: unknown, fallbackLabel: string): RoomData {
  const parsed = editableRoomDataSchema.safeParse(value);
  if (parsed.success) return parsed.data;
  const projected = defaultRoomData(fallbackLabel);
  if (!value || typeof value !== 'object' || Array.isArray(value)) return projected;
  // Invalid fields cannot invalidate their siblings. This is presentation-only:
  // native validation and Save still see the original, unmodified record.
  for (const field of Object.keys(projected) as Array<keyof RoomData>) {
    const result = editableRoomDataSchema.shape[field].safeParse(
      (value as Record<string, unknown>)[field],
    );
    if (result.success) Object.assign(projected, { [field]: result.data });
  }
  return projected;
}

function TextContentEditor({
  value,
  onChange,
}: {
  value: TextContent;
  onChange: (next: TextContent) => void;
}) {
  const sourceValue =
    value.source.kind === 'inline'
      ? value.source.text
      : value.source.kind === 'localized'
        ? value.source.key
        : value.source.source;
  return (
    <div className="space-y-2">
      <div className="grid min-w-0 gap-2 @3xl:grid-cols-[9rem_minmax(0,1fr)]">
        <div className="grid gap-2">
          <Select
            items={[
              { value: 'inline', label: 'Inline' },
              { value: 'localized', label: 'Localized key' },
              { value: 'lua-expression', label: 'Lua string' },
            ]}
            value={value.source.kind}
            onValueChange={(kind) => {
              const source =
                kind === 'localized'
                  ? { kind: 'localized' as const, key: 'text.key' }
                  : kind === 'lua-expression'
                    ? {
                        kind: 'lua-expression' as const,
                        source: 'return ""',
                        additionalDependencies: { targets: [] },
                      }
                    : { kind: 'inline' as const, text: '' };
              onChange({ ...value, source });
            }}
          >
            <SelectTrigger className="w-full">
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              <SelectItem value="inline">Inline</SelectItem>
              <SelectItem value="localized">Localized key</SelectItem>
              <SelectItem value="lua-expression">Lua string</SelectItem>
            </SelectContent>
          </Select>
          <Select
            items={[
              { value: 'active-text', label: 'ActiveText' },
              { value: 'plain', label: 'Plain' },
            ]}
            value={value.markup}
            onValueChange={(markup) =>
              onChange({ ...value, markup: markup as TextContent['markup'] })
            }
          >
            <SelectTrigger className="w-full">
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              <SelectItem value="active-text">ActiveText</SelectItem>
              <SelectItem value="plain">Plain</SelectItem>
            </SelectContent>
          </Select>
        </div>
        <textarea
          className="min-h-16 w-full resize-y rounded-md border border-input bg-input/20 px-2 py-1.5 text-xs/relaxed outline-none transition-colors focus-visible:border-ring focus-visible:ring-2 focus-visible:ring-ring/30 dark:bg-input/30"
          value={sourceValue}
          onChange={(event) => {
            const nextValue = event.currentTarget.value;
            const source =
              value.source.kind === 'inline'
                ? { kind: 'inline' as const, text: nextValue }
                : value.source.kind === 'localized'
                  ? { kind: 'localized' as const, key: nextValue }
                  : { ...value.source, kind: 'lua-expression' as const, source: nextValue };
            onChange({ ...value, source });
          }}
        />
      </div>
      {value.source.kind === 'lua-expression' ? (
        <LuaExplicitFallbackEditor
          value={value.source.additionalDependencies}
          onChange={(additionalDependencies) =>
            onChange({
              ...value,
              source: {
                kind: 'lua-expression',
                source: value.source.kind === 'lua-expression' ? value.source.source : '',
                additionalDependencies,
              },
            })
          }
        />
      ) : null}
    </div>
  );
}

function RoomDescriptionField({
  roomId,
  tabId,
  value,
}: {
  roomId: string;
  tabId: string;
  value: TextContent;
}) {
  const draft = useGameplayRecordField({
    record: { collection: 'rooms', id: roomId },
    field: '/description',
    tabId,
    label: 'Update room description',
    value,
  });
  return (
    <>
      <TextContentEditor value={draft.value} onChange={draft.change} />
      <ProjectFieldError field={draft} />
    </>
  );
}

/** A Room lifecycle condition is a stable, owner-scoped object field. Its
 * editor observes the transient intent rather than the last native revision. */
function RoomLifecycleConditionField({
  roomId,
  tabId,
  hook,
  value,
  project,
}: {
  roomId: string;
  tabId: string;
  hook: 'canEnter' | 'canLeave';
  value: RoomData['lifecycle']['canEnter'];
  project: AuthoringEditorProject;
}) {
  const draft = useGameplayRecordField({
    record: { collection: 'rooms', id: roomId },
    field: `/lifecycle/${hook}`,
    tabId,
    value: toJsonValue(value),
    label: `Update room ${hook}`,
  });
  return (
    <>
      <RecursiveConditionEditor
        value={draft.value as RoomData['lifecycle']['canEnter']}
        project={project}
        scope={{ currentRoom: true }}
        onChange={(next) => draft.change(toJsonValue(next))}
      />
      <ProjectFieldError field={draft} />
    </>
  );
}

/** Entire hook lists are independent semantic fields. Individual commands
 * have stable IDs managed by the command editor; no array-index overlay is
 * staged for them. */
function RoomLifecycleCommandsField({
  roomId,
  tabId,
  hook,
  value,
  project,
}: {
  roomId: string;
  tabId: string;
  hook:
    | 'beforeEnter'
    | 'afterEnter'
    | 'beforeLeave'
    | 'afterLeave'
    | 'onEnterRejected'
    | 'onLeaveRejected';
  value: RoomData['lifecycle']['beforeEnter'];
  project: AuthoringEditorProject;
}) {
  const draft = useGameplayRecordField({
    record: { collection: 'rooms', id: roomId },
    field: `/lifecycle/${hook}`,
    tabId,
    value: toJsonValue(value),
    label: `Update room ${hook}`,
  });
  return (
    <>
      <GameplayCommandListEditor
        value={draft.value as RoomData['lifecycle']['beforeEnter']}
        project={project}
        policy={{
          currentRoom: true,
          playerInventory: true,
          admittedKinds:
            hook === 'beforeEnter' || hook === 'beforeLeave'
              ? roomPrecommitGameplayCommandKinds
              : undefined,
        }}
        onChange={(next) => draft.change(toJsonValue(next))}
      />
      <ProjectFieldError field={draft} />
    </>
  );
}

export function RoomEditor({ tab }: WorkbenchEditorProps) {
  const { t } = useTranslation('workspace');
  const scrollRef = useRef<HTMLDivElement | null>(null);
  const initial = () => {
    const state = useWorkbenchTabStateStore.getState().tabStatesById[tab.id];
    return state ? parseRoomEditorTabState(state) : null;
  };
  const [destinationSelectorExitId, setDestinationSelectorExitId] = useState<string | null>(null);
  const [selectedStageSlot, setSelectedStageSlot] = useState<string | null>(
    () => initial()?.selectedStageSlot ?? null,
  );
  const [editingInlineStageId, setEditingInlineStageId] = useState<string | null>(
    () => initial()?.editingInlineStageId ?? null,
  );
  const [activeCategory, setActiveCategory] = useState<RoomEditorCategory>(
    () => initial()?.activeCategory ?? 'general',
  );
  const [presentationMode, setPresentationMode] = useState<RoomPresentationMode>(
    () => initial()?.presentationMode ?? 'edit',
  );
  const [previewCollapsed, setPreviewCollapsed] = useState(
    () => initial()?.previewCollapsed ?? false,
  );
  const hotspotFocusSession = useHotspotFocusStore((state) => state.sessionsByTabId[tab.id]);
  const editorPreviewLayout = usePreferencesStore((state) => state.editorPreviewLayout);
  const openTab = useWorkbenchStore((state) => state.openTab);
  const setUsages = useEntityUsagesStore((state) => state.setUsages);
  const setActiveBottomPanel = useBottomPanelStore((state) => state.setActivePanelId);
  const document = useProjectStore((state) => state.document);
  const roomId = tab.resource?.entityId;
  const project = isAuthoringProjectView(document) ? document : null;
  const hookRegistryAnalysis = useMemo(
    () => (project && activeCategory === 'behavior' ? analyzeHookRegistry(project) : null),
    [activeCategory, project],
  );
  const record = roomId && project ? project.rooms[roomId] : null;
  const effectiveRecord =
    project && record ? (resolveGameplayInstanceRecord(project, 'room', record) ?? record) : record;
  const inheritedPropertyConfiguration =
    project && record?.archetype
      ? resolveArchetypeConfiguration(project, record.archetype.$ref.id)
      : null;
  const data = editableRoomData(effectiveRecord?.data, record?.label ?? roomId ?? 'Room');
  const hasMountedControllers = useMemo(() => {
    if (!project) return false;
    const visited = new Set<string>();
    const visit = (nodes: readonly StageNodeData[]): boolean =>
      nodes.some((node) => {
        if (node.controller || visit(node.children ?? [])) return true;
        const id = node.composition?.$ref.id;
        if (!id || visited.has(id)) return false;
        visited.add(id);
        return visit(project.compositions[id]?.data.nodes ?? []);
      });
    return (data.stages ?? []).some((mount) =>
      visit(
        'inline' in mount
          ? (mount.inline.nodes ?? [])
          : (project.stages[mount.stage.$ref.id]?.data.nodes ?? []),
      ),
    );
  }, [project, data.stages]);
  const selectNativeMount = useCallback(
    (mount: RoomViewportMount | null, open: boolean) => {
      const current = useProjectStore.getState().admittedProject;
      const room = roomId && current?.rooms[roomId];
      const effective = room && current && resolveGameplayInstanceRecord(current, 'room', room);
      const parsedRoom = effective ? parseRoomData(effective.data) : null;
      const slot = parsedRoom?.stages?.find(
        (item) =>
          mount &&
          roomStageSlotId(item) === mount.slotId &&
          roomStageIdentity(roomId ?? '', item) === mount.stageId,
      );
      if (mount && !slot) return;
      setSelectedStageSlot(mount?.slotId ?? null);
      if (!mount) return;
      setActiveCategory('general');
      if (!open || !current) return;
      const composition = mount.compositionId && current.compositions[mount.compositionId];
      if (!composition && slot && 'inline' in slot && roomId) {
        setEditingInlineStageId(roomStageIdentity(roomId, slot));
        return;
      }
      const stage = current.stages[mount.stageId];
      if (!composition && !stage) return;
      const record = composition || stage!;
      const collection = composition ? 'compositions' : 'stages';
      const tabTarget = buildDefaultRecordTab({
        id: `${collection}:${record.id}`,
        type: composition ? 'composition' : 'stage',
        collection,
        entityId: record.id,
        label: record.label,
      });
      if (tabTarget) useWorkbenchStore.getState().openTab(tabTarget);
    },
    [roomId],
  );
  useEffect(() => {
    if (
      selectedStageSlot &&
      !data.stages?.some((mount) => roomStageSlotId(mount) === selectedStageSlot)
    )
      setSelectedStageSlot(null);
  }, [data.stages, selectedStageSlot]);
  const selectorItems = useMemo(() => buildCommandPaletteItems(project, t), [project, t]);
  const roomItems = useMemo(
    () =>
      filterSelectorItems(selectorItems, {
        collections: ['rooms'],
        includeActions: false,
      }),
    [selectorItems],
  );
  useWorkbenchEditorTabState<RoomEditorTabState>(
    tab.id,
    useMemo(
      () => ({
        schema: ROOM_EDITOR_TAB_STATE_SCHEMA,
        captureTabState: () => ({
          schema: ROOM_EDITOR_TAB_STATE_SCHEMA,
          payload: {
            scroll: captureScrollViewState(scrollRef.current),
            activeCategory,
            presentationMode,
            previewCollapsed,
            editingInlineStageId: editingInlineStageId ?? undefined,
            selectedStageSlot: selectedStageSlot ?? undefined,
          },
        }),
        restoreTabState: (state) => {
          const parsed = parseRoomEditorTabState(state);
          if (!parsed) return;
          setActiveCategory(parsed.activeCategory);
          setPresentationMode(parsed.presentationMode);
          setPreviewCollapsed(parsed.previewCollapsed);
          setEditingInlineStageId(parsed.editingInlineStageId ?? null);
          setSelectedStageSlot(parsed.selectedStageSlot ?? null);
          window.requestAnimationFrame(() =>
            restoreScrollViewState(scrollRef.current, parsed.scroll),
          );
        },
      }),
      [activeCategory, presentationMode, previewCollapsed, editingInlineStageId, selectedStageSlot],
    ),
  );
  useEffect(() => {
    const handle = (target: PendingWorkbenchRevealTarget) => {
      setEditingInlineStageId(null);
      setActiveCategory(roomEditorCategoryForTarget(target.id));
      return false;
    };
    return registerWorkbenchTargetHandler(tab.id, 'room', handle);
  }, [tab.id]);
  if (!project || !record || !roomId)
    return <div className="p-4 text-sm text-muted-foreground">Room record not found.</div>;
  const previewSplitOrientation = resolveEditorPreviewSplitOrientation(
    editorPreviewLayout,
    projectSettingsFromProject(project).display,
  );
  const commit = (next: RoomData, label: string) => {
    // Room controls often construct whole-data proposals from the render-time
    // snapshot. Preserve only this edit's intended delta, then rebase it on the
    // acknowledged Room after the command queue flushes pending field drafts.
    const command = projectEdits.recordData({
      record: { collection: 'rooms', id: roomId },
      before: data,
      after: next,
      label,
    });
    if (command) void projectEdits.execute(command);
  };
  const commitLocalProperties = (
    localProperties: OwnerLocalProperty[],
    change?: { kind: 'rename'; fromId: string; toId: string },
  ) => {
    void projectEdits.execute({
      type: 'project.applyPatch',
      label: `Update ${roomId} Properties`,
      payload: [
        {
          op: Object.prototype.hasOwnProperty.call(record, 'localProperties') ? 'replace' : 'add',
          path: `/rooms/${roomId}/localProperties`,
          value: localProperties,
        },
        ...(change
          ? renameOwnerLocalPropertyReferencePatches(
              project,
              { kind: 'room', id: roomId },
              change.fromId,
              change.toId,
            )
          : []),
      ],
      originSaveUnitId: recordSaveUnitId('rooms', roomId),
      persistencePolicy: 'manual-save',
    });
  };
  const commitPropertyTraitState = (state: OwnerPropertyTraitState) => {
    void projectEdits.execute({
      type: 'project.applyPatch',
      label: `Update ${roomId} Trait Properties`,
      payload: [
        {
          op: Object.prototype.hasOwnProperty.call(record, 'traits') ? 'replace' : 'add',
          path: `/rooms/${roomId}/traits`,
          value: state.traits,
        },
        {
          op: Object.prototype.hasOwnProperty.call(record, 'localProperties') ? 'replace' : 'add',
          path: `/rooms/${roomId}/localProperties`,
          value: state.localProperties,
        },
      ],
      originSaveUnitId: recordSaveUnitId('rooms', roomId),
      persistencePolicy: 'manual-save',
    });
  };
  const rooms = Object.entries(project.rooms).map(([id, value]) => ({ id, label: value.label }));
  const destinationSelectorExit = data.exits.find((exit) => exit.id === destinationSelectorExitId);
  const selectedDestinationItem = roomItems.find(
    (item) => item.entityId === destinationSelectorExit?.target.$ref.id,
  );
  const scripts = Object.entries(project.scripts).map(([id, value]) => ({
    id,
    label: value.label,
  }));
  const effectiveRoomPropertyCount = new Set([
    ...(record.localProperties ?? []).map((property) => property.id),
    ...(inheritedPropertyConfiguration?.defaultProperties ?? []).map((property) => property.id),
    ...(effectiveRecord?.traits ?? record.traits ?? []).flatMap(
      (traitId) => project.traits[traitId]?.properties.map((property) => property.id) ?? [],
    ),
  ]).size;
  const categorizedRoomEditorCategories = roomEditorCategories.map((category) => ({
    ...category,
    label:
      category.id === 'features' ? 'Features' : t(`roomEditor.categories.${category.id}.label`),
    description:
      category.id === 'features'
        ? 'Room-owned gameplay Features'
        : t(`roomEditor.categories.${category.id}.description`),
    trailing:
      category.id === 'features'
        ? data.features.length
        : category.id === 'navigation'
          ? data.exits.length
          : category.id === 'properties'
            ? effectiveRoomPropertyCount
            : undefined,
  }));
  const activeRoomCategory =
    categorizedRoomEditorCategories.find((category) => category.id === activeCategory) ??
    categorizedRoomEditorCategories[0]!;
  const focusedInlineStageId =
    hotspotFocusSession?.stageVisual?.baseline.origin.stageId ?? editingInlineStageId;
  if (
    focusedInlineStageId?.startsWith(`room:${roomId}:`) &&
    spatialEditOwner(project, 'stages', focusedInlineStageId)
  )
    return (
      <StageEditor
        key={focusedInlineStageId}
        tab={tab}
        inlineStageId={focusedInlineStageId}
        onCloseInline={() => setEditingInlineStageId(null)}
      />
    );
  return (
    <EditorPreviewSplit
      orientation={previewSplitOrientation}
      resizeLabel="Resize room preview"
      previewCollapsed={previewCollapsed}
      onPreviewCollapsedChange={(collapsed) => {
        recordTabPreviewVisible(tab, !collapsed);
        setPreviewCollapsed(collapsed);
      }}
      preview={
        <div className="flex h-full min-h-0 flex-col bg-background">
          <div
            className="flex shrink-0 items-center gap-1 border-b bg-muted/20 p-1"
            role="group"
            aria-label={t('roomEditor.presentationModes.label')}
          >
            <Button
              type="button"
              size="sm"
              variant={presentationMode === 'edit' ? 'secondary' : 'ghost'}
              aria-pressed={presentationMode === 'edit'}
              onClick={() => setPresentationMode('edit')}
            >
              {t('roomEditor.presentationModes.edit')}
            </Button>
            <Button
              type="button"
              size="sm"
              variant={presentationMode === 'preview' ? 'secondary' : 'ghost'}
              aria-pressed={presentationMode === 'preview'}
              onClick={() => setPresentationMode('preview')}
            >
              {t('roomEditor.presentationModes.preview')}
            </Button>
            {presentationMode === 'edit' ? (
              <span className="px-2 text-xs text-muted-foreground">
                Open a mounted Stage to edit its nodes.
              </span>
            ) : null}
          </div>
          <div className="relative min-h-0 flex-1 overflow-hidden">
            <div
              data-room-preview-surface=""
              data-testid="room-native-viewport"
              className="absolute inset-0"
            >
              <RoomNativeViewport
                tabId={tab.id}
                roomId={roomId}
                enabled={!previewCollapsed}
                reveal
                selectMounts={presentationMode === 'edit'}
                controllerProject={hasMountedControllers ? project : null}
                onMount={selectNativeMount}
              />
            </div>
          </div>
        </div>
      }
    >
      <CategorizedEditorLayout
        categories={categorizedRoomEditorCategories}
        activeCategory={activeCategory}
        onCategoryChange={setActiveCategory}
        navigationLabel={t('roomEditor.categories.navigationLabel')}
        contentRef={scrollRef}
        contentContainerClassName="max-w-6xl pb-8"
        header={<h2 className="truncate text-lg font-semibold">{activeRoomCategory.label}</h2>}
      >
        {activeCategory === 'general' ? (
          <section className="space-y-5" data-workbench-anchor="room.summary">
            <div className="grid gap-4 @5xl:grid-cols-2">
              <div className="space-y-1.5">
                <Label>Display name</Label>
                {roomId && (
                  <GameplayFieldInput
                    key={roomId}
                    aria-label="Room display name"
                    tabId={tab.id}
                    record={{ collection: 'rooms', id: roomId }}
                    field="/displayName"
                    value={data.displayName}
                    label="Update room name"
                  />
                )}
              </div>
              <GameplayArchetypeControls
                project={project}
                collection="rooms"
                entityId={roomId}
                record={record}
                kind="room"
                compact
              />
            </div>
            <div data-workbench-anchor="room.description" className="space-y-1.5">
              <Label>Description</Label>
              <RoomDescriptionField roomId={roomId} tabId={tab.id} value={data.description} />
            </div>
            {roomId && (
              <RoomStageMounts
                key={roomId}
                roomId={roomId}
                data={data}
                selectedSlot={selectedStageSlot}
                onEditInline={(slotId) => setEditingInlineStageId(`room:${roomId}:${slotId}`)}
                onSelectSlot={(slotId) => {
                  setSelectedStageSlot(slotId);
                }}
              />
            )}
            {roomId && project && (
              <RoomSpatialPolicies roomId={roomId} project={project} data={data} />
            )}
          </section>
        ) : null}

        {activeCategory === 'properties' ? (
          <RecordPropertyArrayDrafts
            collection="rooms"
            recordId={roomId}
            tabId={tab.id}
            fieldName="localProperties"
            properties={record.localProperties ?? []}
          >
            {(properties, changeProperties) => (
              <OwnerLocalPropertiesEditor
                ownerLabel={`Room '${record.label}'`}
                properties={properties}
                onChange={(next, change) =>
                  change ? commitLocalProperties(next, change) : changeProperties(next)
                }
                traits={project.traits}
                ownerKind="room"
                attachedTraits={effectiveRecord?.traits ?? record.traits ?? []}
                inheritedTraits={inheritedPropertyConfiguration?.traits ?? []}
                inheritedProperties={(inheritedPropertyConfiguration?.defaultProperties ?? []).map(
                  (property) => ({
                    property,
                    sourceLabel: record.archetype
                      ? (project.archetypes[record.archetype.$ref.id]?.label ?? 'Archetype')
                      : 'Archetype',
                  }),
                )}
                traitColorFor={(traitId) =>
                  project.editor.recordMetadata.traits?.[traitId]?.color ?? null
                }
                onTraitStateChange={commitPropertyTraitState}
                usageCountFor={(propertyId) =>
                  ownerLocalPropertyReferences(project, { kind: 'room', id: roomId }, propertyId)
                    .length
                }
                onShowUsages={(propertyId) => {
                  const usages = ownerLocalPropertyReferences(
                    project,
                    { kind: 'room', id: roomId },
                    propertyId,
                  );
                  setUsages(
                    { collection: 'rooms', id: roomId },
                    usages,
                    `room/${roomId} · ${propertyId}`,
                  );
                  setActiveBottomPanel('references');
                }}
                anchor="room.properties"
              />
            )}
          </RecordPropertyArrayDrafts>
        ) : null}

        {activeCategory === 'features' ? (
          <div className="space-y-4">
            <FeatureAuthoringPanel
              project={project}
              features={data.features}
              anchorPrefix="room"
              propertyMode="value"
              onChange={(features, label) => commit({ ...data, features }, label)}
            />
          </div>
        ) : null}

        {activeCategory === 'navigation' ? (
          <RoomExitsField roomId={roomId} tabId={tab.id} exits={data.exits}>
            {(exits, { update: updateExit, add: addExit, remove: removeExit }) => {
              const exitDestinationItems = exits.map((exit) => ({
                id: exit.target.$ref.id,
                label:
                  rooms.find((room) => room.id === exit.target.$ref.id)?.label ??
                  exit.target.$ref.id,
              }));
              const usedExitDirections = new Set(exits.map((exit) => exit.direction));
              const nextExitDirection = roomExitDirectionValues.find(
                (direction) => !usedExitDirections.has(direction),
              );
              return (
                <section
                  className="overflow-hidden rounded-lg border bg-card/30"
                  data-workbench-anchor="room.exits"
                >
                  <div className="flex items-center justify-between gap-3 border-b px-3 py-2">
                    <div className="flex min-w-0 items-baseline gap-2">
                      <h3 className="shrink-0 text-sm font-semibold">Exits</h3>
                      {exitDestinationItems.length > 0 ? (
                        <div className="flex min-w-0 items-baseline gap-1 truncate text-xs text-muted-foreground">
                          <span aria-hidden="true">·</span>
                          {exitDestinationItems.map((destination, index) => (
                            <span
                              key={`${destination.id}-${index}`}
                              className="inline-flex min-w-0"
                            >
                              <button
                                type="button"
                                className="truncate text-left underline-offset-2 hover:text-foreground hover:underline focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-ring/30"
                                title={`Open ${destination.label}`}
                                onClick={() =>
                                  openTab(
                                    buildRoomDetailTabForRecord(destination.id, destination.label),
                                  )
                                }
                              >
                                {destination.label}
                              </button>
                              {index < exitDestinationItems.length - 1 ? <span>,</span> : null}
                            </span>
                          ))}
                        </div>
                      ) : null}
                    </div>
                    <Button
                      size="sm"
                      disabled={!nextExitDirection}
                      onClick={() =>
                        nextExitDirection &&
                        addExit({
                          id: nextId(
                            exits.map((exit) => exit.id),
                            'exit',
                          ),
                          label: 'Exit',
                          direction: nextExitDirection,
                          target: roomRoomRef(roomId),
                          condition: { kind: 'always' },
                          onRejected: [],
                          transition: null,
                        })
                      }
                    >
                      <Plus data-icon="inline-start" />
                      Add exit
                    </Button>
                  </div>
                  <div className="space-y-1.5 p-2">
                    {exits.length === 0 ? (
                      <div className="rounded-md border border-dashed px-3 py-5 text-center">
                        <ArrowRight
                          className="mx-auto size-4 text-muted-foreground"
                          aria-hidden="true"
                        />
                        <p className="mt-1.5 text-xs font-medium">No exits yet</p>
                        <p className="mt-1 text-xs text-muted-foreground">
                          Add an exit to connect this room to another room.
                        </p>
                      </div>
                    ) : null}
                    {exits.map((exit) => {
                      const targetRoom = rooms.find((room) => room.id === exit.target.$ref.id);
                      const targetRecord = project.rooms[exit.target.$ref.id];
                      const targetData =
                        exit.target.$ref.id === roomId
                          ? data
                          : targetRecord
                            ? parseRoomData(targetRecord.data)
                            : null;
                      const returnDirection = oppositeExitDirection[exit.direction];
                      const returnExits =
                        targetData?.exits.filter(
                          (candidate) => candidate.target.$ref.id === roomId,
                        ) ?? [];
                      const matchingReturnExit = returnExits.find(
                        (candidate) => candidate.direction === returnDirection,
                      );
                      const mismatchedReturnExit = returnExits.find(
                        (candidate) => candidate.direction !== returnDirection,
                      );
                      return (
                        <article
                          key={exit.id}
                          data-workbench-anchor={`room.exit.${exit.id}`}
                          className="overflow-hidden rounded-md border bg-background/80"
                        >
                          <div className="flex items-center gap-2 p-2">
                            <div className="shrink-0">
                              <RoomExitDirectionSelector
                                value={exit.direction}
                                disabledDirections={exits
                                  .filter((candidate) => candidate.id !== exit.id)
                                  .map((candidate) => candidate.direction)}
                                onValueChange={(direction) => updateExit(exit.id, { direction })}
                              />
                            </div>
                            <div className="min-w-0 flex-1 space-y-1.5">
                              <div className="grid gap-6 @3xl:grid-cols-2 @7xl:grid-cols-3">
                                <div className="flex min-w-0 items-center gap-1.5">
                                  <Label className="shrink-0 text-[11px]">Label</Label>
                                  <Input
                                    className="min-w-0 flex-1"
                                    value={exit.label}
                                    onChange={(event) =>
                                      updateExit(exit.id, { label: event.currentTarget.value })
                                    }
                                  />
                                </div>
                                <div className="flex min-w-0 items-center gap-1.5">
                                  <Label className="shrink-0 text-[11px]">Destination</Label>
                                  <button
                                    type="button"
                                    aria-label={`Choose destination, currently ${
                                      targetRoom?.label ?? exit.target.$ref.id
                                    }`}
                                    className="flex h-7 min-w-0 flex-1 items-center gap-1.5 rounded-md border bg-background px-2 text-left text-xs transition-colors hover:bg-muted/50 focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-ring/30"
                                    onClick={() => setDestinationSelectorExitId(exit.id)}
                                  >
                                    <span className="min-w-0 flex-1 truncate font-medium">
                                      {targetRoom?.label ?? exit.target.$ref.id}
                                    </span>
                                    <ChevronsUpDown
                                      className="size-3.5 shrink-0 text-muted-foreground"
                                      aria-hidden="true"
                                    />
                                  </button>
                                </div>
                                <div className="flex min-w-0 items-center gap-1.5">
                                  <Label className="shrink-0 text-[11px]">Internal ID</Label>
                                  <RoomCollectionIdInput
                                    roomId={roomId}
                                    collection="exits"
                                    itemId={exit.id}
                                    allIds={exits.map((item) => item.id)}
                                    label="Room Exit ID"
                                    onCommit={(id) => {
                                      updateExit(exit.id, { id });
                                      relocatePendingItem(roomId, 'exits', exit.id, id);
                                    }}
                                  />
                                </div>
                              </div>
                              {targetData && !matchingReturnExit ? (
                                <div className="flex flex-wrap items-center gap-1.5 rounded border border-amber-500/30 bg-amber-500/10 px-2 py-1.5 text-[11px] text-amber-950 dark:text-amber-100">
                                  <AlertTriangle
                                    className="size-3.5 shrink-0 text-amber-600 dark:text-amber-400"
                                    aria-hidden="true"
                                  />
                                  <p className="min-w-48 flex-1">
                                    {mismatchedReturnExit
                                      ? t('roomExits.mismatchedReturn', {
                                          actual: mismatchedReturnExit.direction,
                                          destination: targetRoom?.label ?? exit.target.$ref.id,
                                          expected: returnDirection,
                                          source: record.label || data.displayName || roomId,
                                        })
                                      : t('roomExits.missingReturn', {
                                          destination: targetRoom?.label ?? exit.target.$ref.id,
                                          direction: returnDirection,
                                          source: record.label || data.displayName || roomId,
                                        })}
                                  </p>
                                  <Button
                                    type="button"
                                    size="sm"
                                    variant="outline"
                                    className="border-amber-500/30 bg-background/80"
                                    onClick={() => {
                                      const targetRoomId = exit.target.$ref.id;
                                      void projectEdits.execute(
                                        projectEdits.recordList({
                                          record: { collection: 'rooms', id: targetRoomId },
                                          field: '/exits',
                                          action: mismatchedReturnExit
                                            ? {
                                                kind: 'replace',
                                                id: mismatchedReturnExit.id,
                                                before: mismatchedReturnExit,
                                                after: {
                                                  ...mismatchedReturnExit,
                                                  direction: returnDirection,
                                                },
                                              }
                                            : {
                                                kind: 'insert',
                                                item: {
                                                  id: nextId(
                                                    targetData.exits.map(
                                                      (candidate) => candidate.id,
                                                    ),
                                                    'return-exit',
                                                  ),
                                                  label: `To ${record.label || data.displayName || roomId}`,
                                                  direction: returnDirection,
                                                  target: roomRoomRef(roomId),
                                                  condition: { kind: 'always' as const },
                                                  onRejected: [],
                                                  transition: null,
                                                },
                                              },
                                          label: mismatchedReturnExit
                                            ? 'Correct reciprocal room exit direction'
                                            : 'Add reciprocal room exit',
                                        }),
                                      );
                                    }}
                                  >
                                    {mismatchedReturnExit
                                      ? t('roomExits.fixReturn', { direction: returnDirection })
                                      : t('roomExits.addReturn')}
                                  </Button>
                                </div>
                              ) : null}
                              <div className="flex min-w-0 flex-wrap items-center gap-2 rounded bg-muted/10 p-1.5">
                                <Label className="shrink-0 text-[11px]">Available when</Label>
                                <RecursiveConditionEditor
                                  value={exit.condition}
                                  project={project}
                                  scope={{ currentRoom: true }}
                                  compact
                                  onChange={(condition) => updateExit(exit.id, { condition })}
                                />
                              </div>
                              <details className="group rounded-md border bg-muted/10">
                                <summary className="cursor-pointer select-none px-2 py-1.5 text-[11px] font-medium marker:text-muted-foreground">
                                  Transition{' '}
                                  {exit.transition
                                    ? `· ${exit.transition.kind}`
                                    : '· Project default'}
                                </summary>
                                <div className="grid gap-2 border-t p-2 @3xl:grid-cols-3">
                                  {exit.transition ? (
                                    <>
                                      <div className="flex min-w-0 items-center gap-1.5">
                                        <Label className="shrink-0 text-[11px]">Style</Label>
                                        <Select
                                          items={[
                                            { value: 'cut', label: 'Cut' },
                                            { value: 'fade', label: 'Fade' },
                                            { value: 'dissolve', label: 'Dissolve' },
                                            {
                                              value: 'material',
                                              label: t('roomNavigation.material'),
                                            },
                                            {
                                              value: 'camera-blend',
                                              label: t('roomNavigation.camera-blend'),
                                            },
                                            {
                                              value: 'camera-track',
                                              label: t('roomNavigation.camera-track'),
                                            },
                                          ]}
                                          value={exit.transition.kind}
                                          onValueChange={(value) =>
                                            updateExit(exit.id, {
                                              transition: changeRoomNavigationKind(
                                                exit.transition!,
                                                value as typeof exit.transition.kind,
                                              ),
                                            })
                                          }
                                        >
                                          <SelectTrigger size="sm" aria-label="Transition style">
                                            <SelectValue />
                                          </SelectTrigger>
                                          <SelectContent>
                                            <SelectItem value="cut">Cut</SelectItem>
                                            <SelectItem value="fade">Fade</SelectItem>
                                            <SelectItem value="dissolve">Dissolve</SelectItem>
                                            <SelectItem value="material">
                                              {t('roomNavigation.material')}
                                            </SelectItem>
                                            <SelectItem value="camera-blend">
                                              {t('roomNavigation.camera-blend')}
                                            </SelectItem>
                                            <SelectItem value="camera-track">
                                              {t('roomNavigation.camera-track')}
                                            </SelectItem>
                                          </SelectContent>
                                        </Select>
                                      </div>
                                      <div className="flex min-w-0 items-center gap-1.5">
                                        <Label className="shrink-0 text-[11px]">
                                          Duration (ms)
                                        </Label>
                                        <Input
                                          className="min-w-0 flex-1"
                                          value={String(exit.transition.durationMs)}
                                          onChange={(event) =>
                                            updateExit(exit.id, {
                                              transition: {
                                                ...exit.transition!,
                                                durationMs: numberValue(
                                                  event.currentTarget.value,
                                                  exit.transition!.durationMs,
                                                ),
                                              },
                                            })
                                          }
                                        />
                                      </div>
                                      {exit.transition.kind === 'fade' && (
                                        <div className="flex min-w-0 items-center gap-1.5">
                                          <Label className="shrink-0 text-[11px]">Fade color</Label>
                                          <Input
                                            className="min-w-0 flex-1"
                                            placeholder="Project default"
                                            value={exit.transition.color ?? ''}
                                            onChange={(event) =>
                                              updateExit(exit.id, {
                                                transition: {
                                                  ...exit.transition!,
                                                  color: event.currentTarget.value || null,
                                                },
                                              })
                                            }
                                          />
                                        </div>
                                      )}
                                      {project && (
                                        <RoomNavigationPolicyFields
                                          project={project}
                                          transition={exit.transition}
                                          onChange={(transition) =>
                                            updateExit(exit.id, { transition })
                                          }
                                        />
                                      )}
                                    </>
                                  ) : (
                                    <p className="self-center text-xs text-muted-foreground @3xl:col-span-2">
                                      This exit uses the project transition settings.
                                    </p>
                                  )}
                                  <Button
                                    size="sm"
                                    variant="outline"
                                    className="justify-self-start @3xl:col-start-3 @3xl:justify-self-end"
                                    onClick={() =>
                                      updateExit(exit.id, {
                                        transition: exit.transition
                                          ? null
                                          : {
                                              kind: 'fade',
                                              durationMs: 250,
                                              color: null,
                                              skippable: true,
                                            },
                                      })
                                    }
                                  >
                                    {exit.transition
                                      ? 'Use project default'
                                      : 'Override transition'}
                                  </Button>
                                </div>
                              </details>
                            </div>
                            <Button
                              type="button"
                              size="icon-sm"
                              variant="ghost"
                              aria-label={`Delete ${exit.label || exit.id}`}
                              title="Delete exit"
                              className="shrink-0 self-center"
                              onClick={() => removeExit(exit.id)}
                            >
                              <Trash2 />
                            </Button>
                          </div>
                        </article>
                      );
                    })}
                  </div>
                </section>
              );
            }}
          </RoomExitsField>
        ) : null}

        {activeCategory === 'behavior' ? (
          <section
            className="space-y-4 rounded-xl border bg-card/20 p-4"
            data-workbench-anchor="room.lifecycle"
          >
            <h3 className="text-sm font-semibold">Lifecycle</h3>
            {(['canEnter', 'canLeave'] as const).map((hook) => (
              <div key={hook} className="space-y-1.5">
                <Label>{hook === 'canEnter' ? 'Can enter' : 'Can leave'}</Label>
                <RoomLifecycleConditionField
                  roomId={roomId}
                  tabId={tab.id}
                  hook={hook}
                  value={data.lifecycle[hook]}
                  project={project}
                />
              </div>
            ))}
            {(
              [
                ['beforeEnter', 'Before enter'],
                ['afterEnter', 'After enter'],
                ['beforeLeave', 'Before leave'],
                ['afterLeave', 'After leave'],
                ['onEnterRejected', 'On enter rejected'],
                ['onLeaveRejected', 'On leave rejected'],
              ] as const
            ).map(([hook, label]) => (
              <div key={hook} className="space-y-1.5">
                <Label>{label}</Label>
                <RoomLifecycleCommandsField
                  roomId={roomId}
                  tabId={tab.id}
                  hook={hook}
                  value={data.lifecycle[hook]}
                  project={project}
                />
              </div>
            ))}
          </section>
        ) : null}
        {activeCategory === 'behavior' ? (
          <section
            className="space-y-4 rounded-xl border bg-card/20 p-4"
            data-workbench-anchor="room.script-hooks"
          >
            <div>
              <h3 className="text-sm font-semibold">Script hook mappings</h3>
              <p className="mt-0.5 text-xs text-muted-foreground">
                Optional exact Room mappings compiled into the frozen Hook Registry. Bootstrap may
                add qualified-prefix and catchall mappings.
              </p>
            </div>
            <div className="space-y-3">
              {roomScriptHookKindValues.map((hook) => {
                const mapping = data.scriptHooks.find((item) => item.hook === hook);
                return (
                  <div key={hook} className="grid gap-2 rounded-lg border p-3 @3xl:grid-cols-3">
                    <div>
                      <Label>Hook</Label>
                      <div className="mt-2 font-mono text-xs">{hook}</div>
                    </div>
                    <div>
                      <Label>Script Module</Label>
                      <Select
                        value={mapping?.handler.module.$ref.id ?? '__none__'}
                        onValueChange={(value) => {
                          const remaining = data.scriptHooks.filter((item) => item.hook !== hook);
                          commit(
                            {
                              ...data,
                              scriptHooks:
                                value === '__none__'
                                  ? remaining
                                  : [
                                      ...remaining,
                                      {
                                        hook,
                                        handler: {
                                          module: {
                                            $ref: { collection: 'scripts', id: String(value) },
                                          },
                                          export:
                                            mapping?.handler.export || hook.replaceAll('-', '_'),
                                        },
                                      },
                                    ],
                            },
                            'Update room script hook mapping',
                          );
                        }}
                      >
                        <SelectItem value="__none__">No direct mapping</SelectItem>
                        {scripts.map((item) => (
                          <SelectItem key={item.id} value={item.id}>
                            {item.label}
                          </SelectItem>
                        ))}
                      </Select>
                    </div>
                    <div>
                      <Label>Named export</Label>
                      <Input
                        value={mapping?.handler.export ?? ''}
                        disabled={!mapping}
                        placeholder={hook.replaceAll('-', '_')}
                        onChange={(event) => {
                          if (!mapping) return;
                          const exportName = event.currentTarget.value;
                          commit(
                            {
                              ...data,
                              scriptHooks: data.scriptHooks.map((item) =>
                                item.hook === hook
                                  ? {
                                      ...item,
                                      handler: { ...item.handler, export: exportName },
                                    }
                                  : item,
                              ),
                            },
                            'Update room script hook export',
                          );
                        }}
                      />
                    </div>
                    {hookRegistryAnalysis && roomId ? (
                      <HookRegistryResolutionInspector
                        analysis={hookRegistryAnalysis}
                        hook={hook}
                        target={roomId}
                      />
                    ) : null}
                  </div>
                );
              })}
            </div>
          </section>
        ) : null}

        <SearchSelectorDialog
          open={destinationSelectorExitId !== null}
          title={t('selectors.roomDestination.title')}
          placeholder={t('selectors.roomDestination.placeholder')}
          emptyMessage={t('selectors.roomDestination.empty')}
          items={roomItems}
          selectedId={selectedDestinationItem?.id ?? null}
          onOpenChange={(open) => {
            if (!open) setDestinationSelectorExitId(null);
          }}
          onSelect={(item) => {
            if (!destinationSelectorExitId || !item.entityId) return;
            stageRoomExitSelection({
              roomId,
              tabId: tab.id,
              exits: data.exits,
              exitId: destinationSelectorExitId,
              patch: { target: roomRoomRef(item.entityId) },
            });
          }}
        />
      </CategorizedEditorLayout>
    </EditorPreviewSplit>
  );
}
