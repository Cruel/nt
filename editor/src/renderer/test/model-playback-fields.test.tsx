import { expect, it, vi } from 'vite-plus/test';
import { fireEvent, render, screen, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import {
  ModelPlaybackFields,
  replaceModelPlayback,
  type ModelPlaybackFieldsValue,
} from '@/editors/ModelPlaybackFields';
import { ModelMorphWeightsFields } from '@/editors/stages/ModelPlaybackFields';
import { LiveSlider } from '@/editors/stages/inspector/LiveSlider';

it('automatically commits valid layer, crossfade, morph and visibility edits', () => {
  const value: ModelPlaybackFieldsValue = {
    owner: 'active-room',
    target: { slotId: 'world', address: { compositionInstances: [], terminal: ['model'] } },
    action: 'play',
    clip: 'open',
  };
  const onCommit = vi.fn();
  const change = (label: string, value: string) =>
    fireEvent.change(screen.getByLabelText(label, { exact: true }), { target: { value } });
  render(<ModelPlaybackFields value={value} onCommit={onCommit} />);
  change('Animation layer', '3');
  change('Blend mode', 'additive');
  change('Layer weight', '0.5');
  change('Subtree mask (comma-separated)', 'arm, hand');
  change('Crossfade (ms)', '250');
  const count = onCommit.mock.calls.length;
  change('Layer weight', '2');
  expect(onCommit).toHaveBeenCalledTimes(count);
  change('Layer weight', '0.5');
  expect(onCommit.mock.lastCall?.[0]).toMatchObject({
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
  expect(onCommit.mock.lastCall?.[0]).toEqual({
    owner: value.owner,
    target: value.target,
    action: 'set-morph-weight',
    morphTarget: 'smile',
    morphWeight: 0.75,
  });
  change('Action', 'set-node-visibility');
  change('Model Node binding or name', 'door');
  fireEvent.click(screen.getByLabelText('Visible', { exact: true }));
  expect(onCommit.mock.lastCall?.[0]).toEqual({
    owner: value.owner,
    target: value.target,
    action: 'set-node-visibility',
    node: 'door',
    visible: false,
  });
});

it('edits humanoid intents and drops stale action fields while preserving cue identity', async () => {
  const user = userEvent.setup();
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
  const chooseSelect = async (
    scope: Pick<typeof screen, 'getByRole'>,
    label: string,
    optionLabel: string,
  ) => {
    await user.click(scope.getByRole('combobox', { name: label }));
    await user.click(await screen.findByRole('option', { name: optionLabel }));
  };
  expect(onCommit).not.toHaveBeenCalled();
  change('Action', 'set-gaze');
  await chooseSelect(screen, 'Target', 'Anchor');
  change('Anchor', 'look-at');
  change('Smoothing (ms)', '200');
  expect(onCommit.mock.lastCall?.[0]).toEqual({
    owner: value.owner,
    target: value.target,
    action: 'set-gaze',
    gaze: { kind: 'anchor', anchor: 'look-at', smoothMs: 200 },
  });
  change('Action', 'set-ik');
  fireEvent.click(screen.getByRole('button', { name: 'Add chain' }));
  const chain = within(screen.getByRole('group', { name: 'Chain 1' }));
  await chooseSelect(chain, 'Binding', 'Explicit Model Nodes');
  for (const [label, index] of [
    ['Start node', '0'],
    ['Middle node', '1'],
    ['End node', '2'],
  ])
    fireEvent.change(chain.getByLabelText(label!), { target: { value: index } });
  fireEvent.change(chain.getByLabelText('World point X'), { target: { value: '3' } });
  fireEvent.change(chain.getByLabelText('Weight'), { target: { value: '0.5' } });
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
  expect(onCommit.mock.lastCall?.[0]).toEqual({
    owner: value.owner,
    target: value.target,
    action: 'clear-ik',
  });
});

it('scrubs ModelMorphWeightsFields sliders without committing until release and reverts on Escape', () => {
  const onChange = vi.fn();
  const onScrub = vi.fn();
  const onScrubCancel = vi.fn();
  const options = [{ key: 'happy', label: 'happy', defaultWeight: 0 }];

  const { rerender } = render(
    <ModelMorphWeightsFields
      expression
      min={0}
      max={1}
      options={options}
      value={{ happy: 0.2 }}
      onChange={onChange}
      onScrub={onScrub}
      onScrubCancel={onScrubCancel}
    />,
  );

  const slider = screen.getByLabelText('happy') as HTMLInputElement;
  const numeric = screen.getByLabelText('happy value') as HTMLInputElement;
  expect(slider.type).toBe('range');
  expect(slider.value).toBe('0.2');
  expect(numeric.value).toBe('0.2');

  // Continuous pointer drag streams onScrub without calling onChange.
  fireEvent.pointerDown(slider);
  fireEvent.change(slider, { target: { value: '0.45' } });
  fireEvent.change(slider, { target: { value: '0.8' } });
  expect(onChange).not.toHaveBeenCalled();
  expect(onScrub).toHaveBeenCalledTimes(2);
  expect(onScrub.mock.lastCall?.[0]).toEqual({ happy: 0.8 });
  expect(numeric.value).toBe('0.8');

  // Pointer release commits once.
  fireEvent.pointerUp(slider);
  expect(onChange).toHaveBeenCalledTimes(1);
  expect(onChange.mock.calls[0]![0]).toEqual({ happy: 0.8 });
  expect(onScrubCancel).not.toHaveBeenCalled();

  rerender(
    <ModelMorphWeightsFields
      expression
      min={0}
      max={1}
      options={options}
      value={{ happy: 0.8 }}
      onChange={onChange}
      onScrub={onScrub}
      onScrubCancel={onScrubCancel}
    />,
  );

  // Net-zero drag invokes onScrubCancel without committing.
  fireEvent.pointerDown(slider);
  fireEvent.change(slider, { target: { value: '0.3' } });
  fireEvent.change(slider, { target: { value: '0.8' } });
  fireEvent.pointerUp(slider);
  expect(onChange).toHaveBeenCalledTimes(1);
  expect(onScrubCancel).toHaveBeenCalledTimes(1);

  // Escape mid-drag reverts local UI and invokes onScrubCancel with 0 commits.
  fireEvent.pointerDown(slider);
  fireEvent.change(slider, { target: { value: '0.1' } });
  expect(slider.value).toBe('0.1');
  fireEvent.keyDown(slider, { key: 'Escape' });
  expect(slider.value).toBe('0.8');
  expect(onChange).toHaveBeenCalledTimes(1);
  expect(onScrubCancel).toHaveBeenCalledTimes(2);

  // Right-click mid-drag reverts local UI, suppresses contextmenu, ignores subsequent chord moves, and commits 0 times.
  fireEvent.pointerDown(slider, { button: 0, buttons: 1 });
  fireEvent.change(slider, { target: { value: '0.2' } });
  expect(slider.value).toBe('0.2');
  fireEvent.mouseDown(window, { button: 2, buttons: 3 });
  expect(slider.value).toBe('0.8');
  expect(onScrubCancel).toHaveBeenCalledTimes(3);
  const contextEvent = new MouseEvent('contextmenu', { bubbles: true, cancelable: true });
  window.dispatchEvent(contextEvent);
  expect(contextEvent.defaultPrevented).toBe(true);
  fireEvent.change(slider, { target: { value: '0.4' } });
  fireEvent.pointerUp(slider, { button: 0, buttons: 0 });
  expect(slider.value).toBe('0.8');
  expect(onChange).toHaveBeenCalledTimes(1);

  // Keyboard adjustment streams onScrub and commits once on keyUp.
  fireEvent.change(slider, { target: { value: '0.65' } });
  expect(onChange).toHaveBeenCalledTimes(1);
  fireEvent.keyUp(slider, { key: 'ArrowRight' });
  expect(onChange).toHaveBeenCalledTimes(2);
  expect(onChange.mock.lastCall?.[0]).toEqual({ happy: 0.65 });
});

it('preserves ModelMorphWeightsFields live-mode and non-scrub NumberField callers', () => {
  const onLiveChange = vi.fn();
  const { rerender } = render(
    <ModelMorphWeightsFields
      live
      options={[{ key: 'smile', label: 'smile', defaultWeight: 0 }]}
      value={{ smile: 0.25 }}
      onChange={onLiveChange}
    />,
  );
  const liveSlider = screen.getByLabelText('smile') as HTMLInputElement;
  expect(liveSlider.type).toBe('range');
  fireEvent.change(liveSlider, { target: { value: '0.6' } });
  expect(onLiveChange).toHaveBeenCalledWith({ smile: 0.6 });

  const onNumberChange = vi.fn();
  rerender(
    <ModelMorphWeightsFields
      options={[{ key: 'smile', label: 'smile', defaultWeight: 0 }]}
      value={{ smile: 0.25 }}
      onChange={onNumberChange}
    />,
  );
  const numberInput = screen.getByLabelText('smile') as HTMLInputElement;
  expect(numberInput.type).toBe('text');
  expect(numberInput.inputMode).toBe('decimal');
  fireEvent.change(numberInput, { target: { value: '0.9' } });
  fireEvent.blur(numberInput);
  expect(onNumberChange).toHaveBeenCalledWith({ smile: 0.9 });
});

it('prevents mid-drag and post-release snap-back during 1.0 -> release -> immediate drag to 0.5 while R1 lands', () => {
  const onChange = vi.fn();
  const onScrub = vi.fn();
  const onScrubCancel = vi.fn();
  const options = [{ key: 'happy', label: 'happy', defaultWeight: 0 }];

  const { rerender } = render(
    <ModelMorphWeightsFields
      expression
      min={0}
      max={1}
      options={options}
      value={{ happy: 0 }}
      onChange={onChange}
      onScrub={onScrub}
      onScrubCancel={onScrubCancel}
    />,
  );

  const slider = screen.getByLabelText('happy') as HTMLInputElement;
  const numeric = screen.getByLabelText('happy value') as HTMLInputElement;

  // 1. Drag to 1.0 and release before authoritative value updates.
  fireEvent.pointerDown(slider);
  fireEvent.change(slider, { target: { value: '1' } });
  fireEvent.pointerUp(slider);
  expect(onChange).toHaveBeenCalledTimes(1);
  expect(onChange).toHaveBeenLastCalledWith({ happy: 1 });
  expect(slider.value).toBe('1');
  expect(numeric.value).toBe('1');

  // 2. Immediately grab thumb before 1.0 settles: must stay at 1.0 (not drop to stale 0).
  fireEvent.pointerDown(slider);
  expect(slider.value).toBe('1');
  expect(numeric.value).toBe('1');

  // 3. Drag to 0.5; while pointer is down, R1 (value=1.0) lands mid-drag.
  fireEvent.change(slider, { target: { value: '0.5' } });
  expect(slider.value).toBe('0.5');
  rerender(
    <ModelMorphWeightsFields
      expression
      min={0}
      max={1}
      options={options}
      value={{ happy: 1 }}
      onChange={onChange}
      onScrub={onScrub}
      onScrubCancel={onScrubCancel}
    />,
  );
  expect(slider.value).toBe('0.5');
  expect(numeric.value).toBe('0.5');

  // 4. Release at 0.5 -> commits 0.5 cleanly without cancel.
  fireEvent.pointerUp(slider);
  expect(onChange).toHaveBeenCalledTimes(2);
  expect(onChange).toHaveBeenLastCalledWith({ happy: 0.5 });
  expect(onScrubCancel).not.toHaveBeenCalled();
  expect(slider.value).toBe('0.5');

  // 5. Immediate second sequence: release 0.8 -> immediately drag to 0.2 and release
  // BEFORE 0.8 settles -> when older 0.8 lands, newer 0.2 pendingCommit must NOT snap back to 0.8.
  rerender(
    <ModelMorphWeightsFields
      expression
      min={0}
      max={1}
      options={options}
      value={{ happy: 0.5 }}
      onChange={onChange}
      onScrub={onScrub}
      onScrubCancel={onScrubCancel}
    />,
  );
  fireEvent.pointerDown(slider);
  fireEvent.change(slider, { target: { value: '0.8' } });
  fireEvent.pointerUp(slider);
  expect(onChange).toHaveBeenLastCalledWith({ happy: 0.8 });
  expect(slider.value).toBe('0.8');

  fireEvent.pointerDown(slider);
  fireEvent.change(slider, { target: { value: '0.2' } });
  fireEvent.pointerUp(slider);
  expect(onChange).toHaveBeenLastCalledWith({ happy: 0.2 });
  expect(slider.value).toBe('0.2');

  // Older 0.8 commit arrives first: display must remain 0.2.
  rerender(
    <ModelMorphWeightsFields
      expression
      min={0}
      max={1}
      options={options}
      value={{ happy: 0.8 }}
      onChange={onChange}
      onScrub={onScrub}
      onScrubCancel={onScrubCancel}
    />,
  );
  expect(slider.value).toBe('0.2');
  expect(numeric.value).toBe('0.2');

  // Newer 0.2 commit arrives: settles cleanly at 0.2.
  rerender(
    <ModelMorphWeightsFields
      expression
      min={0}
      max={1}
      options={options}
      value={{ happy: 0.2 }}
      onChange={onChange}
      onScrub={onScrub}
      onScrubCancel={onScrubCancel}
    />,
  );
  expect(slider.value).toBe('0.2');

  // 6. Dragging from pending 1.0 back to stale prop 0.2 before 1.0 settles must commit 0.2
  // (not mis-detect as a net-zero drag against stale value=0.2).
  fireEvent.pointerDown(slider);
  fireEvent.change(slider, { target: { value: '1' } });
  fireEvent.pointerUp(slider);
  expect(onChange).toHaveBeenLastCalledWith({ happy: 1 });

  fireEvent.pointerDown(slider);
  fireEvent.change(slider, { target: { value: '0.2' } });
  fireEvent.pointerUp(slider);
  expect(onChange).toHaveBeenLastCalledWith({ happy: 0.2 });
  expect(onScrubCancel).not.toHaveBeenCalled();
  expect(slider.value).toBe('0.2');

  // When the earlier 1.0 lands, slider stays at 0.2 until the 0.2 commit settles.
  rerender(
    <ModelMorphWeightsFields
      expression
      min={0}
      max={1}
      options={options}
      value={{ happy: 1 }}
      onChange={onChange}
      onScrub={onScrub}
      onScrubCancel={onScrubCancel}
    />,
  );
  expect(slider.value).toBe('0.2');
});

it('returns a LiveSlider to the saved value when its edit is rejected', async () => {
  const onCommit = vi.fn(async () => false);
  render(<LiveSlider label="Amount" value={0.2} min={0} max={1} onCommit={onCommit} />);
  const slider = screen.getByLabelText<HTMLInputElement>('Amount');
  fireEvent.pointerDown(slider);
  fireEvent.change(slider, { target: { value: '0.7' } });
  fireEvent.pointerUp(slider);
  expect(onCommit).toHaveBeenCalledExactlyOnceWith(0.7);
  expect(slider.value).toBe('0.7');
  await vi.waitFor(() => expect(slider.value).toBe('0.2'));
});
