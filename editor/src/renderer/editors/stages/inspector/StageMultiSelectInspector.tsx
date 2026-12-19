import { useMemo, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Eye, EyeOff, FolderPlus, Trash2 } from 'lucide-react';
import { Button } from '@/components/ui/button';
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from '@/components/ui/dialog';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageData, StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import {
  commitBatchSpatialNodeDelete,
  commitBatchSpatialNodeVisibility,
  commitGroupSpatialNodesUnderNewNode,
  isOutputCameraAncestor,
} from '../spatial-record-editing';
import {
  findExternalRoomReferences,
  pathsEqual,
  type ExternalRoomRefField,
  type ExternalRoomReferenceWarning,
} from '../stage-tree-refactoring';

export interface StageMultiSelectInspectorProps {
  collection: 'stages' | 'compositions';
  recordId: string;
  stage?: StageData;
  nodes: readonly StageNodeData[];
  project: AuthoringProject | null | undefined;
  selectedPaths: readonly string[][];
  edit: boolean;
  onSelectNode: (key: string | undefined) => void;
  onError: (message: string | null) => void;
}

export function StageMultiSelectInspector({
  collection,
  recordId,
  stage,
  nodes,
  project,
  selectedPaths,
  edit,
  onSelectNode,
  onError,
}: StageMultiSelectInspectorProps) {
  const { t } = useTranslation('workspace');
  const [pendingConfirm, setPendingConfirm] = useState<{
    warnings: ExternalRoomReferenceWarning[];
    perform: () => Promise<void>;
  } | null>(null);

  const canGroup = useMemo(() => {
    if (selectedPaths.length < 2) return false;
    const firstParent = selectedPaths[0]!.slice(0, -1);
    return selectedPaths.every((path) => pathsEqual(path.slice(0, -1), firstParent));
  }, [selectedPaths]);

  const hasProtectedCamera = useMemo(() => {
    if (!stage) return false;
    return selectedPaths.some((path) => isOutputCameraAncestor(stage, path));
  }, [stage, selectedPaths]);

  const formatFieldLabel = (field: ExternalRoomRefField) => {
    switch (field) {
      case 'camera':
        return t('stageTree.confirmExternal.field.camera');
      case 'slotClaims':
        return t('stageTree.confirmExternal.field.slotClaims');
      case 'signalBindings':
        return t('stageTree.confirmExternal.field.signalBindings');
    }
  };

  const handleBatchVisibility = (visible: boolean) => {
    if (!edit) return;
    void commitBatchSpatialNodeVisibility(
      collection,
      recordId,
      selectedPaths,
      visible,
      visible
        ? t('stageInspector.multiSelect.commands.showAll')
        : t('stageInspector.multiSelect.commands.hideAll'),
    )
      .then((result) =>
        onError(
          result.ok ? null : (result.diagnostics[0]?.message ?? t('stageAttachments.rejected')),
        ),
      )
      .catch((reason: unknown) =>
        onError(reason instanceof Error ? reason.message : String(reason)),
      );
  };

  const performGroup = async () => {
    try {
      const { result, groupPath } = await commitGroupSpatialNodesUnderNewNode(
        collection,
        recordId,
        selectedPaths,
        t('stageInspector.multiSelect.commands.group'),
      );
      if (result.ok) {
        onError(null);
        onSelectNode(JSON.stringify(groupPath));
      } else {
        onError(result.diagnostics[0]?.message ?? t('stageAttachments.rejected'));
      }
    } catch (reason: unknown) {
      onError(reason instanceof Error ? reason.message : String(reason));
    }
  };

  const handleGroup = () => {
    if (!edit || !canGroup) return;
    if (collection === 'stages') {
      const merged = new Map<string, ExternalRoomReferenceWarning>();
      for (const path of selectedPaths) {
        const fakeNewPath = [...path.slice(0, -1), '__group__', path.at(-1)!];
        for (const warning of findExternalRoomReferences(
          project,
          recordId,
          path,
          fakeNewPath,
          nodes,
        )) {
          const existing = merged.get(warning.roomId);
          if (existing) {
            existing.fields = [...new Set([...existing.fields, ...warning.fields])];
          } else {
            merged.set(warning.roomId, { ...warning, fields: [...warning.fields] });
          }
        }
      }
      const warnings = [...merged.values()].sort(
        (a, b) => a.roomLabel.localeCompare(b.roomLabel) || a.roomId.localeCompare(b.roomId),
      );
      if (warnings.length > 0) {
        setPendingConfirm({ warnings, perform: performGroup });
        return;
      }
    }
    void performGroup();
  };

  const handleDeleteSelected = () => {
    if (!edit || hasProtectedCamera) return;
    void commitBatchSpatialNodeDelete(
      collection,
      recordId,
      selectedPaths,
      t('stageInspector.multiSelect.commands.deleteSelected'),
    )
      .then((result) => {
        if (result.ok) {
          onError(null);
          onSelectNode(undefined);
        } else {
          onError(result.diagnostics[0]?.message ?? t('stageAttachments.rejected'));
        }
      })
      .catch((reason: unknown) =>
        onError(reason instanceof Error ? reason.message : String(reason)),
      );
  };

  return (
    <div className="space-y-3">
      <div className="border-b pb-2 font-medium text-foreground">
        {t('stageInspector.multiSelect.count', { count: selectedPaths.length })}
      </div>

      <div className="space-y-1.5">
        <div className="grid grid-cols-2 gap-1.5">
          <Button
            type="button"
            size="xs"
            variant="outline"
            disabled={!edit}
            onClick={() => handleBatchVisibility(true)}
            className="gap-1"
          >
            <Eye className="size-3.5" aria-hidden="true" />
            <span>{t('stageInspector.multiSelect.showAll')}</span>
          </Button>
          <Button
            type="button"
            size="xs"
            variant="outline"
            disabled={!edit}
            onClick={() => handleBatchVisibility(false)}
            className="gap-1"
          >
            <EyeOff className="size-3.5" aria-hidden="true" />
            <span>{t('stageInspector.multiSelect.hideAll')}</span>
          </Button>
        </div>

        <Button
          type="button"
          size="xs"
          variant="outline"
          disabled={!edit || !canGroup}
          title={!canGroup ? t('stageInspector.multiSelect.groupSiblingsOnly') : undefined}
          onClick={handleGroup}
          className="w-full justify-start gap-1.5"
        >
          <FolderPlus className="size-3.5" aria-hidden="true" />
          <span>{t('stageInspector.multiSelect.groupUnderNewNode')}</span>
        </Button>

        <Button
          type="button"
          size="xs"
          variant="destructive"
          disabled={!edit || hasProtectedCamera}
          title={hasProtectedCamera ? t('stageInspector.multiSelect.protectedCamera') : undefined}
          onClick={handleDeleteSelected}
          className="w-full justify-start gap-1.5"
        >
          <Trash2 className="size-3.5" aria-hidden="true" />
          <span>{t('stageInspector.multiSelect.deleteSelected')}</span>
        </Button>

        {hasProtectedCamera ? (
          <p className="text-[11px] text-muted-foreground">
            {t('stageInspector.multiSelect.protectedCamera')}
          </p>
        ) : null}
      </div>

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
                    action: t('stageInspector.multiSelect.groupUnderNewNode'),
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
    </div>
  );
}
