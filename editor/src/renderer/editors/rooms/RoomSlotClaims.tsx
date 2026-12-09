import { useState } from 'react';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { RecursiveConditionEditor } from '@/components/conditions/ConditionEditor';
import { uniqueSpatialId } from '../stages/spatial-record-editing';
import {
  normalizeInlineStage,
  type RoomStageEntry,
  type StageData,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { RoomData } from '../../../shared/project-schema/authoring-rooms';
import { entityIdSchema } from '../../../shared/project-schema/authoring-common';

type Claim = NonNullable<RoomStageEntry['slotClaims']>[number];

/** The selected mount owns the claim, not the shared Stage definition. */
export function RoomSlotClaims({
  project,
  roomId,
  data,
  mount,
  disabled,
  commit,
}: {
  project: AuthoringProject;
  roomId: string;
  data: RoomData;
  mount: RoomStageEntry;
  disabled: boolean;
  commit: (mount: RoomStageEntry, label: string) => void;
}) {
  const [nodeChoice, setNodeChoice] = useState('');
  const [instanceChoice, setInstanceChoice] = useState<Record<string, string>>({});
  let stage: StageData | undefined;
  try {
    stage =
      'inline' in mount
        ? normalizeInlineStage(mount.inline)
        : project.stages[mount.stage.$ref.id]?.data;
  } catch {
    return (
      <p role="alert" className="text-xs text-destructive">
        Repair the inline Stage before editing its mount claims.
      </p>
    );
  }
  const nodes: { path: string[]; node: StageNodeData }[] = [];
  function visit(children: StageNodeData[], parent: string[]) {
    for (const node of children) {
      if (node.composition) continue;
      const path = [...parent, node.id];
      nodes.push({ path, node });
      visit(node.children ?? [], path);
    }
  }
  visit(stage?.nodes ?? [], []);
  const claims = mount.slotClaims ?? [];
  const allClaims = (data.stages ?? []).flatMap((item) => item.slotClaims ?? []);
  const candidates =
    stage?.space === 'canvas-2d'
      ? nodes.filter(
          ({ path, node }) =>
            node.bounds &&
            !claims.some((claim) => JSON.stringify(claim.node) === JSON.stringify(path)),
        )
      : [];
  const candidate = candidates.find(({ path }) => JSON.stringify(path) === nodeChoice);
  const cameraIds = [
    ...new Set(nodes.filter(({ node }) => node.camera).map(({ node }) => node.id)),
  ];
  const instances = Object.entries(project.interactableInstances).filter(
    ([, instance]) =>
      instance.location.kind === 'room' && instance.location.room.$ref.id === roomId,
  );
  const updateClaims = (next: Claim[], label: string) =>
    commit({ ...mount, slotClaims: next }, label);
  const updateClaim = (id: string, patch: Partial<Claim>, label: string) =>
    updateClaims(
      claims.map((claim) => (claim.placementId === id ? { ...claim, ...patch } : claim)),
      label,
    );
  return (
    <div className="space-y-3 rounded-md bg-muted/20 p-2">
      <Label>Selected mount camera</Label>
      <select
        aria-label="Mount camera"
        className="w-full rounded border bg-background p-1 text-sm"
        disabled={disabled}
        value={mount.camera ?? ''}
        onChange={(event) => {
          const { camera: _previous, ...rest } = mount;
          commit(
            event.currentTarget.value ? { ...rest, camera: event.currentTarget.value } : rest,
            'Set Room mount camera',
          );
        }}
      >
        <option value="">Stage default</option>
        {cameraIds.map((id) => (
          <option key={id} value={id}>
            {id}
          </option>
        ))}
      </select>
      <div className="space-y-2">
        <Label>Slot claims</Label>
        <p className="text-xs text-muted-foreground">
          Claim a bounded Canvas node for Room-local Interactable occurrences.
        </p>
        {claims.map((claim) => (
          <div key={claim.placementId} className="space-y-2 rounded border p-2">
            <div className="flex items-center justify-between gap-2">
              <span className="text-xs font-medium">
                {claim.placementId} · {claim.node.join('/')}
              </span>
              <Button
                variant="ghost"
                size="sm"
                disabled={disabled || !!claim.occupants?.length}
                aria-label={`Remove slot claim ${claim.placementId}`}
                onClick={() =>
                  updateClaims(
                    claims.filter((item) => item !== claim),
                    'Remove Room slot claim',
                  )
                }
              >
                Remove
              </Button>
            </div>
            <Label>Slot group</Label>
            <Input
              key={claim.group ?? ''}
              aria-label={`Slot group for ${claim.placementId}`}
              defaultValue={claim.group ?? ''}
              disabled={disabled}
              onBlur={(event) => {
                const group = event.currentTarget.value.trim();
                if (group === (claim.group ?? '')) return;
                if (group && !entityIdSchema.safeParse(group).success) {
                  event.currentTarget.value = claim.group ?? '';
                  return;
                }
                updateClaims(
                  claims.map((item) => {
                    if (item !== claim) return item;
                    const { group: _old, ...rest } = item;
                    return group ? { ...rest, group } : rest;
                  }),
                  'Set Room slot group',
                );
              }}
            />
            {(claim.occupants ?? []).map((occupant) => (
              <div key={occupant.id} className="space-y-1">
                <div className="flex items-center gap-2">
                  <span className="flex-1 text-xs">
                    {occupant.id} · {occupant.interactable.$ref.id}
                  </span>
                  <label className="flex items-center gap-1 text-xs">
                    <input
                      type="checkbox"
                      disabled={disabled}
                      checked={occupant.visible !== false}
                      onChange={(event) =>
                        updateClaim(
                          claim.placementId,
                          {
                            occupants: claim.occupants!.map((item) =>
                              item.id === occupant.id
                                ? { ...item, visible: event.currentTarget.checked }
                                : item,
                            ),
                          },
                          'Set Room slot occupant visibility',
                        )
                      }
                    />{' '}
                    Visible
                  </label>
                  <Button
                    variant="ghost"
                    size="sm"
                    disabled={disabled}
                    aria-label={`Remove occurrence ${occupant.id}`}
                    onClick={() =>
                      updateClaim(
                        claim.placementId,
                        {
                          occupants: claim.occupants!.filter((item) => item.id !== occupant.id),
                        },
                        'Remove Room slot occupant',
                      )
                    }
                  >
                    Remove
                  </Button>
                </div>
                <RecursiveConditionEditor
                  value={occupant.condition}
                  project={project}
                  scope={{ currentRoom: true }}
                  onChange={(condition) => {
                    if (!disabled)
                      updateClaim(
                        claim.placementId,
                        {
                          occupants: claim.occupants!.map((item) =>
                            item.id === occupant.id ? { ...item, condition } : item,
                          ),
                        },
                        'Set Room slot occupant condition',
                      );
                  }}
                />
              </div>
            ))}
            <div className="flex gap-2">
              <select
                className="min-w-0 flex-1 rounded border bg-background p-1 text-sm"
                aria-label={`Instance for slot ${claim.placementId}`}
                disabled={disabled}
                value={instanceChoice[claim.placementId] ?? ''}
                onChange={(event) =>
                  setInstanceChoice((prev) => ({
                    ...prev,
                    [claim.placementId]: event.currentTarget.value,
                  }))
                }
              >
                <option value="">Choose Room Instance</option>
                {instances.map(([id, item]) => (
                  <option key={id} value={id}>
                    {item.editorLabel ?? id}
                  </option>
                ))}
              </select>
              <Button
                size="sm"
                disabled={
                  disabled || !instances.some(([id]) => id === instanceChoice[claim.placementId])
                }
                aria-label={`Add occupant to ${claim.placementId}`}
                onClick={() => {
                  const id = instanceChoice[claim.placementId]!;
                  updateClaim(
                    claim.placementId,
                    {
                      occupants: [
                        ...(claim.occupants ?? []),
                        {
                          id: uniqueSpatialId(
                            id,
                            allClaims.flatMap((item) =>
                              (item.occupants ?? []).map((occupant) => occupant.id),
                            ),
                          ),
                          interactable: { $ref: { registry: 'interactableInstances', id } },
                          condition: { kind: 'always' },
                          visible: true,
                        },
                      ],
                    },
                    'Add Room slot occupant',
                  );
                }}
              >
                Add occupant
              </Button>
            </div>
          </div>
        ))}
        <div className="flex gap-2">
          <select
            className="min-w-0 flex-1 rounded border bg-background p-1 text-sm"
            aria-label="Node to claim as slot"
            disabled={disabled}
            value={nodeChoice}
            onChange={(event) => setNodeChoice(event.currentTarget.value)}
          >
            <option value="">Choose bounded node</option>
            {candidates.map(({ path }) => (
              <option key={JSON.stringify(path)} value={JSON.stringify(path)}>
                {path.join('/')}
              </option>
            ))}
          </select>
          <Button
            size="sm"
            disabled={disabled || !candidate}
            onClick={() => {
              if (!candidate) return;
              updateClaims(
                [
                  ...claims,
                  {
                    node: candidate.path,
                    placementId: uniqueSpatialId(
                      candidate.node.id,
                      allClaims.map((claim) => claim.placementId),
                    ),
                  },
                ],
                'Add Room slot claim',
              );
              setNodeChoice('');
            }}
          >
            Claim slot
          </Button>
        </div>
      </div>
    </div>
  );
}
