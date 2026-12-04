import { useCallback, useMemo, useState } from 'react';
import { useProjectStore } from '@/project/project-store';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { SpatialNodeActions } from './SpatialNodeActions';
import { spatialChildren } from './spatial-record-editing';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import type { AppliedPreviewDocumentResult } from '../../../shared/focused-preview-contracts';
import { FocusedPreviewPlayhead } from './FocusedPreviewPlayhead';
import { CompositionInputControl, type CompositionValue } from './CompositionInputControl';
import { CompositionContractPanel } from './CompositionContractPanel';
import { valueMatches } from './composition-contract-editing';

export function CompositionEditor({ tab }: WorkbenchEditorProps) {
  const id = tab.resource?.entityId ?? '';
  const project = useProjectStore((state) => state.admittedProject);
  const record = project?.compositions[id];
  const [selection, setSelection] = useState<string[] | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [space, setSpace] = useState<'canvas-2d' | 'world-3d'>('canvas-2d');
  const [testInputs, setTestInputs] = useState<Record<string, CompositionValue>>({});
  const [lease, setLease] = useState<PreviewHostLease | null>(null);
  const [proof, setProof] = useState<AppliedPreviewDocumentResult | null>(null);
  const root = useMemo(() => ({ kind: 'composition-preview' as const, recordId: id }), [id]);
  const effectiveTestInputs = useMemo(
    () =>
      Object.fromEntries(
        Object.entries(testInputs).filter(([name, value]) => {
          const declaration = record?.data.inputs?.[name];
          return !!project && !!declaration && valueMatches(declaration, value, project);
        }),
      ),
    [project, record, testInputs],
  );
  const inputs = useMemo(
    () => ({ space, testInputs: effectiveTestInputs, sampleTimeMs: null }),
    [space, effectiveTestInputs],
  );
  const handleApplied = useCallback((result: AppliedPreviewDocumentResult) => {
    if (result.disposition !== 'superseded') {
      setProof(result);
      setError(null);
    }
  }, []);
  if (!record || !project)
    return <p className="p-4 text-sm text-muted-foreground">Composition not found.</p>;
  function renderNodes(nodes: StageNodeData[], parent: string[] = []) {
    return nodes.map((node) => {
      const path = [...parent, node.id];
      const key = JSON.stringify(path);
      return (
        <div key={key}>
          <button
            type="button"
            aria-pressed={key === JSON.stringify(selection)}
            className="block w-full truncate rounded py-1 text-left text-sm hover:bg-muted aria-pressed:bg-accent"
            style={{ paddingLeft: 4 + parent.length * 16 }}
            onClick={() => setSelection(path)}
          >
            {node.id}
            {node.composition ? ` · ${node.composition.$ref.id}` : ''}
          </button>
          {renderNodes(node.children ?? [], path)}
        </div>
      );
    });
  }
  return (
    <div className="flex h-full min-h-0 flex-col">
      <header className="flex items-center justify-between border-b px-3 py-2 text-sm">
        <h2 className="font-medium">{record.label}</h2>
        <select
          aria-label="Preview space"
          value={space}
          onChange={(event) => {
            setProof(null);
            setSpace(event.currentTarget.value as typeof space);
          }}
          className="rounded bg-background px-2 py-1"
        >
          <option value="canvas-2d">Canvas 2D</option>
          <option value="world-3d">World 3D</option>
        </select>
      </header>
      <div className="flex min-h-0 flex-1">
        <aside className="w-48 shrink-0 overflow-auto border-r p-2">
          <SpatialNodeActions
            collection="compositions"
            recordId={id}
            nodes={record.data.nodes}
            selection={
              selection && spatialChildren(record.data.nodes, selection) !== undefined
                ? selection
                : null
            }
            onSelection={setSelection}
            onError={setError}
          />
          {renderNodes(record.data.nodes)}
        </aside>
        <main className="flex min-h-0 min-w-0 flex-1 flex-col">
          <DerivedPreviewPane
            ownerTabId={tab.id}
            previewMode="stage"
            className="min-h-0 flex-1 bg-zinc-950"
            root={root}
            inputs={inputs}
            onLease={setLease}
            onFocusedDocumentApplied={handleApplied}
            onFocusedDocumentFailure={setError}
          />
          <FocusedPreviewPlayhead
            key={id}
            lease={lease}
            generation={
              proof?.recordId === id &&
              proof.kind === 'composition-preview' &&
              proof.sampleGeneration === lease?.committedFocusedResult()?.sampleGeneration
                ? proof.sampleGeneration
                : undefined
            }
            onError={setError}
          />
        </main>
        <aside className="w-64 shrink-0 space-y-3 overflow-auto border-l p-3">
          <CompositionContractPanel
            key={id}
            tabId={tab.id}
            id={id}
            data={record.data}
            project={project}
            selection={selection}
            onError={setError}
          />
          <h2 className="text-xs font-medium">Test inputs</h2>
          {error && (
            <p role="alert" className="text-xs text-destructive">
              {error}
            </p>
          )}
          {Object.entries(record.data.inputs ?? {}).map(([name, declaration]) => (
            <div key={name} className="space-y-1">
              <CompositionInputControl
                name={name}
                declaration={declaration}
                value={effectiveTestInputs[name] ?? declaration.default}
                project={project}
                onValue={(value) => {
                  setProof(null);
                  setTestInputs((previous) => ({ ...previous, [name]: value }));
                }}
              />
              {Object.hasOwn(testInputs, name) && (
                <button
                  type="button"
                  className="text-xs text-muted-foreground"
                  onClick={() => {
                    setProof(null);
                    setTestInputs((previous) => {
                      const next = { ...previous };
                      delete next[name];
                      return next;
                    });
                  }}
                >
                  Reset {declaration.label ?? name}
                </button>
              )}
            </div>
          ))}
        </aside>
      </div>
    </div>
  );
}
