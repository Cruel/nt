import { videoDisplaySize } from './stage-visual-placement';
import {
  useCallback,
  useEffect,
  useMemo,
  useRef,
  useState,
  type DragEvent,
  type KeyboardEvent,
} from 'react';
import { useTranslation } from 'react-i18next';
import {
  ArrowDown,
  ArrowUp,
  Camera,
  ChevronDown,
  ChevronRight,
  ChevronsDownUp,
  ChevronsUpDown,
  Code2,
  Copy,
  CornerLeftUp,
  Eye,
  EyeOff,
  Film,
  Focus,
  Link2,
  MousePointerClick,
  Pencil,
  Scan,
  Trash2,
} from 'lucide-react';
import { Button } from '@/components/ui/button';
import {
  ContextMenu,
  ContextMenuContent,
  ContextMenuItem,
  ContextMenuSeparator,
  ContextMenuTrigger,
} from '@/components/ui/context-menu';
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from '@/components/ui/dialog';
import { SearchInput } from '@/components/ui/search-input';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { cn } from '@/lib/utils';
import { CANVAS_DROP_MIME, isCanvasDropRecord } from '../../../shared/preview-protocol';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { StageData, StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { modelSocketIssue, modelSocketSuppressed2D } from './model-socket';
import { isOutputCameraAncestor } from './spatial-record-editing';
import {
  buildPresetStageNode,
  inferStageNodeBadges,
  inferStageNodePrimaryType,
  resolveExplorerDropPreset,
  type StageNodePresetDefinition,
  type StageNodePresetId,
  type StageSpace,
} from './stage-node-presets';
import {
  canMoveNode,
  commitSpatialNodeDelete,
  commitSpatialNodeDuplicate,
  commitSpatialNodeInsert,
  commitSpatialNodeMove,
  commitSpatialNodeRename,
  commitSpatialNodeVisibility,
  findExternalRoomReferences,
  pathsEqual,
  validateStageNodeRename,
  type ExternalRoomRefField,
  type ExternalRoomReferenceWarning,
} from './stage-tree-refactoring';
import {
  StageAddNodeContextSubmenu,
  StageAddNodeDropdown,
  StageNodeRecordPickerDialog,
  StageNodeTypeIcon,
} from './StageAddNodeMenu';

export const STAGE_TREE_NODE_MIME = 'application/x-noveltea-stage-tree-node';

interface TreeNodeEntry {
  key: string;
  path: string[];
  node: StageNodeData;
  depth: number;
  compositionId?: string;
  isCompositionMount: boolean;
  socketIssue: ReturnType<typeof modelSocketIssue>;
  socketSuppressed2D: boolean;
  siblingIndex: number;
  siblingCount: number;
  children: TreeNodeEntry[];
}

type DropPosition = 'before' | 'into' | 'after';

interface DropTargetState {
  targetKey: string;
  position: DropPosition;
}

interface PendingPresetInsert {
  presetId: StageNodePresetId;
  parentPath: string[];
  insertIndex?: number;
}

interface PendingExternalConfirmation {
  warnings: ExternalRoomReferenceWarning[];
  actionLabel: string;
  perform: () => Promise<void>;
}

function buildSceneTreeEntries(
  nodes: readonly StageNodeData[],
  project: AuthoringProject | null | undefined,
  parentPath: string[] = [],
  depth = 0,
  compositionStack: string[] = [],
  parent?: StageNodeData,
  stage?: StageData | null,
): TreeNodeEntry[] {
  const compositionId = compositionStack.at(-1);
  return nodes.map((node, index) => {
    const path = [...parentPath, node.id];
    const authoredChildren = buildSceneTreeEntries(
      node.children ?? [],
      project,
      path,
      depth + 1,
      compositionStack,
      node,
      stage,
    );
    const mountId = node.composition?.$ref.id;
    let mountedChildren: TreeNodeEntry[] = [];
    if (mountId && !compositionStack.includes(mountId)) {
      const comp = project?.compositions[mountId];
      if (comp) {
        mountedChildren = buildSceneTreeEntries(
          comp.data.nodes,
          project,
          [...path, 'composition:'],
          depth + 1,
          [...compositionStack, mountId],
        );
      }
    }
    return {
      key: JSON.stringify(path),
      path,
      node,
      depth,
      compositionId,
      isCompositionMount: Boolean(mountId && mountedChildren.length > 0),
      socketIssue: modelSocketIssue(node, parent, project, compositionId ? null : stage, parentPath),
      socketSuppressed2D: compositionId
        ? false
        : modelSocketSuppressed2D(node, project, stage, parentPath),
      siblingIndex: index,
      siblingCount: nodes.length,
      children: [...authoredChildren, ...mountedChildren],
    };
  });
}

function collectExpandableKeys(entries: readonly TreeNodeEntry[], out: string[] = []): string[] {
  for (const entry of entries) {
    if (entry.children.length > 0) {
      out.push(entry.key);
      collectExpandableKeys(entry.children, out);
    }
  }
  return out;
}

function filterTreeEntries(
  entries: readonly TreeNodeEntry[],
  query: string,
): { entries: TreeNodeEntry[]; matchedKeys: Set<string> } {
  const matchedKeys = new Set<string>();
  const visit = (items: readonly TreeNodeEntry[]): TreeNodeEntry[] => {
    const kept: TreeNodeEntry[] = [];
    for (const item of items) {
      const selfMatches = item.node.id.toLowerCase().includes(query);
      const filteredChildren = visit(item.children);
      if (selfMatches || filteredChildren.length > 0) {
        if (selfMatches) matchedKeys.add(item.key);
        kept.push({ ...item, children: filteredChildren });
      }
    }
    return kept;
  };
  return { entries: visit(entries), matchedKeys };
}

function parseInternalDragPayload(
  dataTransfer: DataTransfer,
): { collection: 'stages' | 'compositions'; recordId: string; path: string[] } | null {
  const raw = dataTransfer.getData(STAGE_TREE_NODE_MIME);
  if (!raw) return null;
  try {
    const parsed = JSON.parse(raw) as unknown;
    if (
      typeof parsed === 'object' &&
      parsed !== null &&
      'collection' in parsed &&
      'recordId' in parsed &&
      'path' in parsed &&
      (parsed.collection === 'stages' || parsed.collection === 'compositions') &&
      typeof parsed.recordId === 'string' &&
      Array.isArray(parsed.path) &&
      parsed.path.every((part) => typeof part === 'string')
    ) {
      return parsed as { collection: 'stages' | 'compositions'; recordId: string; path: string[] };
    }
  } catch {
    return null;
  }
  return null;
}

export function StageSceneTree({
  collection,
  recordId,
  recordLabel,
  space,
  nodes,
  stage,
  edit,
  selectedKeys,
  onSelectNode,
  onSelectNodes,
  onFrameNode,
  canEditRegions,
  onEditRegions,
  onCreateAnimationFromVideo,
  onPreviewVisibility,
  onError,
}: {
  collection: 'stages' | 'compositions';
  recordId: string;
  recordLabel: string;
  space: StageSpace;
  nodes: StageNodeData[];
  stage?: StageData;
  edit: boolean;
  selectedKeys: string[];
  onSelectNode: (key: string | undefined) => void;
  onSelectNodes: (keys: string[]) => void;
  onFrameNode: () => void;
  canEditRegions?: (path: string[]) => boolean;
  onEditRegions?: (path: string[]) => void;
  onCreateAnimationFromVideo?: (path: string[]) => void;
  onPreviewVisibility?: (path: readonly string[], visible: boolean) => () => void;
  onError: (message: string | null) => void;
}) {
  const { t } = useTranslation('workspace');
  const project = useProjectStore((state) => state.admittedProject);
  const projectSessionId = useProjectStore((state) => state.projectSessionId);
  const projectInstanceId = useProjectStore((state) => state.projectInstanceId);
  const mutationFailure = useCommandStore((state) => state.nativeMutationFailure);

  const [busy, setBusy] = useState(false);
  const [filterQuery, setFilterQuery] = useState('');
  const [addMenuOpen, setAddMenuOpen] = useState(false);
  const [pendingPicker, setPendingPicker] = useState<PendingPresetInsert | null>(null);
  const [expandedByKey, setExpandedByKey] = useState<Record<string, boolean>>({});
  const [renamingKey, setRenamingKey] = useState<string | null>(null);
  const [renameDraft, setRenameDraft] = useState('');
  const renameCancelledRef = useRef(false);
  const [dropTarget, setDropTarget] = useState<DropTargetState | null>(null);
  const dragSourcePathRef = useRef<string[] | null>(null);
  const [pendingConfirm, setPendingConfirm] = useState<PendingExternalConfirmation | null>(null);

  const mutationsDisabled = !edit || busy || Boolean(mutationFailure);
  const isComposition = collection === 'compositions';
  const selectedKey = selectedKeys.at(-1);

  const treeEntries = useMemo(
    () => buildSceneTreeEntries(nodes, project, [], 0, [], undefined, stage),
    [nodes, project, stage],
  );

  const flatEntries = useMemo(() => {
    const out: TreeNodeEntry[] = [];
    const walk = (items: readonly TreeNodeEntry[]) => {
      for (const item of items) {
        out.push(item);
        walk(item.children);
      }
    };
    walk(treeEntries);
    return out;
  }, [treeEntries]);

  const entryByKey = useMemo(
    () => new Map(flatEntries.map((entry) => [entry.key, entry])),
    [flatEntries],
  );

  const selectedEntry = selectedKey ? entryByKey.get(selectedKey) : undefined;
  const selectedWritablePath =
    selectedEntry && !selectedEntry.compositionId ? selectedEntry.path : null;

  const normalizedFilter = filterQuery.trim().toLowerCase();
  const visibleTree = useMemo(() => {
    if (!normalizedFilter) return { entries: treeEntries, matchedKeys: null };
    return filterTreeEntries(treeEntries, normalizedFilter);
  }, [treeEntries, normalizedFilter]);

  const isRowExpanded = useCallback(
    (entry: TreeNodeEntry): boolean => {
      if (normalizedFilter) return true;
      if (Object.hasOwn(expandedByKey, entry.key)) return Boolean(expandedByKey[entry.key]);
      // Mounted Composition subtrees start collapsed by default; ordinary authored
      // Stage Node hierarchies start expanded.
      return !entry.isCompositionMount;
    },
    [expandedByKey, normalizedFilter],
  );

  const toggleExpanded = useCallback((entry: TreeNodeEntry) => {
    setExpandedByKey((previous) => {
      const current = Object.hasOwn(previous, entry.key)
        ? Boolean(previous[entry.key])
        : !entry.isCompositionMount;
      return { ...previous, [entry.key]: !current };
    });
  }, []);

  const expandPathAncestors = useCallback((path: readonly string[]) => {
    if (path.length === 0) return;
    setExpandedByKey((previous) => {
      const next = { ...previous };
      for (let i = 1; i <= path.length; i++) {
        next[JSON.stringify(path.slice(0, i))] = true;
      }
      return next;
    });
  }, []);

  const handleExpandAll = useCallback(() => {
    const keys = collectExpandableKeys(treeEntries);
    setExpandedByKey(Object.fromEntries(keys.map((key) => [key, true])));
  }, [treeEntries]);

  const handleCollapseAll = useCallback(() => {
    const keys = collectExpandableKeys(treeEntries);
    setExpandedByKey(Object.fromEntries(keys.map((key) => [key, false])));
  }, [treeEntries]);

  // Cancel inline rename if the renamed node disappears or edit mode ends.
  useEffect(() => {
    if (renamingKey && (!edit || !entryByKey.has(renamingKey))) {
      setRenamingKey(null);
    }
  }, [edit, entryByKey, renamingKey]);

  const runMutation = useCallback(
    async (action: () => Promise<void>) => {
      setBusy(true);
      onError(null);
      try {
        await action();
      } catch (reason) {
        onError(reason instanceof Error ? reason.message : String(reason));
      } finally {
        setBusy(false);
      }
    },
    [onError],
  );

  const commitPresetCreation = useCallback(
    async (
      presetId: StageNodePresetId,
      parentPath: string[],
      insertIndex: number | undefined,
      referenceId?: string,
    ) => {
      await runMutation(async () => {
        const videoDimensions =
          presetId === 'video' && referenceId
            ? await videoDisplaySize(projectSessionId, referenceId)
            : undefined;
        const { result, newPath } = await commitSpatialNodeInsert(
          collection,
          recordId,
          parentPath,
          insertIndex,
          ({ siblingIds, allNodes, project: latestProject }) =>
            buildPresetStageNode({
              presetId,
              space,
              siblingIds,
              allNodes,
              project: latestProject,
              referenceId,
              videoDimensions,
            }),
          t('stageTree.command.addNode'),
        );
        if (result.ok) {
          expandPathAncestors(parentPath);
          onSelectNode(JSON.stringify(newPath));
        } else {
          onError(result.diagnostics[0]?.message ?? t('stageTree.error.createRejected'));
        }
      });
    },
    [
      collection,
      recordId,
      space,
      runMutation,
      expandPathAncestors,
      onSelectNode,
      onError,
      t,
      projectSessionId,
    ],
  );

  const handleChoosePreset = useCallback(
    (preset: StageNodePresetDefinition, parentPath: string[], insertIndex?: number) => {
      if (mutationsDisabled) return;
      if (preset.pickerKind) {
        setPendingPicker({ presetId: preset.id, parentPath, insertIndex });
        return;
      }
      void commitPresetCreation(preset.id, parentPath, insertIndex);
    },
    [mutationsDisabled, commitPresetCreation],
  );

  // Godot selection-parent rule for header `+ Add`:
  // Root or read-only Composition child -> Stage Root; writable node -> child of selected node.
  const headerAddParentPath = useMemo(
    () => (selectedWritablePath ? selectedWritablePath : []),
    [selectedWritablePath],
  );

  const withExternalRoomGuard = useCallback(
    (
      oldPath: readonly string[],
      newPath: readonly string[],
      actionLabel: string,
      perform: () => Promise<void>,
    ) => {
      const warnings =
        collection === 'stages' && !recordId.startsWith('room:')
          ? findExternalRoomReferences(project, recordId, oldPath, newPath, nodes)
          : [];
      if (warnings.length > 0) {
        setPendingConfirm({ warnings, actionLabel, perform });
        return;
      }
      void perform();
    },
    [collection, recordId, project, nodes],
  );

  const beginRename = useCallback(
    (entry: TreeNodeEntry) => {
      if (mutationsDisabled || entry.compositionId) return;
      renameCancelledRef.current = false;
      setRenamingKey(entry.key);
      setRenameDraft(entry.node.id);
    },
    [mutationsDisabled],
  );

  const cancelRename = useCallback(() => {
    renameCancelledRef.current = true;
    setRenamingKey(null);
  }, []);

  const submitRename = useCallback(
    (entry: TreeNodeEntry) => {
      if (renameCancelledRef.current) {
        renameCancelledRef.current = false;
        return;
      }
      const nextId = renameDraft.trim();
      if (!nextId || nextId === entry.node.id) {
        setRenamingKey(null);
        return;
      }
      const validation = validateStageNodeRename(nodes, entry.path, nextId);
      if (!validation.ok) return;
      setRenamingKey(null);
      const newPath = [...entry.path.slice(0, -1), nextId];
      withExternalRoomGuard(
        entry.path,
        newPath,
        t('stageTree.confirmExternal.renameAction', { from: entry.node.id, to: nextId }),
        async () => {
          await runMutation(async () => {
            const { result, newPath: committedPath } = await commitSpatialNodeRename(
              collection,
              recordId,
              entry.path,
              nextId,
              t('stageTree.command.renameNode'),
            );
            if (result.ok) {
              onSelectNode(JSON.stringify(committedPath));
            } else {
              onError(result.diagnostics[0]?.message ?? t('stageTree.error.renameRejected'));
            }
          });
        },
      );
    },
    [
      renameDraft,
      nodes,
      withExternalRoomGuard,
      runMutation,
      collection,
      recordId,
      onSelectNode,
      onError,
      t,
    ],
  );

  const handleDuplicate = useCallback(
    (entry: TreeNodeEntry) => {
      if (mutationsDisabled || entry.compositionId) return;
      void runMutation(async () => {
        const { result, newPath } = await commitSpatialNodeDuplicate(
          collection,
          recordId,
          entry.path,
          t('stageTree.command.duplicateNode'),
        );
        if (result.ok) {
          onSelectNode(JSON.stringify(newPath));
        } else {
          onError(result.diagnostics[0]?.message ?? t('stageTree.error.duplicateRejected'));
        }
      });
    },
    [mutationsDisabled, runMutation, collection, recordId, onSelectNode, onError, t],
  );

  const handleDelete = useCallback(
    (entry: TreeNodeEntry) => {
      if (mutationsDisabled || entry.compositionId) return;
      if (stage && isOutputCameraAncestor(stage, entry.path)) {
        onError(t('stageTree.error.protectedCamera'));
        return;
      }
      const parentPath = entry.path.slice(0, -1);
      void runMutation(async () => {
        const result = await commitSpatialNodeDelete(
          collection,
          recordId,
          entry.path,
          t('stageTree.command.deleteNode'),
        );
        if (result.ok) {
          onSelectNode(parentPath.length ? JSON.stringify(parentPath) : undefined);
        } else {
          onError(result.diagnostics[0]?.message ?? t('stageTree.error.deleteRejected'));
        }
      });
    },
    [mutationsDisabled, stage, runMutation, collection, recordId, onSelectNode, onError, t],
  );

  const handleToggleVisibility = useCallback(
    (entry: TreeNodeEntry) => {
      if (mutationsDisabled || entry.compositionId) return;
      const currentlyVisible = entry.node.visible !== false;
      void runMutation(async () => {
        const restorePreview = onPreviewVisibility?.(entry.path, !currentlyVisible);
        const result = await commitSpatialNodeVisibility(
          collection,
          recordId,
          entry.path,
          !currentlyVisible,
          t('stageTree.command.toggleVisibility'),
        ).catch((error: unknown) => {
          restorePreview?.();
          throw error;
        });
        if (!result.ok) {
          restorePreview?.();
          onError(result.diagnostics[0]?.message ?? t('stageTree.error.visibilityRejected'));
        }
      });
    },
    [mutationsDisabled, runMutation, collection, recordId, onPreviewVisibility, onError, t],
  );

  const handleMove = useCallback(
    (sourcePath: readonly string[], targetParentPath: readonly string[], targetIndex: number) => {
      if (mutationsDisabled || !canMoveNode(sourcePath, targetParentPath)) return;
      const sourceParent = sourcePath.slice(0, -1);
      const sourceId = sourcePath.at(-1)!;
      const reparenting = !pathsEqual(sourceParent, targetParentPath);
      if (!reparenting) {
        const sourceEntry = entryByKey.get(JSON.stringify(sourcePath));
        if (sourceEntry) {
          const adjustedIndex =
            sourceEntry.siblingIndex < targetIndex ? targetIndex - 1 : targetIndex;
          const clampedIndex = Math.max(0, Math.min(sourceEntry.siblingCount - 1, adjustedIndex));
          if (clampedIndex === sourceEntry.siblingIndex) return;
        }
      }
      const tentativeNewPath = reparenting ? [...targetParentPath, sourceId] : [...sourcePath];
      const perform = async () => {
        await runMutation(async () => {
          const { result, newPath } = await commitSpatialNodeMove(
            collection,
            recordId,
            sourcePath,
            targetParentPath,
            targetIndex,
            reparenting ? t('stageTree.command.reparentNode') : t('stageTree.command.reorderNode'),
          );
          if (result.ok) {
            expandPathAncestors(targetParentPath);
            onSelectNode(JSON.stringify(newPath));
          } else {
            onError(result.diagnostics[0]?.message ?? t('stageTree.error.moveRejected'));
          }
        });
      };
      if (reparenting) {
        withExternalRoomGuard(
          sourcePath,
          tentativeNewPath,
          t('stageTree.confirmExternal.reparentAction', { id: sourceId }),
          perform,
        );
      } else {
        void perform();
      }
    },
    [
      mutationsDisabled,
      entryByKey,
      withExternalRoomGuard,
      runMutation,
      collection,
      recordId,
      expandPathAncestors,
      onSelectNode,
      onError,
      t,
    ],
  );

  const handleExplorerDrop = useCallback(
    (event: DragEvent, targetParentPath: string[]) => {
      if (mutationsDisabled) return;
      const raw = event.dataTransfer.getData(CANVAS_DROP_MIME);
      if (!raw) return;
      let parsed: unknown;
      try {
        parsed = JSON.parse(raw);
      } catch {
        return;
      }
      if (!isCanvasDropRecord(parsed) || parsed.projectInstanceId !== projectInstanceId) {
        onError(t('stageTree.error.dropInvalid'));
        return;
      }
      const resolved = resolveExplorerDropPreset(project, parsed, space, {
        collection,
        recordId,
      });
      if ('error' in resolved) {
        onError(resolved.error);
        return;
      }
      void commitPresetCreation(
        resolved.presetId,
        targetParentPath,
        undefined,
        resolved.referenceId,
      );
    },
    [
      mutationsDisabled,
      projectInstanceId,
      project,
      space,
      collection,
      recordId,
      commitPresetCreation,
      onError,
      t,
    ],
  );

  const handleTreeKeyDown = (event: KeyboardEvent<HTMLElement>) => {
    if (mutationsDisabled || renamingKey) return;
    const target = event.target as HTMLElement | null;
    if (
      target &&
      (target.tagName === 'INPUT' || target.tagName === 'TEXTAREA' || target.isContentEditable)
    ) {
      return;
    }
    if (!selectedEntry || selectedEntry.compositionId) return;
    if (event.key === 'F2') {
      event.preventDefault();
      beginRename(selectedEntry);
    } else if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === 'd') {
      event.preventDefault();
      handleDuplicate(selectedEntry);
    } else if (event.key === 'Delete' || event.key === 'Backspace') {
      event.preventDefault();
      handleDelete(selectedEntry);
    }
  };

  const computeDropPosition = (event: DragEvent<HTMLElement>): DropPosition => {
    const rect = event.currentTarget.getBoundingClientRect();
    if (rect.height <= 0) return 'into';
    const ratio = (event.clientY - rect.top) / rect.height;
    if (ratio < 0.25) return 'before';
    if (ratio > 0.75) return 'after';
    return 'into';
  };

  const hasExplorerDrag = (event: DragEvent) =>
    Array.from(event.dataTransfer.types ?? []).includes(CANVAS_DROP_MIME);

  const hasInternalDrag = (event: DragEvent) =>
    Boolean(dragSourcePathRef.current) ||
    Array.from(event.dataTransfer.types ?? []).includes(STAGE_TREE_NODE_MIME);

  const socketLabel = ({ node, socketIssue, socketSuppressed2D }: TreeNodeEntry) => {
    const socket = node.modelSocket;
    if (!socket) return undefined;
    const target = 'bone' in socket ? socket.bone : socket.binding;
    const qualified = socket.cast !== undefined ? `${socket.cast}.${target}` : target;
    if (socketIssue)
      return t(`stageInspector.modelSocket.issue.${socketIssue}`, {
        target: socketIssue === 'cast' ? (socket.cast ?? target) : target,
      });
    if (socketSuppressed2D)
      return t('stageTree.badge.modelSocketSuppressed', { target: qualified });
    return t('stageTree.badge.modelSocket', { target: qualified });
  };

  const renderEntry = (entry: TreeNodeEntry) => {
    const isReadOnly = Boolean(entry.compositionId);
    const hasChildren = entry.children.length > 0;
    const expanded = isRowExpanded(entry);
    const isSelected = selectedKeys.includes(entry.key);
    const isRenaming = renamingKey === entry.key;
    const isVisible = entry.node.visible !== false;
    const primaryType = inferStageNodePrimaryType(entry.node, project);
    const badges = inferStageNodeBadges(entry.node, entry.path, stage);
    const protectedCamera = Boolean(
      !isReadOnly && stage && isOutputCameraAncestor(stage, entry.path),
    );
    const renameValidation = isRenaming
      ? validateStageNodeRename(nodes, entry.path, renameDraft.trim())
      : null;
    const isDropHere = dropTarget?.targetKey === entry.key;
    const regionEditable = Boolean(!isReadOnly && edit && canEditRegions?.(entry.path));

    const handleRowDragStart = (event: DragEvent<HTMLDivElement>) => {
      if (mutationsDisabled || isReadOnly || isRenaming) {
        event.preventDefault();
        return;
      }
      dragSourcePathRef.current = entry.path;
      event.dataTransfer.effectAllowed = 'move';
      event.dataTransfer.setData(
        STAGE_TREE_NODE_MIME,
        JSON.stringify({ collection, recordId, path: entry.path }),
      );
    };

    const handleRowDragEnd = () => {
      dragSourcePathRef.current = null;
      setDropTarget(null);
    };

    const handleRowDragOver = (event: DragEvent<HTMLDivElement>) => {
      if (mutationsDisabled || isReadOnly) return;
      if (hasExplorerDrag(event)) {
        event.preventDefault();
        event.dataTransfer.dropEffect = 'copy';
        setDropTarget({ targetKey: entry.key, position: 'into' });
        return;
      }
      if (!hasInternalDrag(event)) return;
      const sourcePath =
        dragSourcePathRef.current ?? parseInternalDragPayload(event.dataTransfer)?.path;
      const position = computeDropPosition(event);
      const targetParent = position === 'into' ? entry.path : entry.path.slice(0, -1);
      if (
        sourcePath &&
        (pathsEqual(sourcePath, entry.path) || !canMoveNode(sourcePath, targetParent))
      ) {
        setDropTarget(null);
        return;
      }
      event.preventDefault();
      event.dataTransfer.dropEffect = 'move';
      setDropTarget({ targetKey: entry.key, position });
    };

    const handleRowDrop = (event: DragEvent<HTMLDivElement>) => {
      event.preventDefault();
      event.stopPropagation();
      const position =
        dropTarget?.targetKey === entry.key ? dropTarget.position : computeDropPosition(event);
      setDropTarget(null);
      if (mutationsDisabled || isReadOnly) {
        dragSourcePathRef.current = null;
        return;
      }
      if (hasExplorerDrag(event)) {
        handleExplorerDrop(event, entry.path);
        return;
      }
      const payload = parseInternalDragPayload(event.dataTransfer);
      const sourcePath = payload?.path ?? dragSourcePathRef.current;
      dragSourcePathRef.current = null;
      if (!sourcePath) return;
      if (payload && (payload.collection !== collection || payload.recordId !== recordId)) return;
      if (pathsEqual(sourcePath, entry.path)) return;
      if (position === 'into') {
        handleMove(sourcePath, entry.path, entry.node.children?.length ?? 0);
      } else {
        const parentPath = entry.path.slice(0, -1);
        const index = position === 'before' ? entry.siblingIndex : entry.siblingIndex + 1;
        handleMove(sourcePath, parentPath, index);
      }
    };

    const rowBody = (
      <div
        data-scene-tree-key={entry.key}
        data-readonly={isReadOnly ? 'true' : undefined}
        draggable={!mutationsDisabled && !isReadOnly && !isRenaming}
        onDragStart={handleRowDragStart}
        onDragEnd={handleRowDragEnd}
        onDragOver={handleRowDragOver}
        onDragLeave={(event) => {
          if (!event.currentTarget.contains(event.relatedTarget as Node | null)) {
            setDropTarget((prev) => (prev?.targetKey === entry.key ? null : prev));
          }
        }}
        onDrop={handleRowDrop}
        className={cn(
          'group relative flex min-h-6 items-center gap-0.5 rounded pr-1 text-xs transition-colors',
          isSelected ? 'bg-accent text-accent-foreground' : 'hover:bg-muted',
          isReadOnly && 'text-muted-foreground opacity-65',
          !isVisible && !isReadOnly && 'opacity-55',
          isDropHere && dropTarget.position === 'before' && 'border-t-2 border-primary',
          isDropHere && dropTarget.position === 'after' && 'border-b-2 border-primary',
          isDropHere && dropTarget.position === 'into' && 'bg-primary/15 ring-1 ring-primary',
        )}
        style={{ paddingLeft: `${4 + entry.depth * 14}px` }}
      >
        {hasChildren ? (
          <button
            type="button"
            className="flex size-4 shrink-0 items-center justify-center rounded text-muted-foreground hover:bg-background/60 hover:text-foreground"
            aria-label={
              expanded
                ? t('stageTree.collapseNode', { id: entry.node.id })
                : t('stageTree.expandNode', { id: entry.node.id })
            }
            aria-expanded={expanded}
            onClick={(event) => {
              event.stopPropagation();
              toggleExpanded(entry);
            }}
          >
            {expanded ? (
              <ChevronDown className="size-3" aria-hidden="true" />
            ) : (
              <ChevronRight className="size-3" aria-hidden="true" />
            )}
          </button>
        ) : (
          <span className="size-4 shrink-0" aria-hidden="true" />
        )}

        {isRenaming ? (
          <div className="min-w-0 flex-1 py-0.5">
            <input
              autoFocus
              type="text"
              value={renameDraft}
              aria-label={t('stageTree.renameInput', { id: entry.node.id })}
              aria-invalid={renameValidation ? !renameValidation.ok : false}
              className={cn(
                'h-5 w-full rounded border bg-background px-1 text-xs text-foreground outline-none',
                renameValidation && !renameValidation.ok
                  ? 'border-destructive focus:ring-1 focus:ring-destructive'
                  : 'border-ring',
              )}
              onChange={(event) => setRenameDraft(event.currentTarget.value)}
              onKeyDown={(event) => {
                if (event.key === 'Enter') {
                  event.preventDefault();
                  event.stopPropagation();
                  submitRename(entry);
                } else if (event.key === 'Escape') {
                  event.preventDefault();
                  event.stopPropagation();
                  cancelRename();
                }
              }}
              onBlur={() => submitRename(entry)}
            />
            {renameValidation && !renameValidation.ok ? (
              <p role="status" className="mt-0.5 text-[10px] text-destructive">
                {renameValidation.reason === 'reserved-camera-id'
                  ? t('stageTree.renameError.reservedCamera')
                  : renameValidation.reason === 'duplicate-id'
                    ? t('stageTree.renameError.duplicate')
                    : t('stageTree.renameError.invalid')}
              </p>
            ) : null}
          </div>
        ) : (
          <button
            type="button"
            aria-pressed={isSelected}
            className={cn(
              'flex min-w-0 flex-1 items-center gap-1.5 py-1 text-left',
              isReadOnly && 'italic',
              !isVisible && !isReadOnly && 'line-through',
            )}
            onClick={(event) => {
              if (event.shiftKey) {
                onSelectNodes(
                  selectedKeys.includes(entry.key)
                    ? selectedKeys.filter((key) => key !== entry.key)
                    : [...selectedKeys, entry.key],
                );
              } else {
                onSelectNode(entry.key);
              }
            }}
            onDoubleClick={(event) => {
              event.stopPropagation();
              beginRename(entry);
            }}
          >
            <StageNodeTypeIcon type={primaryType} />
            <span className="truncate">
              {entry.node.id}
              {isReadOnly ? ' (read-only)' : ''}
            </span>
          </button>
        )}

        {!isRenaming && (
          <div className="flex shrink-0 items-center gap-0.5">
            {badges.activeOutputCamera ? (
              <span
                className="inline-flex items-center rounded bg-sky-500/15 px-1 py-0.5 text-[10px] text-sky-600 dark:text-sky-400"
                title={t('stageTree.badge.activeCamera')}
                aria-label={t('stageTree.badge.activeCamera')}
              >
                <Camera className="size-2.5" aria-hidden="true" />
              </span>
            ) : null}
            {entry.node.modelSocket ? (
              <span
                className={cn(
                  'inline-flex items-center rounded px-1 py-0.5 text-[10px]',
                  entry.socketIssue
                    ? 'bg-destructive/15 text-destructive'
                    : entry.socketSuppressed2D
                      ? 'bg-amber-500/15 text-amber-600 dark:text-amber-400'
                      : 'bg-emerald-500/15 text-emerald-600 dark:text-emerald-400',
                )}
                title={socketLabel(entry)}
                aria-label={socketLabel(entry)}
              >
                <Link2 className="size-2.5" aria-hidden="true" />
              </span>
            ) : null}
            {badges.controller ? (
              <span
                className="inline-flex items-center rounded bg-amber-500/15 px-1 py-0.5 text-[10px] text-amber-600 dark:text-amber-400"
                title={t('stageTree.badge.controller')}
                aria-label={t('stageTree.badge.controller')}
              >
                <Code2 className="size-2.5" aria-hidden="true" />
              </span>
            ) : null}
            {badges.inputRegionCount > 0 && primaryType !== 'input-region' ? (
              <span
                className="inline-flex items-center gap-0.5 rounded bg-rose-500/15 px-1 py-0.5 text-[10px] text-rose-600 dark:text-rose-400"
                title={t('stageTree.badge.inputRegions', { count: badges.inputRegionCount })}
                aria-label={t('stageTree.badge.inputRegions', { count: badges.inputRegionCount })}
              >
                <MousePointerClick className="size-2.5" aria-hidden="true" />
                {badges.inputRegionCount > 1 ? <span>{badges.inputRegionCount}</span> : null}
              </span>
            ) : null}
            {!isReadOnly && (
              <button
                type="button"
                disabled={mutationsDisabled}
                aria-label={
                  isVisible
                    ? t('stageTree.hideNode', { id: entry.node.id })
                    : t('stageTree.showNode', { id: entry.node.id })
                }
                aria-pressed={!isVisible}
                title={
                  isVisible
                    ? t('stageTree.hideNode', { id: entry.node.id })
                    : t('stageTree.showNode', { id: entry.node.id })
                }
                className={cn(
                  'flex size-5 items-center justify-center rounded text-muted-foreground transition-opacity hover:bg-background/70 hover:text-foreground disabled:pointer-events-none disabled:opacity-30',
                  isVisible
                    ? 'opacity-40 group-hover:opacity-100 focus-visible:opacity-100'
                    : 'opacity-100 text-foreground',
                )}
                onClick={(event) => {
                  event.stopPropagation();
                  handleToggleVisibility(entry);
                }}
              >
                {isVisible ? (
                  <Eye className="size-3" aria-hidden="true" />
                ) : (
                  <EyeOff className="size-3" aria-hidden="true" />
                )}
              </button>
            )}
          </div>
        )}
      </div>
    );

    return (
      <div key={entry.key}>
        <ContextMenu>
          <ContextMenuTrigger render={<div />}>{rowBody}</ContextMenuTrigger>
          <ContextMenuContent className="w-48">
            {!isReadOnly ? (
              <>
                <StageAddNodeContextSubmenu
                  label={t('stageTree.context.addChild')}
                  space={space}
                  disabled={mutationsDisabled}
                  onSelectPreset={(preset) => handleChoosePreset(preset, entry.path)}
                />
                <StageAddNodeContextSubmenu
                  label={t('stageTree.context.addSibling')}
                  space={space}
                  disabled={mutationsDisabled}
                  onSelectPreset={(preset) =>
                    handleChoosePreset(preset, entry.path.slice(0, -1), entry.siblingIndex + 1)
                  }
                />
                <ContextMenuSeparator />
                <ContextMenuItem
                  disabled={mutationsDisabled}
                  onClick={() => handleDuplicate(entry)}
                >
                  <Copy className="size-3.5" aria-hidden="true" />
                  <span>{t('stageTree.context.duplicate')}</span>
                </ContextMenuItem>
                <ContextMenuItem disabled={mutationsDisabled} onClick={() => beginRename(entry)}>
                  <Pencil className="size-3.5" aria-hidden="true" />
                  <span>{t('stageTree.context.rename')}</span>
                </ContextMenuItem>
                <ContextMenuItem
                  disabled={mutationsDisabled}
                  onClick={() => handleToggleVisibility(entry)}
                >
                  {isVisible ? (
                    <EyeOff className="size-3.5" aria-hidden="true" />
                  ) : (
                    <Eye className="size-3.5" aria-hidden="true" />
                  )}
                  <span>{t('stageTree.context.toggleVisibility')}</span>
                </ContextMenuItem>
                <ContextMenuItem
                  onClick={() => {
                    onSelectNode(entry.key);
                    onFrameNode();
                  }}
                >
                  <Focus className="size-3.5" aria-hidden="true" />
                  <span>{t('stageTree.context.frameInViewport')}</span>
                </ContextMenuItem>
                <ContextMenuSeparator />
                <ContextMenuItem
                  disabled={mutationsDisabled || entry.siblingIndex === 0}
                  onClick={() =>
                    handleMove(entry.path, entry.path.slice(0, -1), entry.siblingIndex - 1)
                  }
                >
                  <ArrowUp className="size-3.5" aria-hidden="true" />
                  <span>{t('stageTree.context.moveUp')}</span>
                </ContextMenuItem>
                <ContextMenuItem
                  disabled={mutationsDisabled || entry.siblingIndex >= entry.siblingCount - 1}
                  onClick={() =>
                    handleMove(entry.path, entry.path.slice(0, -1), entry.siblingIndex + 2)
                  }
                >
                  <ArrowDown className="size-3.5" aria-hidden="true" />
                  <span>{t('stageTree.context.moveDown')}</span>
                </ContextMenuItem>
                <ContextMenuItem
                  disabled={mutationsDisabled || entry.path.length <= 1}
                  onClick={() => handleMove(entry.path, [], nodes.length)}
                >
                  <CornerLeftUp className="size-3.5" aria-hidden="true" />
                  <span>{t('stageTree.context.reparentToRoot')}</span>
                </ContextMenuItem>
                {regionEditable && onEditRegions ? (
                  <ContextMenuItem onClick={() => onEditRegions(entry.path)}>
                    <Scan className="size-3.5" aria-hidden="true" />
                    <span>{t('hotspots.focus.editRegions')}</span>
                  </ContextMenuItem>
                ) : null}
                {entry.node.visual?.kind === 'video' && onCreateAnimationFromVideo ? (
                  <ContextMenuItem
                    disabled={mutationsDisabled}
                    onClick={() => onCreateAnimationFromVideo(entry.path)}
                  >
                    <Film className="size-3.5" aria-hidden="true" />
                    <span>{t('stageInspector.visual.createAnimationFromVideo')}</span>
                  </ContextMenuItem>
                ) : null}
                <ContextMenuSeparator />
                <ContextMenuItem
                  variant="destructive"
                  disabled={mutationsDisabled || protectedCamera}
                  onClick={() => handleDelete(entry)}
                >
                  <Trash2 className="size-3.5" aria-hidden="true" />
                  <span>{t('stageTree.context.delete')}</span>
                </ContextMenuItem>
              </>
            ) : (
              <ContextMenuItem
                onClick={() => {
                  onSelectNode(entry.key);
                  onFrameNode();
                }}
              >
                <Focus className="size-3.5" aria-hidden="true" />
                <span>{t('stageTree.context.frameInViewport')}</span>
              </ContextMenuItem>
            )}
          </ContextMenuContent>
        </ContextMenu>
        {hasChildren && expanded ? entry.children.map((child) => renderEntry(child)) : null}
      </div>
    );
  };

  const handleRootDragOver = (event: DragEvent<HTMLElement>) => {
    if (mutationsDisabled) return;
    if (hasExplorerDrag(event)) {
      event.preventDefault();
      event.dataTransfer.dropEffect = 'copy';
      setDropTarget({ targetKey: '__root__', position: 'into' });
      return;
    }
    if (hasInternalDrag(event)) {
      event.preventDefault();
      event.dataTransfer.dropEffect = 'move';
      setDropTarget({ targetKey: '__root__', position: 'into' });
    }
  };

  const handleRootDrop = (event: DragEvent<HTMLElement>) => {
    event.preventDefault();
    event.stopPropagation();
    setDropTarget(null);
    if (mutationsDisabled) {
      dragSourcePathRef.current = null;
      return;
    }
    if (hasExplorerDrag(event)) {
      handleExplorerDrop(event, []);
      return;
    }
    const payload = parseInternalDragPayload(event.dataTransfer);
    const sourcePath = payload?.path ?? dragSourcePathRef.current;
    dragSourcePathRef.current = null;
    if (!sourcePath) return;
    if (payload && (payload.collection !== collection || payload.recordId !== recordId)) return;
    handleMove(sourcePath, [], nodes.length);
  };

  const formatFieldLabel = (field: ExternalRoomRefField) =>
    t(`stageTree.confirmExternal.field.${field}`);

  return (
    <aside
      aria-label={t('stageTree.title')}
      tabIndex={-1}
      onKeyDown={handleTreeKeyDown}
      className="flex h-full min-h-0 flex-col overflow-hidden outline-none"
    >
      <div className="flex shrink-0 items-center justify-between gap-1 border-b px-2 py-1.5">
        <h2 className="truncate text-xs font-medium text-muted-foreground">
          {t('stageTree.title')}
        </h2>
        <div className="flex items-center gap-0.5">
          {edit ? (
            <StageAddNodeDropdown
              space={space}
              disabled={mutationsDisabled}
              open={addMenuOpen}
              onOpenChange={setAddMenuOpen}
              onSelectPreset={(preset) => handleChoosePreset(preset, headerAddParentPath)}
            />
          ) : null}
          <Button
            type="button"
            variant="ghost"
            size="icon-xs"
            aria-label={t('stageTree.expandAll')}
            title={t('stageTree.expandAll')}
            onClick={handleExpandAll}
          >
            <ChevronsUpDown className="size-3.5" aria-hidden="true" />
          </Button>
          <Button
            type="button"
            variant="ghost"
            size="icon-xs"
            aria-label={t('stageTree.collapseAll')}
            title={t('stageTree.collapseAll')}
            onClick={handleCollapseAll}
          >
            <ChevronsDownUp className="size-3.5" aria-hidden="true" />
          </Button>
        </div>
      </div>

      <div className="shrink-0 border-b px-2 py-1.5">
        <SearchInput
          value={filterQuery}
          onValueChange={setFilterQuery}
          placeholder={t('stageTree.filterPlaceholder')}
          aria-label={t('stageTree.filterPlaceholder')}
          inputClassName="h-7 text-xs"
        />
      </div>

      <div
        className="min-h-0 flex-1 overflow-auto p-1.5"
        onDragOver={(event) => {
          if (event.target === event.currentTarget) handleRootDragOver(event);
        }}
        onDrop={(event) => {
          if (event.target === event.currentTarget) handleRootDrop(event);
        }}
      >
        <ContextMenu>
          <ContextMenuTrigger
            render={
              <div
                data-scene-tree-root="true"
                onDragOver={handleRootDragOver}
                onDragLeave={(event) => {
                  if (!event.currentTarget.contains(event.relatedTarget as Node | null)) {
                    setDropTarget((prev) => (prev?.targetKey === '__root__' ? null : prev));
                  }
                }}
                onDrop={handleRootDrop}
                className={cn(
                  'mb-0.5 rounded',
                  dropTarget?.targetKey === '__root__' && 'bg-primary/15 ring-1 ring-primary',
                )}
              />
            }
          >
            <button
              type="button"
              aria-pressed={selectedKeys.length === 0}
              className="block w-full truncate rounded px-1.5 py-1 text-left text-xs font-medium hover:bg-muted aria-pressed:bg-accent aria-pressed:text-accent-foreground"
              onClick={() => onSelectNode(undefined)}
            >
              {t(isComposition ? 'stageShell.compositionRoot' : 'stageShell.stageRoot', {
                label: recordLabel,
              })}
            </button>
          </ContextMenuTrigger>
          <ContextMenuContent className="w-48">
            <StageAddNodeContextSubmenu
              label={t('stageTree.context.addChild')}
              space={space}
              disabled={mutationsDisabled}
              onSelectPreset={(preset) => handleChoosePreset(preset, [])}
            />
          </ContextMenuContent>
        </ContextMenu>

        {visibleTree.entries.length === 0 && normalizedFilter ? (
          <p className="px-2 py-4 text-center text-xs text-muted-foreground">
            {t('stageTree.noMatchingNodes')}
          </p>
        ) : (
          <div className="space-y-0.5">
            {visibleTree.entries.map((entry) => renderEntry(entry))}
          </div>
        )}
      </div>

      <StageNodeRecordPickerDialog
        open={Boolean(pendingPicker)}
        presetId={pendingPicker?.presetId ?? null}
        project={project}
        owner={{ collection, recordId }}
        onOpenChange={(open) => {
          if (!open) setPendingPicker(null);
        }}
        onPick={(referenceId) => {
          if (!pendingPicker) return;
          const { presetId, parentPath, insertIndex } = pendingPicker;
          setPendingPicker(null);
          void commitPresetCreation(presetId, parentPath, insertIndex, referenceId);
        }}
      />

      <Dialog
        open={Boolean(pendingConfirm)}
        onOpenChange={(open) => {
          if (!open) setPendingConfirm(null);
        }}
      >
        <DialogContent className="sm:max-w-md">
          <DialogHeader>
            <DialogTitle>{t('stageTree.confirmExternal.title')}</DialogTitle>
            <DialogDescription>
              {pendingConfirm
                ? t('stageTree.confirmExternal.description', {
                    action: pendingConfirm.actionLabel,
                    count: pendingConfirm.warnings.length,
                  })
                : ''}
            </DialogDescription>
          </DialogHeader>
          {pendingConfirm ? (
            <ul className="max-h-48 space-y-1 overflow-y-auto rounded-md border bg-muted/30 p-2 text-xs">
              {pendingConfirm.warnings.map((warning) => (
                <li key={warning.roomId} className="flex items-center justify-between gap-2">
                  <span className="truncate font-medium">{warning.roomLabel}</span>
                  <span className="shrink-0 text-muted-foreground">
                    {warning.fields.map(formatFieldLabel).join(', ')}
                  </span>
                </li>
              ))}
            </ul>
          ) : null}
          <DialogFooter>
            <Button type="button" variant="outline" onClick={() => setPendingConfirm(null)}>
              {t('stageTree.confirmExternal.cancel')}
            </Button>
            <Button
              type="button"
              variant="destructive"
              onClick={() => {
                const action = pendingConfirm?.perform;
                setPendingConfirm(null);
                if (action) void action();
              }}
            >
              {t('stageTree.confirmExternal.proceed')}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </aside>
  );
}
