import { describe, expect, it, vi } from 'vite-plus/test';
import { liveFields, liveMember } from '@/editors/stages/inspector/live-fields';

type Light = { kind: 'point'; range?: number } | { kind: 'sky'; color?: string };

function setup(data: Light, { disabled = false, accept = true } = {}) {
  const transientScrub = { previewOps: vi.fn(), cancel: vi.fn(), markCommitted: vi.fn() };
  const onCommit = vi.fn(async (_next: Light | undefined, _patch: Partial<Light>) => accept);
  return {
    live: liveFields<Light>({ path: '/light', data, disabled, transientScrub, onCommit }),
    transientScrub,
    onCommit,
  };
}

describe('live Inspector fields', () => {
  it('previews without saving, then saves the released value once', async () => {
    const { live, transientScrub, onCommit } = setup({ kind: 'point', range: 5 });
    const range = live.field('range', 10);
    expect(range.value).toBe(5);
    range.onScrub?.(7);
    range.onScrub?.(8);
    expect(transientScrub.previewOps).toHaveBeenLastCalledWith([
      { op: 'replace', path: '/light/range', value: 8 },
    ]);
    expect(onCommit).not.toHaveBeenCalled();
    await expect(range.onCommit(8)).resolves.toBe(true);
    expect(onCommit.mock.calls).toEqual([[{ kind: 'point', range: 8 }, { range: 8 }]]);
    expect(transientScrub.markCommitted).toHaveBeenCalledWith(true);
    expect(transientScrub.cancel).not.toHaveBeenCalled();
  });

  it('adds a field that still has its default', () => {
    const { live, transientScrub } = setup({ kind: 'sky' });
    const color = live.field('color', '#ffffff');
    expect(color.value).toBe('#ffffff');
    color.onScrub?.('#ff0000');
    expect(transientScrub.previewOps).toHaveBeenCalledWith([
      { op: 'add', path: '/light/color', value: '#ff0000' },
    ]);
  });

  it('restores the picture when the edit is rejected', async () => {
    const { live, transientScrub } = setup({ kind: 'point' }, { accept: false });
    await expect(live.field('range', 10).onCommit(3)).resolves.toBe(false);
    expect(transientScrub.cancel).toHaveBeenCalledTimes(1);
  });

  it('neither previews nor saves while disabled', async () => {
    const { live, transientScrub, onCommit } = setup({ kind: 'point' }, { disabled: true });
    const range = live.field('range', 10);
    range.onScrub?.(3);
    await expect(range.onCommit(3)).resolves.toBe(false);
    expect(transientScrub.previewOps).not.toHaveBeenCalled();
    expect(onCommit).not.toHaveBeenCalled();
  });

  it('edits one member of a rectangle or vector and keeps the others', async () => {
    const node = { bounds: { x: 1, width: 4 }, scroll: [1, 2] as [number, number] };
    const transientScrub = { previewOps: vi.fn(), cancel: vi.fn(), markCommitted: vi.fn() };
    const onCommit = vi.fn(async () => true);
    const live = liveFields({ path: '', data: node, disabled: false, transientScrub, onCommit });
    const width = liveMember(live.field('bounds', node.bounds), 'width');
    expect(width.value).toBe(4);
    width.onScrub?.(6);
    expect(transientScrub.previewOps).toHaveBeenCalledWith([
      { op: 'replace', path: '/bounds', value: { x: 1, width: 6 } },
    ]);
    await liveMember(live.field('scroll', node.scroll), 1).onCommit(5);
    expect(onCommit).toHaveBeenCalledWith({ ...node, scroll: [1, 5] }, { scroll: [1, 5] });
    expect(node).toEqual({ bounds: { x: 1, width: 4 }, scroll: [1, 2] });
  });
});
