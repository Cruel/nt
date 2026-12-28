import { describe, expect, it } from 'vite-plus/test';
import { isPreviewToEditorMessage } from '../../shared/preview-protocol';

const envelope = {
  version: 1,
  routeId: 'lease',
  configurationId: 'config',
};
const drag = { ...envelope, type: 'stage-viewport-drag', dragId: 'gesture' };

describe('Canvas viewport marquee and resize wire boundary', () => {
  it('requires a finite revision-bound Canvas drop and a supported record reference', () => {
    const event = {
      ...envelope,
      type: 'stage-viewport-drop',
      revision: 'sha256:' + 'a'.repeat(64),
      record: { projectInstanceId: 'project', collection: 'assets', id: 'sprite' },
      point: [12, -34],
    };
    expect(isPreviewToEditorMessage(event)).toBe(true);
    expect(isPreviewToEditorMessage({ ...event, revision: 'stale' })).toBe(false);
    expect(isPreviewToEditorMessage({ ...event, point: [Infinity, 1] })).toBe(false);
    expect(
      isPreviewToEditorMessage({ ...event, record: { ...event.record, collection: 'rooms' } }),
    ).toBe(false);
  });
  it('admits ordered unique occurrence paths, including inspect-only children', () => {
    const selection = {
      ...envelope,
      type: 'stage-viewport-selection',
      selectionPath: ['instance', 'composition:', 'leaf'],
      selectionPaths: [['sprite'], ['instance', 'composition:', 'leaf']],
    };
    expect(isPreviewToEditorMessage(selection)).toBe(true);
    expect(
      isPreviewToEditorMessage({ ...selection, selectionPaths: [['sprite'], ['sprite']] }),
    ).toBe(false);
    expect(isPreviewToEditorMessage({ ...selection, selectionPaths: [['../sprite']] })).toBe(false);
    expect(isPreviewToEditorMessage({ ...selection, selectionPath: ['sprite'] })).toBe(false);
  });

  it('admits one group release with distinct direct edits of the same operation', () => {
    const first = { nodePath: ['parent', 'sprite'], transform: { position: [1, 2, 0] } };
    const second = { nodePath: ['other'], transform: { position: [5, 6, 0] } };
    expect(
      isPreviewToEditorMessage({
        ...drag,
        phase: 'begin',
        intentKind: 'group',
        nodePaths: [first.nodePath, second.nodePath],
      }),
    ).toBe(true);
    const event = {
      ...drag,
      phase: 'release',
      intent: { kind: 'group', transforms: [first, second] },
    };
    expect(isPreviewToEditorMessage(event)).toBe(true);
    for (const channel of ['rotationDeg', 'scale'] as const) {
      const transforms = [first, second].map((entry) => ({
        ...entry,
        transform: { ...entry.transform, [channel]: [1, 2, -3] },
      }));
      expect(isPreviewToEditorMessage({ ...event, intent: { kind: 'group', transforms } })).toBe(
        true,
      );
      expect(
        isPreviewToEditorMessage({
          ...event,
          intent: { kind: 'group', transforms: [first, transforms[1]] },
        }),
      ).toBe(false);
    }
    for (const transforms of [
      [first, first],
      [first, { ...second, nodePath: ['instance', 'composition:', 'leaf'] }],
      [first, { ...second, transform: { position: [Infinity, 2, 0] } }],
      [first, { ...second, transform: { scale: [1, 2, 3] } }],
      [first, { ...second, transform: { position: [1, 2, 0], pivot: [1, 2, 0] } }],
    ]) {
      expect(isPreviewToEditorMessage({ ...event, intent: { kind: 'group', transforms } })).toBe(
        false,
      );
    }
  });

  it('rejects nonfinite or nonpositive bounds and ambiguous payloads', () => {
    const bounds = { x: -10, y: 2, width: 40, height: 30 };
    const release = { ...drag, phase: 'release', intent: { kind: 'bounds', bounds } };
    expect(isPreviewToEditorMessage(release)).toBe(true);
    expect(isPreviewToEditorMessage({ ...release, position: [0, 0, 0] })).toBe(false);
    for (const bad of [
      { ...bounds, width: 0 },
      { ...bounds, height: -1 },
      { ...bounds, x: NaN },
    ]) {
      expect(
        isPreviewToEditorMessage({ ...release, intent: { kind: 'bounds', bounds: bad } }),
      ).toBe(false);
    }
  });

  it('admits only finite, positive attachment-local resize geometry', () => {
    const box = { kind: 'input-box', regionId: 'box', minimum: [-1, -2, -3], maximum: [1, 2, 3] };
    const release = { ...drag, phase: 'release' };
    const intent = (geometry: unknown) => ({
      ...release,
      intent: { kind: 'attachment', geometry },
    });
    expect(
      isPreviewToEditorMessage({
        ...drag,
        phase: 'begin',
        intentKind: 'attachment',
        nodePath: ['node'],
      }),
    ).toBe(true);
    expect(isPreviewToEditorMessage(intent(box))).toBe(true);
    expect(
      isPreviewToEditorMessage(
        intent({ kind: 'drop-plane', bounds: { x: -1, y: -2, width: 2, height: 4 } }),
      ),
    ).toBe(true);
    for (const bad of [
      { ...box, regionId: '9-box' },
      { ...box, regionId: '../box' },
      { ...box, maximum: [1, 2, -3] },
      { ...box, minimum: [Infinity, -2, -3] },
      { ...box, position: [0, 0, 0] },
      { kind: 'drop-plane', bounds: { x: 0, y: 0, width: 0, height: 1 } },
    ])
      expect(isPreviewToEditorMessage(intent(bad))).toBe(false);
  });

  it('admits only finite mask and deformation stage-parameter intents', () => {
    const release = { ...drag, phase: 'release' };
    expect(
      isPreviewToEditorMessage({
        ...drag,
        phase: 'begin',
        intentKind: 'stage-parameter',
        nodePath: ['sprite'],
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        ...release,
        intent: {
          kind: 'stage-parameter',
          parameters: { 'compositing.mask.offset': [0.25, -0.5] },
        },
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        ...release,
        intent: {
          kind: 'stage-parameter',
          parameters: { 'deformation.weightedTransform.r.rotation': 30 },
        },
      }),
    ).toBe(true);
    for (const bad of [
      {},
      { 'transform.position': [1, 2] },
      { 'compositing.mask.offset': [NaN, 0] },
      { 'compositing.mask.rotation': Infinity },
      { 'deformation.bend.pivot': [0.5, 0.5, 0] },
    ])
      expect(
        isPreviewToEditorMessage({
          ...release,
          intent: { kind: 'stage-parameter', parameters: bad },
        }),
      ).toBe(false);
  });
});
