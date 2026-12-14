import { useState } from 'react';
import { useTranslation } from 'react-i18next';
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
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { projectEdits } from '@/commands/project-editing';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { modelBindingTargets, modelStageImportPatches } from '@/project/model-binding-operations';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { entityIdPattern } from '../../../shared/project-schema/authoring-common';
import { isAuthoringProjectView } from '../../../shared/project-schema/authoring-project-view';
import type {
  ModelInspectionMetadata,
  ModelStageImportPlan,
  ModelStageImportRequest,
} from '../../../shared/model-asset-inspection';

interface Props {
  session: string;
  revision: number;
  assetId: string;
  model: ModelInspectionMetadata;
  sceneIndex: number;
}

export function ModelStageImportDialog({ session, revision, assetId, model, sceneIndex }: Props) {
  const { t } = useTranslation('workspace');
  const [open, setOpen] = useState(false);
  const [stageId, setStageId] = useState(`${assetId}-stage`);
  const [mode, setMode] = useState<ModelStageImportRequest['mode']>('top-level');
  const [selected, setSelected] = useState<number[]>([]);
  const [excluded, setExcluded] = useState<number[]>([]);
  const [importCameras, setImportCameras] = useState(true);
  const [seedDefaultLights, setSeedDefaultLights] = useState(true);
  const [plan, setPlan] = useState<ModelStageImportPlan | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  const scene = model.scenes[sceneIndex]!;
  const uniquelyNamed =
    scene.name !== '' && model.scenes.filter((item) => item.name === scene.name).length === 1;
  const canSelectScene = !!scene;
  const nodes = modelBindingTargets(model)
    .filter((target) => target.id.startsWith(`node:${sceneIndex}:`))
    .map((target) => ({ index: Number(target.id.split(':').at(-1)), label: target.label }));
  const reachable = new Set(nodes.map((node) => node.index));
  const clips = model.clips.flatMap((clip, index) =>
    clip.channels.some((channel) => reachable.has(channel.node)) ? [{ clip, index }] : [],
  );
  const current = () =>
    useCommandStore.getState().nativeWorkingRevision === revision &&
    useProjectStore.getState().projectSessionId === session;
  const valid =
    canSelectScene && entityIdPattern.test(stageId) && (mode !== 'selected' || selected.length > 0);
  const splitClip =
    plan &&
    !plan.ok &&
    plan.diagnostics.some((finding) => finding.code === 'model.import_split_clip');

  function resetPlan() {
    setPlan(null);
    setError(null);
  }
  function toggle(values: number[], value: number) {
    return values.includes(value) ? values.filter((item) => item !== value) : [...values, value];
  }
  async function prepare(commit: boolean) {
    if (!valid || busy || !current()) return;
    setBusy(true);
    setError(null);
    try {
      const request: ModelStageImportRequest = {
        assetId,
        stageId,
        label: stageId,
        sourceRevision: model.sourceRevision,
        ...(uniquelyNamed ? { scene: scene.name } : { sceneIndex }),
        mode,
        selectedNodes: mode === 'selected' ? selected : [],
        excludedClips: excluded,
        importCameras,
        seedDefaultLights,
      };
      // Re-plan before publication: physical model bytes may have changed
      // since the user reviewed the diagnostic and grouping summary.
      const next = await window.noveltea.nativeProjectPlanModelStageImport(
        session,
        revision,
        request,
      );
      if (!current()) return;
      setPlan(next);
      if (!commit || !next.ok || !plan?.ok) return;
      if (JSON.stringify(next) !== JSON.stringify(plan)) return;
      const project = useProjectStore.getState().document;
      if (!isAuthoringProjectView(project)) return;
      const outcome = await projectEdits.execute({
        type: 'project.applyPatch',
        label: t('modelInspector.importStage'),
        payload: modelStageImportPatches(project, assetId, next),
        originSaveUnitId: 'workflow:model-stage-import',
        persistencePolicy: 'auto-commit',
      });
      if (!outcome.ok) {
        setError(outcome.diagnostics[0]?.message ?? t('modelInspector.editFailed'));
        return;
      }
      useWorkbenchStore.getState().openTab({
        id: `tab:stage-detail:stages:${stageId}`,
        title: stageId,
        editorType: 'stage-detail',
        resource: {
          kind: 'record',
          stableId: `record:stages:${stageId}`,
          collection: 'stages',
          entityId: stageId,
        },
      });
      setOpen(false);
    } catch (failure) {
      setError(failure instanceof Error ? failure.message : String(failure));
    } finally {
      setBusy(false);
    }
  }

  return (
    <>
      <Button
        size="sm"
        variant="outline"
        disabled={!canSelectScene}
        onClick={() => {
          resetPlan();
          setOpen(true);
        }}
      >
        {t('modelInspector.importStage')}
      </Button>
      {!canSelectScene && (
        <p className="text-xs text-muted-foreground">{t('modelInspector.uniqueSceneRequired')}</p>
      )}
      <Dialog
        open={open}
        onOpenChange={(value) => {
          if (!busy) setOpen(value);
        }}
      >
        <DialogContent className="max-h-[85vh] overflow-auto sm:max-w-xl" showCloseButton={!busy}>
          <DialogHeader>
            <DialogTitle>{t('modelInspector.importStage')}</DialogTitle>
            <DialogDescription>
              {scene.name || t('modelInspector.unnamed')} · {t('modelInspector.importDescription')}
            </DialogDescription>
          </DialogHeader>
          <fieldset disabled={busy} className="space-y-3">
            <Label>{t('modelInspector.stageId')}</Label>
            <Input
              value={stageId}
              onChange={(event) => {
                setStageId(event.currentTarget.value);
                resetPlan();
              }}
            />
            <Label>{t('modelInspector.importMode')}</Label>
            <Select
              value={mode}
              onValueChange={(value) => {
                if (value) {
                  setMode(value);
                  resetPlan();
                }
              }}
            >
              <SelectItem value="top-level">{t('modelInspector.topLevel')}</SelectItem>
              <SelectItem value="whole-scene">{t('modelInspector.wholeScene')}</SelectItem>
              <SelectItem value="selected">{t('modelInspector.selectedNodes')}</SelectItem>
            </Select>
            {mode === 'selected' && (
              <div className="max-h-40 overflow-auto space-y-1">
                {nodes.map((node) => (
                  <label key={node.index} className="flex items-center gap-2">
                    <input
                      type="checkbox"
                      checked={selected.includes(node.index)}
                      onChange={() => {
                        setSelected(toggle(selected, node.index));
                        resetPlan();
                      }}
                    />
                    {node.label}
                  </label>
                ))}
              </div>
            )}
            <label className="flex items-center gap-2">
              <input
                type="checkbox"
                checked={importCameras}
                onChange={(event) => {
                  setImportCameras(event.currentTarget.checked);
                  resetPlan();
                }}
              />
              {t('modelInspector.importCameras')}
            </label>
            <label className="flex items-center gap-2">
              <input
                type="checkbox"
                checked={seedDefaultLights}
                onChange={(event) => {
                  setSeedDefaultLights(event.currentTarget.checked);
                  resetPlan();
                }}
              />
              {t('lighting.seedDefaultLights')}
            </label>
            {clips.length > 0 && (
              <div className="space-y-1">
                <Label>{t('modelInspector.excludeClips')}</Label>
                {clips.map(({ clip, index }) => (
                  <label key={index} className="flex items-center gap-2">
                    <input
                      type="checkbox"
                      checked={excluded.includes(index)}
                      onChange={() => {
                        setExcluded(toggle(excluded, index));
                        resetPlan();
                      }}
                    />
                    {clip.name || t('modelInspector.unnamed')} [{index + 1}]
                  </label>
                ))}
              </div>
            )}
          </fieldset>
          {error && (
            <p role="alert" className="text-destructive">
              {error}
            </p>
          )}
          {plan &&
            (plan.ok ? plan.cliDiagnostics : plan.diagnostics).map((finding, index) => (
              <p
                key={index}
                className={
                  finding.severity === 'error' ? 'text-destructive' : 'text-muted-foreground'
                }
              >
                {finding.message}
              </p>
            ))}
          {splitClip && (
            <p role="alert" className="text-sm">
              {t('modelInspector.splitClipDecision')}
            </p>
          )}
          {plan?.ok && (
            <div className="space-y-1">
              <Label>{t('modelInspector.importPlan')}</Label>
              {plan.fields.normalizedStage.data.nodes
                .filter((node) => node.model)
                .map((node) => (
                  <p key={node.id}>
                    {node.id} · {node.model?.rootTransformMode} ·{' '}
                    {node.model?.roots?.join(', ') || t('modelInspector.wholeScene')}
                  </p>
                ))}
            </div>
          )}
          <DialogFooter>
            <Button variant="outline" disabled={busy} onClick={() => setOpen(false)}>
              {t('modelInspector.cancel')}
            </Button>
            <Button disabled={busy || !valid} onClick={() => void prepare(false)}>
              {t('modelInspector.reviewImport')}
            </Button>
            <Button disabled={busy || !plan?.ok || !valid} onClick={() => void prepare(true)}>
              {t('modelInspector.importStage')}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </>
  );
}
