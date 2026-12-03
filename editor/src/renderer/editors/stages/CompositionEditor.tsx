import { useState } from 'react';
import { useProjectStore } from '@/project/project-store';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { SpatialNodeActions } from './SpatialNodeActions';
import { spatialChildren } from './spatial-record-editing';

export function CompositionEditor({ tab }: WorkbenchEditorProps) {
  const id = tab.resource?.entityId ?? '';
  const record = useProjectStore((state) => state.admittedProject?.compositions[id]);
  const [selection, setSelection] = useState<string[] | null>(null);
  const [error, setError] = useState<string | null>(null);
  if (!record) return <p className="p-4 text-sm text-muted-foreground">Composition not found.</p>;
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
    <div className="h-full overflow-auto p-4">
      <h2 className="mb-1 text-lg font-semibold">{record.label}</h2>
      <p className="mb-4 text-sm text-muted-foreground">
        Reusable node subtree. Preview mounted instances in a Stage; instance overrides and
        dedicated Composition preview are planned for Phase 2.
      </p>
      <div className="max-w-md">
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
        {error && (
          <p role="alert" className="text-sm text-destructive">
            {error}
          </p>
        )}
        {renderNodes(record.data.nodes)}
      </div>
    </div>
  );
}
