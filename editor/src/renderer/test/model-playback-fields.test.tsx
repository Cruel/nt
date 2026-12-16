import { expect, it, vi } from 'vite-plus/test';
import { fireEvent, render, screen, within } from '@testing-library/react';
import {
  ModelPlaybackFields,
  replaceModelPlayback,
  type ModelPlaybackFieldsValue,
} from '@/editors/ModelPlaybackFields';

it('buffers layer, crossfade, morph and visibility edits until validated Apply', () => {
  const value: ModelPlaybackFieldsValue = {
    owner: 'active-room',
    target: { slotId: 'world', address: { compositionInstances: [], terminal: ['model'] } },
    action: 'play',
    clip: 'open',
  };
  const onCommit = vi.fn();
  const change = (label: string, value: string) =>
    fireEvent.change(screen.getByLabelText(label, { exact: true }), { target: { value } });
  const apply = () => fireEvent.click(screen.getByRole('button', { name: 'Apply Model playback' }));
  render(<ModelPlaybackFields value={value} onCommit={onCommit} />);
  change('Animation layer', '3');
  change('Blend mode', 'additive');
  change('Layer weight', '0.5');
  change('Subtree mask (comma-separated)', 'arm, hand');
  change('Crossfade (ms)', '250');
  expect(onCommit).not.toHaveBeenCalled();
  change('Layer weight', '2');
  apply();
  expect(onCommit).not.toHaveBeenCalled();
  change('Layer weight', '0.5');
  apply();
  expect(onCommit).toHaveBeenCalledTimes(1);
  expect(onCommit.mock.calls[0]![0]).toMatchObject({
    ...value,
    layer: 3,
    mode: 'additive',
    weight: 0.5,
    mask: ['arm', 'hand'],
    fadeMs: 250,
  });
  change('Action', 'set-morph-weight');
  change('Morph binding or name', 'smile');
  change('Morph weight', '0.75');
  expect(onCommit).toHaveBeenCalledTimes(1);
  apply();
  expect(onCommit.mock.calls[1]![0]).toEqual({
    owner: value.owner,
    target: value.target,
    action: 'set-morph-weight',
    morphTarget: 'smile',
    morphWeight: 0.75,
  });
  change('Action', 'set-node-visibility');
  change('Model Node binding or name', 'door');
  fireEvent.click(screen.getByLabelText('Visible', { exact: true }));
  expect(onCommit).toHaveBeenCalledTimes(2);
  apply();
  expect(onCommit.mock.calls[2]![0]).toEqual({
    owner: value.owner,
    target: value.target,
    action: 'set-node-visibility',
    node: 'door',
    visible: false,
  });
  expect(onCommit).toHaveBeenCalledTimes(3);
});

it('edits humanoid intents and drops stale action fields while preserving cue identity', () => {
  const value: ModelPlaybackFieldsValue = {
    owner: 'active-room',
    target: { slotId: 'world', address: { compositionInstances: [], terminal: ['avatar'] } },
    action: 'play',
    clip: 'dance',
    clipAsset: { $ref: { collection: 'assets', id: 'dance-library' } },
    layer: 2,
  };
  const onCommit = vi.fn();
  render(<ModelPlaybackFields value={value} onCommit={onCommit} />);
  const change = (label: string, value: string) =>
    fireEvent.change(screen.getByLabelText(label, { exact: true }), { target: { value } });
  const apply = () => fireEvent.click(screen.getByRole('button', { name: 'Apply Model playback' }));
  apply();
  expect(onCommit.mock.lastCall?.[0]).toEqual(value);
  change('Action', 'set-gaze');
  change('Target', 'anchor');
  apply();
  expect(onCommit).toHaveBeenCalledTimes(1);
  change('Anchor', 'look-at');
  change('Smoothing (ms)', '200');
  apply();
  expect(onCommit.mock.lastCall?.[0]).toEqual({
    owner: value.owner,
    target: value.target,
    action: 'set-gaze',
    gaze: { kind: 'anchor', anchor: 'look-at', smoothMs: 200 },
  });
  change('Action', 'set-ik');
  fireEvent.click(screen.getByRole('button', { name: 'Add chain' }));
  const chain = within(screen.getByRole('group', { name: 'Chain 1' }));
  fireEvent.change(chain.getByLabelText('Binding'), { target: { value: 'explicit' } });
  apply();
  expect(onCommit).toHaveBeenCalledTimes(2);
  for (const [label, index] of [
    ['Start node', '0'],
    ['Middle node', '1'],
    ['End node', '2'],
  ])
    fireEvent.change(chain.getByLabelText(label!), { target: { value: index } });
  fireEvent.change(chain.getByLabelText('World point X'), { target: { value: '3' } });
  fireEvent.change(chain.getByLabelText('Weight'), { target: { value: '0.5' } });
  apply();
  expect(onCommit.mock.lastCall?.[0]).toEqual({
    owner: value.owner,
    target: value.target,
    action: 'set-ik',
    ik: [
      {
        binding: { start: 0, mid: 1, end: 2 },
        target: { kind: 'worldPoint', position: [3, 0, 0] },
        weight: 0.5,
      },
    ],
  });
  change('Action', 'set-expression');
  change('VRM expressions', 'happy');
  change('Weight', '0');
  apply();
  const expression = onCommit.mock.lastCall?.[0];
  expect(expression).toEqual({
    owner: value.owner,
    target: value.target,
    action: 'set-expression',
    expression: 'happy',
    expressionWeight: 0,
  });
  const next = replaceModelPlayback({ ...value, id: 'cue', atMs: 123 }, expression);
  expect(next).toEqual({ ...expression, id: 'cue', atMs: 123 });
  change('Action', 'clear-ik');
  apply();
  expect(onCommit.mock.lastCall?.[0]).toEqual({
    owner: value.owner,
    target: value.target,
    action: 'clear-ik',
  });
});
