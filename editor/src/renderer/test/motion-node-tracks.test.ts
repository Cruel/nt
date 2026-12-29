import { describe, expect, it } from 'vite-plus/test';
import {
  changeInlineEntries,
  copyNodeTracks,
  removeNodeTracks,
} from '@/editors/stages/motion-node-tracks';
import { normalizeTrack, type InlineTrack } from '@/editors/stages/motion-track-editing';
import { duplicateNodeInTree } from '@/editors/stages/stage-tree-refactoring';
import type { StageNodeData } from '../../shared/project-schema/authoring-spatial';

const lane = (target: string[], durationMs = 1000) => ({
  type: 'keyframes' as const,
  durationMs,
  target,
  property: 'position' as const,
  frames: [{ timeMs: 0, value: [1, 2, 3] as [number, number, number] }],
});
const track = (id: string, root: InlineTrack['root']): InlineTrack =>
  normalizeTrack({ id, durationMs: root.durationMs, root });
const plays = (id: string, extra = {}) => ({
  id,
  track: { kind: 'inline' as const, id },
  ...extra,
});

describe('inline tracks that follow their Nodes', () => {
  const nodes: StageNodeData[] = [
    {
      id: 'host',
      motion: [plays('shared', { playbackRate: 2 })],
      bindings: { 'motion.shared.enabled': 'On' },
    },
    {
      id: 'lamp',
      motion: [
        plays('glow'),
        plays('elsewhere'),
        {
          id: 'sway',
          track: { kind: 'record', track: { $ref: { collection: 'motion-tracks', id: 'sway' } } },
        },
      ],
      children: [{ id: 'bulb' }],
    },
  ];
  const tracks = [
    track('glow', lane(['lamp', 'bulb'])),
    track('shared', {
      type: 'parallel',
      durationMs: 1000,
      children: [lane(['host']), lane(['lamp'])],
    }),
    track('elsewhere', lane(['host'])),
  ];

  it('copies only the lanes of a duplicated Node, and plays each copy once', () => {
    const result = duplicateNodeInTree(nodes, ['lamp'], tracks);
    expect(result.nodes[1]).toEqual(nodes[1]);
    expect(result.motionTracks!.slice(0, 3)).toEqual(tracks);
    expect(result.motionTracks!.slice(3)).toMatchObject([
      { id: 'glow-2', root: { target: ['lamp-2', 'bulb-2'] } },
      { id: 'shared-2', root: { children: [{ target: ['lamp-2'] }] } },
    ]);
    expect(result.motionTracks![4]!.root).toHaveProperty('children.length', 1);
    expect(result.nodes[2]).toMatchObject({
      id: 'lamp-2',
      motion: [
        { id: 'glow', track: { id: 'glow-2' } },
        { id: 'sway', track: { kind: 'record' } },
        { id: 'shared', track: { id: 'shared-2' }, playbackRate: 2 },
      ],
      bindings: { 'motion.shared.enabled': 'On' },
    });
  });

  it('refuses a copy that has no room for an entry', () => {
    const full: StageNodeData = {
      id: 'lamp',
      motion: Array.from({ length: 8 }, (_, index) => ({
        ...nodes[1]!.motion![2]!,
        id: `e${index}`,
      })),
    };
    expect(() =>
      copyNodeTracks([nodes[0]!, full], { ...full, id: 'lamp-2' }, tracks, [
        { oldPath: ['lamp'], newPath: ['lamp-2'] },
      ]),
    ).toThrow('at most 8');
  });

  it('removes the lanes and emptied tracks of a deleted Node', () => {
    expect(removeNodeTracks([nodes[0]!], tracks, [['lamp']])).toMatchObject({
      nodes: [nodes[0]],
      motionTracks: [{ id: 'shared', root: { children: [{ target: ['host'] }] } }, tracks[2]],
    });
    const last = removeNodeTracks([nodes[1]!], [tracks[2]!], [['host']]);
    expect(last.motionTracks).toBeUndefined();
    expect(last.nodes[0]!.motion!.map((entry) => entry.id)).toEqual(['glow', 'sway']);
  });

  it('keeps the times of the lanes that stay', () => {
    const [a, b, gone] = [['a'], ['b'], ['gone']];
    const reduced = (root: InlineTrack['root']) =>
      removeNodeTracks([], [track('t', root)], [gone!]).motionTracks![0]!;
    const sequence = reduced({
      type: 'sequence',
      durationMs: 5000,
      children: [lane(gone!), lane(a!), lane(gone!), lane(b!), lane(gone!)],
    });
    expect(sequence).toMatchObject({
      durationMs: 5000,
      root: {
        children: [
          { type: 'parallel', durationMs: 3000, children: [{ frames: [{ timeMs: 1000 }] }] },
          { target: ['b'], frames: [{ timeMs: 0 }] },
        ],
      },
    });
    const stagger = reduced({
      type: 'stagger',
      durationMs: 2000,
      stepMs: 500,
      targets: [a!, gone!, b!],
      children: [lane(a!)],
    });
    expect(stagger).toMatchObject({
      durationMs: 2000,
      root: {
        type: 'parallel',
        children: [
          { target: ['a'], frames: [{ timeMs: 0 }] },
          { target: ['b'], frames: [{ timeMs: 1000 }] },
        ],
      },
    });
  });

  it('renames or removes the entries of an inline track with their bindings', () => {
    const changed = changeInlineEntries(
      nodes,
      new Map([
        ['glow', 'shine'],
        ['shared', null],
      ]),
    );
    expect(changed[0]).toEqual({ id: 'host' });
    expect(changed[1]!.motion![0]).toEqual({ id: 'glow', track: { kind: 'inline', id: 'shine' } });
  });
});
