import { describe, expect, it } from 'vite-plus/test';
import {
  attachmentViolations,
  availableStageNodeAttachments,
} from '../../shared/project-schema/stage-node-attachments';

describe('Stage Node attachment registry', () => {
  it('excludes every pair of primary drawables', () => {
    const fields = ['visual', 'mesh', 'model', 'text'];
    for (const [i, a] of fields.entries()) {
      for (const b of fields.slice(i + 1)) {
        expect(attachmentViolations('world-3d', { [a]: {}, [b]: {} })).toEqual([a, b]);
      }
    }
  });

  it('preserves the intentional overlay and plane pairings', () => {
    expect(attachmentViolations('canvas-2d', { visualColor: '#fff', canvasLayout: {} })).toEqual(
      [],
    );
    expect(
      attachmentViolations('world-3d', { mesh: { primitive: 'plane' }, layoutSurface: {} }),
    ).toEqual([]);
    expect(
      attachmentViolations('world-3d', { mesh: { primitive: 'box' }, layoutSurface: {} }),
    ).toContain('layoutSurface');
  });

  it('excludes drawables from composition mounts even without a known space', () => {
    expect(attachmentViolations(undefined, { composition: {}, text: {} })).toContain('composition');
    expect(
      attachmentViolations(undefined, { composition: {}, controller: {}, motion: {} }),
    ).toEqual([]);
  });

  it('limits a Layout Surface to one rectangular Input Region', () => {
    const node = {
      mesh: { primitive: 'plane' },
      layoutSurface: {},
      inputRegions: [{ shape: 'rect' }],
    };
    expect(attachmentViolations('world-3d', node)).toEqual([]);
    const { common, advanced } = availableStageNodeAttachments('world-3d', node);
    expect([...common, ...advanced]).not.toContain('inputRegions');
    expect(
      attachmentViolations('world-3d', {
        ...node,
        inputRegions: [...node.inputRegions, ...node.inputRegions],
      }),
    ).toContain('layoutSurface');
  });

  it('omits conflicting and cross-space additions', () => {
    const { common, advanced } = availableStageNodeAttachments('canvas-2d', {
      visualColor: '#fff',
    });
    expect([...common, ...advanced]).not.toContain('mesh');
    expect([...common, ...advanced]).not.toContain('text');
    expect([...common, ...advanced]).toContain('canvasLayout');
  });
});
