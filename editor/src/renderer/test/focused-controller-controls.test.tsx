import { act, cleanup, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { afterEach, expect, it, vi } from 'vite-plus/test';
import { FocusedControllerControls } from '@/editors/stages/FocusedControllerControls';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import type { FocusedControllerState } from '../../shared/preview-protocol';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';

afterEach(cleanup);

it('starts with typed inputs, resumes without restarting, and displays the native settlement', async () => {
  let listener: ((state: FocusedControllerState | null) => void) | undefined;
  const unsubscribe = vi.fn();
  const controller = {
    subscribeFocusedControllerState: vi.fn((next: typeof listener) => {
      listener = next;
      return unsubscribe;
    }),
    setFocusedControllerMode: vi.fn().mockResolvedValue(undefined),
  };
  const lease = {
    send: (command: (host: typeof controller) => Promise<unknown>) => command(controller),
  } as unknown as PreviewHostLease;
  const onError = vi.fn();
  const { unmount } = render(
    <FocusedControllerControls
      lease={lease}
      generation={7}
      project={createAuthoringProject()}
      contract={{
        inputs: { count: { type: 'integer' } },
        outcomes: { done: { payload: { type: 'integer' } } },
      }}
      timelinePlaying={false}
      onError={onError}
    />,
  );
  await waitFor(() => expect(listener).toBeDefined());
  fireEvent.change(screen.getByLabelText('count'), { target: { value: '7' } });
  fireEvent.blur(screen.getByLabelText('count'));
  fireEvent.click(screen.getByRole('button', { name: 'Play' }));
  await waitFor(() =>
    expect(controller.setFocusedControllerMode).toHaveBeenLastCalledWith(
      7,
      expect.any(Number),
      'play',
      { count: 7 },
    ),
  );
  act(() => listener?.({ generation: 7, mode: 'live-play' }));
  await waitFor(() => expect(screen.getByRole('button', { name: 'Pause' })).toBeEnabled());
  fireEvent.click(screen.getByRole('button', { name: 'Pause' }));
  act(() => listener?.({ generation: 7, mode: 'live-paused' }));
  await waitFor(() => expect(screen.getByRole('button', { name: 'Play' })).toBeEnabled());
  fireEvent.click(screen.getByRole('button', { name: 'Play' }));
  await waitFor(() =>
    expect(controller.setFocusedControllerMode).toHaveBeenLastCalledWith(
      7,
      expect.any(Number),
      'play',
      undefined,
    ),
  );
  act(() =>
    listener?.({
      generation: 7,
      mode: 'live-paused',
      settlement: {
        kind: 'finished',
        outcome: 'done',
        payload: 9,
      },
    }),
  );
  expect(screen.getByRole('status')).toHaveTextContent('Finished: done · 9');
  unmount();
  expect(unsubscribe).toHaveBeenCalled();
  expect(controller.setFocusedControllerMode).toHaveBeenLastCalledWith(
    7,
    expect.any(Number),
    'reset',
  );
});
