import { useState } from 'react';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import type { StageData, StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { entityIdSchema } from '../../../shared/project-schema/authoring-common';
import {
  commitSpatialNodes,
  editSpatialChildren,
  isOutputCameraAncestor,
  spatialChildren,
  uniqueSpatialId,
} from './spatial-record-editing';

type NodeKind = 'group' | 'image' | 'text' | 'box' | 'plane' | 'composition';

export function SpatialNodeActions({
  collection,
  recordId,
  nodes,
  stage,
  selection,
  onSelection,
  onError,
}: {
  collection: 'stages' | 'compositions';
  recordId: string;
  nodes: StageNodeData[];
  stage?: StageData;
  selection: string[] | null;
  onSelection: (path: string[] | null) => void;
  onError: (message: string | null) => void;
}) {
  const project = useProjectStore((state) => state.admittedProject);
  const failure = useCommandStore((state) => state.nativeMutationFailure);
  const [busy, setBusy] = useState(false);
  const [kind, setKind] = useState<NodeKind>('group');
  const [reference, setReference] = useState('');
  const [nodeId, setNodeId] = useState('');
  const [imageExtent, setImageExtent] = useState('');
  const compositionDependsOnOwner = (id: string, visited = new Set<string>()): boolean => {
    if (id === recordId) return true;
    if (visited.has(id)) return false;
    visited.add(id);
    const visits = (children: StageNodeData[]): boolean =>
      children.some(
        (node) =>
          (node.composition && compositionDependsOnOwner(node.composition.$ref.id, visited)) ||
          visits(node.children ?? []),
      );
    return visits(project?.compositions[id]?.data.nodes ?? []);
  };
  const references =
    kind === 'image'
      ? Object.values(project?.assets ?? {}).filter((record) => record.data.kind === 'image')
      : kind === 'composition'
        ? Object.values(project?.compositions ?? {}).filter(
            (record) => collection !== 'compositions' || !compositionDependsOnOwner(record.id),
          )
        : [];
  const needsReference = kind === 'image' || kind === 'composition';
  const kindItems: { value: NodeKind; label: string }[] = [
    { value: 'group', label: 'Group' },
    { value: 'image', label: 'Image' },
    { value: 'text', label: 'Text' },
    ...(stage?.space !== 'canvas-2d'
      ? [
          { value: 'box' as const, label: 'Box' },
          { value: 'plane' as const, label: 'Plane' },
        ]
      : []),
    { value: 'composition', label: 'Composition instance' },
  ];
  const referenceItems = [
    { value: '__none__', label: `Choose ${kind === 'image' ? 'image' : 'Composition'}` },
    ...references.map((record) => ({ value: record.id, label: record.label || record.id })),
  ];
  const extent = imageExtent.trim() ? Number(imageExtent) : stage?.space === 'world-3d' ? 1 : 256;
  const canAdd =
    !failure &&
    !busy &&
    (!nodeId || entityIdSchema.safeParse(nodeId).success) &&
    (kind !== 'image' || (Number.isFinite(extent) && extent > 0)) &&
    (!needsReference || references.some((record) => record.id === reference));
  const canAddTo = (parent: string[]) => {
    const children = spatialChildren(nodes, parent);
    return canAdd && !!children && !children.some((node) => node.id === nodeId);
  };
  const protectedCamera = !!(stage && selection && isOutputCameraAncestor(stage, selection));
  async function add(parent: string[]) {
    const children = spatialChildren(nodes, parent);
    if (!children || !canAddTo(parent)) return;
    const id =
      nodeId ||
      uniqueSpatialId(
        kind,
        children.map((node) => node.id),
      );
    const node: StageNodeData = { id };
    if (kind === 'image') {
      node.visual = { kind: 'image', image: { $ref: { collection: 'assets', id: reference } } };
      const asset = project?.assets[reference]?.data;
      const metadata = asset?.kind === 'image' ? asset.imageMetadata : null;
      const aspect = metadata ? metadata.width / metadata.height : 1;
      const width = extent * Math.min(1, aspect);
      const height = extent * Math.min(1, 1 / aspect);
      node.bounds = { x: -width / 2, y: -height / 2, width, height };
    }
    if (kind === 'box' || kind === 'plane') node.mesh = { primitive: kind, size: [1, 1, 1] };
    if (kind === 'text')
      node.text = {
        content: { markup: 'plain', source: { kind: 'inline', text: 'Text' } },
        bounds: { x: -128, y: -48, width: 256, height: 96 },
      };
    if (kind === 'composition')
      node.composition = { $ref: { collection: 'compositions', id: reference } };
    setBusy(true);
    onError(null);
    try {
      const result = await commitSpatialNodes(
        collection,
        recordId,
        nodes,
        (latest) => editSpatialChildren(latest, parent, (siblings) => [...siblings, node]),
        'Add spatial node',
      );
      if (result.ok) {
        onSelection([...parent, id]);
        setNodeId('');
      } else onError(result.diagnostics[0]?.message ?? 'Node creation was rejected.');
    } catch (reason) {
      onError(reason instanceof Error ? reason.message : String(reason));
    } finally {
      setBusy(false);
    }
  }
  async function remove() {
    if (!selection || protectedCamera || failure || busy) return;
    const parent = selection.slice(0, -1);
    setBusy(true);
    onError(null);
    try {
      const result = await commitSpatialNodes(
        collection,
        recordId,
        nodes,
        (latest) =>
          editSpatialChildren(latest, parent, (siblings) =>
            siblings.filter((node) => node.id !== selection.at(-1)),
          ),
        'Remove spatial node',
      );
      if (result.ok) onSelection(parent.length ? parent : null);
      else onError(result.diagnostics[0]?.message ?? 'Node removal was rejected.');
    } catch (reason) {
      onError(reason instanceof Error ? reason.message : String(reason));
    } finally {
      setBusy(false);
    }
  }
  return (
    <div className="mb-3 space-y-2 border-b pb-2">
      <Select
        items={kindItems}
        value={kind}
        onValueChange={(value) => {
          setKind(value as NodeKind);
          setReference('');
        }}
      >
        <SelectTrigger aria-label="New node type" className="w-full">
          <SelectValue />
        </SelectTrigger>
        <SelectContent>
          {kindItems.map((item) => (
            <SelectItem key={item.value} value={item.value}>
              {item.label}
            </SelectItem>
          ))}
        </SelectContent>
      </Select>
      <Input
        aria-label="New node ID"
        value={nodeId}
        onChange={(event) => setNodeId(event.target.value)}
        placeholder="Node ID (optional)"
        aria-invalid={!!nodeId && !entityIdSchema.safeParse(nodeId).success}
      />
      {needsReference && (
        <Select
          items={referenceItems}
          value={reference || '__none__'}
          onValueChange={(value) => setReference(String(value))}
        >
          <SelectTrigger
            aria-label={kind === 'image' ? 'Image asset' : 'Composition'}
            className="w-full"
          >
            <SelectValue />
          </SelectTrigger>
          <SelectContent>
            {referenceItems.map((item) => (
              <SelectItem key={item.value} value={item.value}>
                {item.label}
              </SelectItem>
            ))}
          </SelectContent>
        </Select>
      )}
      {kind === 'image' && (
        <Input
          type="number"
          aria-label="Image longest edge"
          min={0.001}
          step="any"
          placeholder={String(extent)}
          value={imageExtent}
          onChange={(event) => setImageExtent(event.target.value)}
        />
      )}
      <div className="flex flex-wrap gap-1">
        <Button size="xs" variant="outline" disabled={!canAddTo([])} onClick={() => void add([])}>
          Add root
        </Button>
        <Button
          size="xs"
          variant="outline"
          disabled={!selection || !canAddTo(selection)}
          onClick={() => selection && void add(selection)}
        >
          Add child
        </Button>
        <Button
          size="xs"
          variant="ghost"
          disabled={!selection || protectedCamera || busy || !!failure}
          onClick={() => void remove()}
        >
          Remove node
        </Button>
      </div>
      {protectedCamera && (
        <p className="text-xs text-muted-foreground">Camera used by an output cannot be removed.</p>
      )}
    </div>
  );
}
