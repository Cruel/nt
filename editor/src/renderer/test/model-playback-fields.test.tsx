import { expect, it, vi } from 'vite-plus/test';
import { fireEvent, render, screen } from '@testing-library/react';
import { ModelPlaybackFields, type ModelPlaybackFieldsValue } from '@/editors/ModelPlaybackFields';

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
