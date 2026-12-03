import { describe, expect, it } from 'vite-plus/test';
import { StageInputHandoff } from '@/preview/stage-input-handoff';
import type { StageViewportEditConfig, StageViewportInput } from '../../shared/preview-protocol';

const before: StageViewportEditConfig = {
  configurationId: 'first',
  routeId: 'lease',
  projectInstanceId: 'project',
  recordId: 'stage',
  revision: 'r1',
  nodePath: ['node'],
  tool: 'move',
  axis: 'free',
};
const after = { ...before, configurationId: 'second', revision: 'r2' };
function input(kind: 'down' | 'move' | 'up', x: number): StageViewportInput {
  return {
    configurationId: before.configurationId,
    routeId: before.routeId,
    kind,
    point: [x, 0.5],
    pointerId: 1,
    button: 0,
    buttons: kind === 'up' ? 0 : 1,
    shiftKey: false,
  };
}

describe('Stage input handoff', () => {
  it('retains a complete second gesture and coalesces intermediate motion', () => {
    const handoff = new StageInputHandoff();
    handoff.wait(before, 'released');
    for (const message of [
      input('down', 0.1),
      input('move', 0.2),
      input('move', 0.3),
      input('up', 0.4),
    ])
      expect(handoff.hold(message)).toBe(true);
    expect(handoff.resume(after, true)).toEqual(
      [input('down', 0.1), input('move', 0.3), input('up', 0.4)].map((message) => ({
        ...message,
        configurationId: 'second',
      })),
    );
    expect(handoff.hold(input('down', 0.1))).toBe(false);
  });
  it('does not replay across failed publication, tool changes, lease changes or cancellation', () => {
    const handoff = new StageInputHandoff();
    for (const [next, allowed] of [
      [after, false],
      [{ ...after, tool: 'rotate' }, true],
      [{ ...after, routeId: 'other' }, true],
    ] as const) {
      handoff.wait(before, 'released');
      handoff.hold(input('down', 0.1));
      expect(handoff.resume(next, allowed)).toEqual([]);
    }
    handoff.wait(before, 'released');
    handoff.hold(input('down', 0.1));
    handoff.hold({
      kind: 'cancel',
      configurationId: before.configurationId,
      routeId: before.routeId,
    });
    expect(handoff.resume(after, true)).toEqual([]);
  });

  it('retires only the rejected release, never a later gesture', () => {
    const handoff = new StageInputHandoff();
    handoff.wait(before, 'rejected');
    expect(handoff.hold(input('down', 0.1))).toBe(true);
    handoff.discard(before.configurationId, 'rejected');
    expect(handoff.hold(input('down', 0.1))).toBe(false);
    handoff.wait(before, 'later');
    handoff.discard(before.configurationId, 'rejected');
    expect(handoff.hold(input('down', 0.1))).toBe(true);
  });
});
