import { describe, expect, it } from 'vite-plus/test';
import { applyJsonPatch } from '@/project/json-patch';

describe('json patch helpers', () => {
  it('shares untouched records and freezes only new objects with canonical touched paths', () => {
    const sibling = { data: { label: 'sibling' } };
    const assets = { image: { data: {} } };
    const document = { rooms: { 'a/b': { data: { nodes: [] } }, sibling }, assets };
    const value = { transform: { x: 1 } };
    const applied = applyJsonPatch(document, [
      { op: 'add', path: '/rooms/a~1b/data/nodes/-', value },
    ]);
    const next = applied.document as typeof document;
    expect(next.assets).toBe(assets);
    expect(next.rooms.sibling).toBe(sibling);
    expect(next.rooms['a/b']).not.toBe(document.rooms['a/b']);
    expect(Object.isFrozen(next)).toBe(true);
    expect(Object.isFrozen(next.rooms)).toBe(true);
    expect(Object.isFrozen(next.rooms['a/b'].data.nodes)).toBe(true);
    expect(Object.isFrozen(next.rooms['a/b'].data.nodes[0])).toBe(true);
    expect(Object.isFrozen(sibling)).toBe(false);
    expect(Object.isFrozen(value)).toBe(false);
    expect(applied.touchedPaths).toEqual(['/rooms/a~1b/data/nodes']);
    expect(applied.inversePatches).toEqual([{ op: 'remove', path: '/rooms/a~1b/data/nodes/0' }]);
    expect(applyJsonPatch(next, applied.inversePatches).document).toEqual(document);
  });
  it('applies and inverts object replacements without mutating input', () => {
    const document = { room: { foyer: ['foyer', 'old'] } };
    const applied = applyJsonPatch(document, [
      { op: 'replace', path: '/room/foyer/1', value: 'new' },
    ]);

    expect(document.room.foyer[1]).toBe('old');
    expect(applied.document).toEqual({ room: { foyer: ['foyer', 'new'] } });
    expect(applyJsonPatch(applied.document, applied.inversePatches).document).toEqual(document);
  });

  it('adds and removes object children', () => {
    const applied = applyJsonPatch({ room: {} }, [
      { op: 'add', path: '/room/foyer', value: ['foyer'] },
    ]);
    expect(applied.document).toEqual({ room: { foyer: ['foyer'] } });
    expect(applyJsonPatch(applied.document, applied.inversePatches).document).toEqual({ room: {} });
  });

  it('rejects adding an object key that already exists even when the value matches', () => {
    expect(() =>
      applyJsonPatch({ editor: { recordMetadata: { traits: { inspectable: { tags: [] } } } } }, [
        {
          op: 'add',
          path: '/editor/recordMetadata/traits/inspectable',
          value: { tags: [] },
        },
      ]),
    ).toThrow(
      'Object key already exists for add operation: /editor/recordMetadata/traits/inspectable',
    );
  });
});
