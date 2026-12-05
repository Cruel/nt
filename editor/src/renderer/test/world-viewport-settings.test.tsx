import { act, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, expect, it, vi } from 'vite-plus/test';
import { WorldViewportSettings } from '@/components/WorldViewportSettings';
import { usePreferencesStore } from '@/stores/preferences-store';

vi.mock('@/preview/BuiltinViewportPreview', () => ({
  BuiltinViewportPreview: ({
    showHitRegions,
    fadeHitRegions,
    space,
  }: {
    showHitRegions: boolean;
    fadeHitRegions: boolean;
    space: string;
  }) => (
    <div
      data-testid="preview"
      data-space={space}
      data-hit-regions={String(showHitRegions)}
      data-fade-hit-regions={String(fadeHitRegions)}
    />
  ),
}));

afterEach(() => {
  vi.useRealTimers();
  usePreferencesStore.getState().resetWorldViewportStyle();
});

it('temporarily reveals the actual hit-region overlay on tolerance changes without toggling the persistent diagnostic', async () => {
  vi.useFakeTimers();
  const { unmount } = render(<WorldViewportSettings />);
  const preview = screen.getByTestId('preview');
  const diagnostic = screen.getByRole('checkbox', { name: 'Show hit regions' });
  const tolerance = screen.getByRole('slider', { name: 'Handle pick tolerance' });
  expect(preview).toHaveAttribute('data-hit-regions', 'false');
  expect(preview).toHaveAttribute('data-fade-hit-regions', 'false');
  fireEvent.change(tolerance, { target: { value: '20' } });
  expect(preview).toHaveAttribute('data-hit-regions', 'true');
  expect(diagnostic).not.toBeChecked();
  await act(() => vi.advanceTimersByTime(1000));
  fireEvent.change(tolerance, { target: { value: '25' } });
  await act(() => vi.advanceTimersByTime(1999));
  expect(preview).toHaveAttribute('data-hit-regions', 'true');
  await act(() => vi.advanceTimersByTime(1));
  expect(preview).toHaveAttribute('data-hit-regions', 'false');
  expect(preview).toHaveAttribute('data-fade-hit-regions', 'true');
  fireEvent.change(tolerance, { target: { value: '15' } });
  expect(preview).toHaveAttribute('data-hit-regions', 'true');
  expect(preview).toHaveAttribute('data-fade-hit-regions', 'false');
  fireEvent.click(diagnostic);
  fireEvent.change(tolerance, { target: { value: '0' } });
  await act(() => vi.advanceTimersByTime(2000));
  expect(preview).toHaveAttribute('data-hit-regions', 'true');
  fireEvent.click(diagnostic);
  expect(preview).toHaveAttribute('data-hit-regions', 'false');
  expect(preview).toHaveAttribute('data-fade-hit-regions', 'false');
  fireEvent.change(screen.getByRole('slider', { name: 'Gizmo size' }), {
    target: { value: '100' },
  });
  expect(preview).toHaveAttribute('data-hit-regions', 'false');
  fireEvent.change(tolerance, { target: { value: '10' } });
  unmount();
  expect(vi.getTimerCount()).toBe(0);
});

it('keeps tolerance visible through a stationary pointer hold and starts the fade countdown on release', async () => {
  vi.useFakeTimers();
  const { unmount } = render(<WorldViewportSettings />);
  const preview = screen.getByTestId('preview');
  const tolerance = screen.getByRole('slider', { name: 'Handle pick tolerance' });
  fireEvent.pointerDown(tolerance, { pointerId: 7, button: 0 });
  expect(preview).toHaveAttribute('data-hit-regions', 'true');
  fireEvent.change(tolerance, { target: { value: '20' } });
  await act(() => vi.advanceTimersByTime(3000));
  expect(preview).toHaveAttribute('data-hit-regions', 'true');
  fireEvent.pointerUp(window, { pointerId: 8 });
  await act(() => vi.advanceTimersByTime(1000));
  expect(preview).toHaveAttribute('data-hit-regions', 'true');
  fireEvent.pointerUp(window, { pointerId: 7 });
  await act(() => vi.advanceTimersByTime(1999));
  expect(preview).toHaveAttribute('data-hit-regions', 'true');
  await act(() => vi.advanceTimersByTime(1));
  expect(preview).toHaveAttribute('data-fade-hit-regions', 'true');
  fireEvent.pointerDown(tolerance, { pointerId: 9, button: 0 });
  expect(preview).toHaveAttribute('data-hit-regions', 'true');
  fireEvent.pointerCancel(window, { pointerId: 9 });
  await act(() => vi.advanceTimersByTime(2000));
  expect(preview).toHaveAttribute('data-fade-hit-regions', 'true');
  fireEvent.pointerDown(tolerance, { pointerId: 10, button: 0 });
  fireEvent.blur(window);
  await act(() => vi.advanceTimersByTime(2000));
  expect(preview).toHaveAttribute('data-fade-hit-regions', 'true');
  unmount();
  expect(vi.getTimerCount()).toBe(0);
});

it('offers independent Canvas2D and World3D examples with a simultaneous mode', () => {
  render(<WorldViewportSettings />);
  expect(screen.getByTestId('preview')).toHaveAttribute('data-space', 'world-3d');
  fireEvent.click(screen.getByRole('button', { name: 'Canvas2D' }));
  expect(screen.getByTestId('preview')).toHaveAttribute('data-space', 'canvas-2d');
  fireEvent.click(screen.getByRole('button', { name: 'Both' }));
  expect(
    screen.getAllByTestId('preview').map((element) => element.getAttribute('data-space')),
  ).toEqual(['world-3d', 'canvas-2d']);
  fireEvent.click(screen.getByRole('checkbox', { name: 'Show hit regions' }));
  for (const preview of screen.getAllByTestId('preview'))
    expect(preview).toHaveAttribute('data-hit-regions', 'true');
});
