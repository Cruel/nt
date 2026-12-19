import { act, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, expect, it, vi } from 'vite-plus/test';
import { WorldViewportSettings } from '@/components/WorldViewportSettings';
import { usePreferencesStore } from '@/stores/preferences-store';
import { buildSettingsTab } from '@/workbench/editor-registry';
import {
  bindWorkbenchNavigationOpenTab,
  clearWorkbenchRevealTargets,
  consumeWorkbenchRevealTarget,
} from '@/workbench/workbench-navigation';
import { DEFAULT_CAMERA_PREVIEW } from '../../shared/camera-preview-preferences';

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
  usePreferencesStore.getState().resetCanvasViewportStyle();
  usePreferencesStore.getState().setCameraPreview(DEFAULT_CAMERA_PREVIEW);
  usePreferencesStore.getState().resetAllHotkeys();
  clearWorkbenchRevealTargets();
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

it('edits and resets independent profiles with just one preview', () => {
  render(<WorldViewportSettings />);
  const size = () => screen.getByRole('slider', { name: 'Gizmo size' });
  expect(screen.getByTestId('preview')).toHaveAttribute('data-space', 'world-3d');
  fireEvent.change(size(), { target: { value: '120' } });
  fireEvent.click(screen.getByRole('button', { name: 'Canvas2D' }));
  expect(screen.getByTestId('preview')).toHaveAttribute('data-space', 'canvas-2d');
  expect(size()).toHaveValue('80');
  expect(screen.queryByRole('button', { name: 'Both' })).not.toBeInTheDocument();
  expect(screen.queryByRole('radio', { name: 'Silhouette' })).not.toBeInTheDocument();
  fireEvent.change(size(), { target: { value: '60' } });
  fireEvent.change(screen.getByRole('slider', { name: 'Gizmo thickness' }), {
    target: { value: '2.5' },
  });
  expect(usePreferencesStore.getState().worldViewportStyle.gizmoSize).toBe(120);
  expect(usePreferencesStore.getState().canvasViewportStyle).toMatchObject({
    gizmoSize: 60,
    gizmoThickness: 2.5,
  });
  fireEvent.click(screen.getByRole('button', { name: 'World3D' }));
  expect(size()).toHaveValue('120');
  fireEvent.click(screen.getByRole('button', { name: 'Restore defaults' }));
  expect(size()).toHaveValue('80');
  fireEvent.click(screen.getByRole('button', { name: 'Canvas2D' }));
  expect(size()).toHaveValue('60');
  fireEvent.click(screen.getByRole('checkbox', { name: 'Show hit regions' }));
  expect(screen.getByTestId('preview')).toHaveAttribute('data-hit-regions', 'true');
});

it('stores camera inset visibility per space and shares size while displaying the hotkey binding', () => {
  render(<WorldViewportSettings />);
  const toggle = screen.getByRole('checkbox', { name: 'Show camera preview' });
  expect(toggle).not.toBeChecked();
  fireEvent.click(toggle);
  fireEvent.change(screen.getByRole('slider', { name: /Preview size/ }), {
    target: { value: '42' },
  });
  expect(screen.getByText('Toggle preview shortcut')).toBeInTheDocument();
  expect(screen.getByText('P')).toBeInTheDocument();
  act(() => {
    usePreferencesStore.getState().setHotkeyOverride('viewport.toggleCameraPreview', null);
  });
  expect(screen.getByText('Unbound')).toBeInTheDocument();
  act(() => {
    usePreferencesStore.getState().resetAllHotkeys();
  });
  expect(usePreferencesStore.getState().cameraPreview).toMatchObject({
    worldEnabled: true,
    canvasEnabled: false,
    size: 42,
  });
  fireEvent.click(screen.getByRole('button', { name: 'Canvas2D' }));
  expect(screen.getByRole('checkbox', { name: 'Show camera preview' })).not.toBeChecked();
  expect(screen.getByRole('slider', { name: /Preview size/ })).toHaveValue('42');
  fireEvent.click(screen.getByRole('checkbox', { name: 'Show camera preview' }));
  expect(usePreferencesStore.getState().cameraPreview).toMatchObject({
    canvasEnabled: true,
    worldEnabled: true,
    size: 42,
  });
  fireEvent.click(screen.getByRole('button', { name: 'Restore defaults' }));
  expect(usePreferencesStore.getState().cameraPreview).toMatchObject({
    canvasEnabled: false,
    worldEnabled: true,
  });
  fireEvent.click(screen.getByRole('button', { name: 'World3D' }));
  expect(screen.getByRole('checkbox', { name: 'Show camera preview' })).toBeChecked();
});

it('navigates to Settings → Keyboard Shortcuts focused on viewport.toggleCameraPreview', () => {
  const openTab = vi.fn();
  bindWorkbenchNavigationOpenTab(openTab);
  render(<WorldViewportSettings />);

  fireEvent.click(screen.getByRole('button', { name: 'Configure in Shortcuts' }));

  expect(openTab).toHaveBeenCalledWith(buildSettingsTab(), undefined);
  expect(consumeWorkbenchRevealTarget(buildSettingsTab())).toMatchObject({
    id: 'settings.shortcuts.viewport.toggleCameraPreview',
    focus: true,
    flash: true,
  });
});
