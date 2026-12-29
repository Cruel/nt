import { useEffect, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Anchor } from 'lucide-react';
import { Button } from '@/components/ui/button';
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from '@/components/ui/dialog';
import { Input } from '@/components/ui/input';
import { Switch } from '@/components/ui/switch';
import { cn } from '@/lib/utils';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { inferStageNodePrimaryType } from '../stage-node-presets';
import { StageNodeTypeIcon } from '../StageAddNodeMenu';
import {
  commitSpatialNodeRename,
  commitSpatialNodeVisibility,
  findExternalRoomReferences,
  validateStageNodeRename,
  type ExternalRoomRefField,
  type ExternalRoomReferenceWarning,
} from '../stage-tree-refactoring';
import { commitSpatialNodeAnchor } from '../spatial-record-editing';
import { StageParameterControl } from './StageParameterControl';

export interface NodeInspectorHeaderProps {
  collection: 'stages' | 'compositions';
  recordId: string;
  nodes: readonly StageNodeData[];
  node: StageNodeData;
  nodePath: readonly string[];
  project: AuthoringProject | null | undefined;
  readOnly: boolean;
  onRenamed: (newPath: string[]) => void;
  onPreviewVisibility?: (path: readonly string[], visible: boolean) => () => void;
  onError: (message: string | null) => void;
}

export function NodeInspectorHeader({
  collection,
  recordId,
  nodes,
  node,
  nodePath,
  project,
  readOnly,
  onRenamed,
  onPreviewVisibility,
  onError,
}: NodeInspectorHeaderProps) {
  const { t } = useTranslation('workspace');
  const [draftId, setDraftId] = useState(node.id);
  const [idError, setIdError] = useState<string | null>(null);
  const [pendingConfirm, setPendingConfirm] = useState<{
    warnings: ExternalRoomReferenceWarning[];
    candidateId: string;
  } | null>(null);

  const nodePathKey = JSON.stringify(nodePath);

  useEffect(() => {
    setDraftId(node.id);
    setIdError(null);
  }, [node.id, nodePathKey]);

  const primaryType = inferStageNodePrimaryType(node, project);
  const visible = node.visible !== false;
  const isAnchor = Boolean(node.anchor);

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

  const executeRename = async (candidateId: string) => {
    try {
      const { result, newPath } = await commitSpatialNodeRename(
        collection,
        recordId,
        nodePath,
        candidateId,
        t('stageTree.command.renameNode'),
      );
      if (result.ok) {
        setIdError(null);
        onError(null);
        onRenamed(newPath);
      } else {
        onError(result.diagnostics[0]?.message ?? t('stageAttachments.rejected'));
        setDraftId(node.id);
      }
    } catch (reason: unknown) {
      onError(reason instanceof Error ? reason.message : String(reason));
      setDraftId(node.id);
    }
  };

  const submitRename = () => {
    if (readOnly) return;
    const candidate = draftId.trim();
    if (candidate === node.id) {
      setDraftId(node.id);
      setIdError(null);
      return;
    }
    const validation = validateStageNodeRename(nodes, nodePath, candidate);
    if (!validation.ok) {
      setIdError(
        validation.reason === 'reserved-camera-id'
          ? t('stageTree.renameError.reservedCamera')
          : validation.reason === 'duplicate-id'
            ? t('stageTree.renameError.duplicate')
            : t('stageTree.renameError.invalid'),
      );
      return;
    }
    setIdError(null);
    const newPath = [...nodePath.slice(0, -1), candidate];
    const warnings =
      collection === 'stages'
        ? findExternalRoomReferences(project, recordId, nodePath, newPath, nodes)
        : [];
    if (warnings.length > 0) {
      setPendingConfirm({ warnings, candidateId: candidate });
      return;
    }
    void executeRename(candidate);
  };

  const handleToggleVisible = (nextVisible: boolean) => {
    if (readOnly) return;
    const restorePreview = onPreviewVisibility?.(nodePath, nextVisible);
    void commitSpatialNodeVisibility(
      collection,
      recordId,
      nodePath,
      nextVisible,
      t('stageTree.command.toggleVisibility'),
    )
      .then((result) => {
        if (!result.ok) restorePreview?.();
        onError(
          result.ok ? null : (result.diagnostics[0]?.message ?? t('stageAttachments.rejected')),
        );
      })
      .catch((reason: unknown) => {
        restorePreview?.();
        onError(reason instanceof Error ? reason.message : String(reason));
      });
  };

  const handleToggleAnchor = () => {
    if (readOnly) return;
    void commitSpatialNodeAnchor(
      collection,
      recordId,
      nodePath,
      node.anchor,
      isAnchor ? undefined : true,
      t('stageInspector.commands.toggleAnchor'),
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

  return (
    <div className="space-y-1">
      <div className="flex items-center gap-1.5">
        <StageNodeTypeIcon type={primaryType} className="size-4" />
        <Input
          aria-label={t('stageInspector.nodeId')}
          value={draftId}
          disabled={readOnly}
          aria-invalid={Boolean(idError)}
          onChange={(event) => {
            setDraftId(event.currentTarget.value);
            if (idError) setIdError(null);
          }}
          onBlur={submitRename}
          onKeyDown={(event) => {
            if (event.key === 'Enter') {
              event.preventDefault();
              submitRename();
              event.currentTarget.blur();
            } else if (event.key === 'Escape') {
              event.preventDefault();
              event.stopPropagation();
              setDraftId(node.id);
              setIdError(null);
              event.currentTarget.blur();
            }
          }}
          className="h-6 min-w-0 flex-1 px-1.5 font-mono text-xs font-medium"
        />
        <div className="shrink-0">
          <StageParameterControl
            path="visible"
            label={t('stageInspector.visible')}
            value={visible}
            compact
          >
            {(field) => (
              <div className="flex h-6 items-center">
                <Switch
                  size="sm"
                  checked={field.value}
                  disabled={readOnly || field.readOnly}
                  aria-label={t('stageInspector.visible')}
                  title={t('stageInspector.visible')}
                  onCheckedChange={handleToggleVisible}
                />
              </div>
            )}
          </StageParameterControl>
        </div>
        <button
          type="button"
          disabled={readOnly}
          aria-pressed={isAnchor}
          aria-label={t('stageInspector.anchor')}
          title={t('stageInspector.anchor')}
          onClick={handleToggleAnchor}
          className={cn(
            'flex size-6 shrink-0 items-center justify-center rounded border border-transparent text-muted-foreground transition-colors hover:bg-muted hover:text-foreground disabled:pointer-events-none disabled:opacity-40',
            isAnchor && 'border-amber-500/40 bg-amber-500/15 text-amber-500',
          )}
        >
          <Anchor className="size-3.5" aria-hidden="true" />
        </button>
      </div>
      {idError ? (
        <p role="alert" className="text-[11px] text-destructive">
          {idError}
        </p>
      ) : null}

      <Dialog
        open={Boolean(pendingConfirm)}
        onOpenChange={(open) => {
          if (!open) {
            setPendingConfirm(null);
            setDraftId(node.id);
          }
        }}
      >
        <DialogContent className="sm:max-w-md">
          <DialogHeader>
            <DialogTitle>{t('stageTree.confirmExternal.title')}</DialogTitle>
            <DialogDescription>
              {pendingConfirm
                ? t('stageTree.confirmExternal.description', {
                    action: t('stageTree.confirmExternal.renameAction', {
                      from: node.id,
                      to: pendingConfirm.candidateId,
                    }),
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
            <Button
              type="button"
              variant="outline"
              onClick={() => {
                setPendingConfirm(null);
                setDraftId(node.id);
              }}
            >
              {t('stageTree.confirmExternal.cancel')}
            </Button>
            <Button
              type="button"
              variant="destructive"
              onClick={() => {
                const candidate = pendingConfirm?.candidateId;
                setPendingConfirm(null);
                if (candidate) void executeRename(candidate);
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
