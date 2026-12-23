import { fireEvent, render, screen } from '@testing-library/react';
import { describe, expect, it, vi } from 'vite-plus/test';
import {
  addressFromPath,
  addressLabel,
  StageNodeSelector,
  StageNodePickerContext,
} from '@/editors/stages/StageNodeSelector';

describe('Stage Node reference addresses', () => {
  it('preserves children and nested Composition instance boundaries', () => {
    const address = addressFromPath([
      'root',
      'instance',
      'composition:',
      'nested',
      'composition:',
      'parent',
      'target',
    ]);
    expect(address).toEqual({
      compositionInstances: [['root', 'instance'], ['nested']],
      terminal: ['parent', 'target'],
    });
    expect(addressLabel(address)).toBe('root/instance:nested:parent/target');
  });
  it('preserves local children without introducing a Composition boundary', () => {
    expect(addressFromPath(['parent', 'child'])).toEqual({
      compositionInstances: [],
      terminal: ['parent', 'child'],
    });
  });
});

it('searches the hierarchy, selects an address and clears an unresolved reference', () => {
  const onChange = vi.fn();
  const cancel = vi.fn();
  render(
    <StageNodePickerContext.Provider
      value={{
        nodes: [
          { key: JSON.stringify(['root']), depth: 0, node: { id: 'root' } },
          { key: JSON.stringify(['root', 'child']), depth: 1, node: { id: 'child' } },
        ],
        picking: null,
        begin: vi.fn(),
        cancel,
      }}
    >
      <StageNodeSelector
        value={{ compositionInstances: [], terminal: ['missing'] }}
        onChange={onChange}
      />
    </StageNodePickerContext.Provider>,
  );
  expect(screen.getByText('Unresolved node reference')).toBeInTheDocument();
  fireEvent.click(screen.getByRole('button', { name: 'Select Stage Node…' }));
  fireEvent.change(screen.getByRole('textbox', { name: 'Search nodes…' }), {
    target: { value: 'child' },
  });
  fireEvent.click(screen.getByRole('button', { name: 'root/child' }));
  expect(onChange).toHaveBeenLastCalledWith({
    compositionInstances: [],
    terminal: ['root', 'child'],
  });
  fireEvent.click(screen.getByRole('button', { name: 'Select Stage Node…' }));
  fireEvent.click(screen.getByRole('button', { name: 'Clear reference' }));
  expect(onChange).toHaveBeenLastCalledWith({ compositionInstances: [], terminal: [] });
});

import { HumanoidModelFields } from '@/editors/stages/HumanoidModelFields';
it('retains newer IK drafts across intermediate acknowledgments without remounting', () => {
  const onChange = vi.fn();
  const props = { nodes: [], humanoid: true, onChange };
  const { rerender } = render(<HumanoidModelFields {...props} value={{}} />);
  fireEvent.click(screen.getByText('Gaze and inverse kinematics'));
  fireEvent.click(screen.getByRole('button', { name: 'Add chain' }));
  const first = onChange.mock.lastCall![0];
  const weight = screen.getByLabelText('Weight');
  fireEvent.change(weight, { target: { value: '0.5' } });
  const second = onChange.mock.lastCall![0];
  rerender(<HumanoidModelFields {...props} value={first} />);
  expect(screen.getByLabelText('Weight')).toBe(weight);
  expect(weight).toHaveValue('0.5');
  rerender(<HumanoidModelFields {...props} value={second} />);
  expect(weight).toHaveValue('0.5');
});
