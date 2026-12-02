import { useMemo, useState } from 'react';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import { useProjectStore } from '@/project/project-store';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';

interface Layer {
  key: string;
  node: StageNodeData;
  depth: number;
  compositionId?: string;
}

export function StageEditor({ tab }: WorkbenchEditorProps) {
  const project = useProjectStore((state) => state.admittedProject);
  const stageId = tab.resource?.entityId ?? '';
  const stage = project?.stages[stageId];
  const [selectedKey, setSelectedKey] = useState<string>();
  const root = useMemo(() => ({ kind: 'stage-preview' as const, recordId: stageId }), [stageId]);
  const inputs = useMemo(() => ({ sampleTimeMs: null }), []);
  const layers = useMemo(() => {
    const result: Layer[] = [];
    function visit(nodes: StageNodeData[], path: string[], depth: number, stack: string[]) {
      for (const node of nodes) {
        const nextPath = [...path, node.id];
        result.push({ key: JSON.stringify(nextPath), node, depth, compositionId: stack.at(-1) });
        visit(node.children ?? [], nextPath, depth + 1, stack);
        const compositionId = node.composition?.$ref.id;
        if (!compositionId || stack.includes(compositionId)) continue;
        const composition = project?.compositions[compositionId];
        if (composition)
          visit(composition.data.nodes, [...nextPath, `composition:${compositionId}`], depth + 1, [
            ...stack,
            compositionId,
          ]);
      }
    }
    visit(stage?.data.nodes ?? [], [], 0, []);
    return result;
  }, [project, stage]);
  const selection = layers.find((layer) => layer.key === selectedKey);
  if (!stage) return <div className="p-4 text-sm text-muted-foreground">Stage not found.</div>;
  return (
    <div className="flex h-full min-h-0 flex-col">
      <header className="flex items-center justify-between border-b px-3 py-2 text-sm">
        <span className="font-medium">{stage.label}</span>
        <span className="text-xs text-muted-foreground">{stage.data.space} · Preview</span>
      </header>
      <div className="flex min-h-0 flex-1">
        <aside className="w-48 shrink-0 overflow-auto border-r p-2">
          <h2 className="mb-2 px-1 text-xs font-medium text-muted-foreground">Layers</h2>
          {layers.map((layer) => (
            <button
              key={layer.key}
              type="button"
              aria-pressed={layer.key === selectedKey}
              className="block w-full truncate rounded py-1 text-left text-xs hover:bg-muted aria-pressed:bg-accent"
              style={{ paddingLeft: `${4 + layer.depth * 12}px` }}
              onClick={() => setSelectedKey(layer.key)}
            >
              {layer.node.id}
              {layer.compositionId ? ' (read-only)' : ''}
            </button>
          ))}
        </aside>
        <main className="min-w-0 flex-1">
          <DerivedPreviewPane ownerTabId={tab.id} previewMode="stage" root={root} inputs={inputs} />
        </main>
        <aside className="w-56 shrink-0 overflow-auto border-l p-3 text-xs">
          <h2 className="mb-2 font-medium">Inspector</h2>
          {selection ? (
            <>
              <div className="mb-2 font-medium">{selection.node.id}</div>
              {selection.compositionId && (
                <p className="mb-2 text-muted-foreground">
                  Composition: {selection.compositionId} (read-only)
                </p>
              )}
              <dl className="grid grid-cols-[auto_1fr] gap-2">
                <dt>Position</dt>
                <dd>{(selection.node.transform?.position ?? [0, 0, 0]).join(', ')}</dd>
                <dt>Rotation</dt>
                <dd>{(selection.node.transform?.rotationDeg ?? [0, 0, 0]).join(', ')}</dd>
                <dt>Scale</dt>
                <dd>{(selection.node.transform?.scale ?? [1, 1, 1]).join(', ')}</dd>
              </dl>
            </>
          ) : (
            <p className="text-muted-foreground">Select a node in Layers.</p>
          )}
        </aside>
      </div>
    </div>
  );
}
