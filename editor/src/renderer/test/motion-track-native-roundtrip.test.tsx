import { describe, expect, it, vi } from 'vite-plus/test';
import { cleanup, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { createRequire } from 'node:module';
import { spawnSync } from 'node:child_process';
import { cp, mkdir, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { MotionTrackTimeline } from '@/editors/stages/MotionTrackTimeline';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';

const addon = process.env.NOVELTEA_AUTHORING_NODE_ADDON;
const cli = process.env.NOVELTEA_CLI_PATH ?? process.env.NOVELTEA_NATIVE_CLI_BINARY;

describe.skipIf(!addon || !cli)('Motion Track physical YAML round-trip', () => {
  it('replays the actual shared timeline commands through native scoped Save and CLI fmt/validate', async () => {
    const binding = createRequire(import.meta.url)(path.resolve(addon!));
    const scratch = await mkdtemp(path.join(tmpdir(), 'noveltea-motion-timeline-686-'));
    const root = path.join(scratch, 'project');
    let handle: unknown;
    const accepted = (raw: string) => {
      const result = JSON.parse(raw);
      expect(result.accepted, JSON.stringify(result)).toBe(true);
      return result;
    };
    const command = (...args: string[]) => {
      const result = spawnSync(
        path.resolve(cli!),
        ['--no-daemon', '--json', '--project', root, ...args],
        {
          encoding: 'utf8',
          timeout: 60_000,
        },
      );
      expect(result.status, `${result.stdout}\n${result.stderr}`).toBe(0);
      const value = JSON.parse(result.stdout);
      expect(value.success).toBe(true);
      return value;
    };
    const stageFile = path.join(root, 'records/stages/foreground.yaml');
    const compositionFile = path.join(root, 'records/compositions/panel.yaml');
    const onError = vi.fn();
    function Timeline({ collection, id }: { collection: 'stages' | 'compositions'; id: string }) {
      const record = useProjectStore((state) => state.admittedProject?.[collection][id]);
      if (!record) throw new Error('Missing round-trip owner');
      return (
        <MotionTrackTimeline
          owner={{ collection, id }}
          tracks={record.data.motionTracks ?? []}
          nodes={record.data.nodes}
          edit
          onError={onError}
        />
      );
    }
    const ready = () =>
      waitFor(() =>
        expect(screen.getByRole('button', { name: 'Add keyframe' })).not.toBeDisabled(),
      );
    const field = async (label: string, value: string) => {
      const input = screen.getByLabelText(label);
      fireEvent.change(input, { target: { value } });
      fireEvent.blur(input);
      await ready();
    };
    try {
      await cp(path.resolve(process.cwd(), '../tests/projects/spatial-reference-b'), root, {
        recursive: true,
        filter: (file) => !file.split(path.sep).includes('.noveltea'),
      });
      await mkdir(path.dirname(compositionFile), { recursive: true });
      await writeFile(
        compositionFile,
        'id: panel\nlabel: Panel\ndata:\n  nodes: [{id: box}]\n  signals:\n    arrived:\n      strength: {type: number}\n',
      );
      const originalStage = await readFile(stageFile, 'utf8');
      const originalComposition = await readFile(compositionFile, 'utf8');
      const originalPackage = path.join(scratch, 'original.ntpkg');
      const originalExport = command('package', 'export', '--output', originalPackage);
      handle = binding.open(root);
      const opened = JSON.parse(binding.snapshot(handle));
      expect(opened.valid, JSON.stringify(opened.diagnostics)).toBe(true);
      const prepared = accepted(binding.prepareCompleteWorking(handle, opened.workingRevision, ''));
      const fixture = admitNativeRendererCommandFixture(prepared.completeProject);
      const view = render(<Timeline key="stage" collection="stages" id="foreground" />);
      fireEvent.click(screen.getByRole('button', { name: 'Add track' }));
      fireEvent.click(await screen.findByRole('button', { name: 'Segment tree' }));
      await ready();
      fireEvent.change(screen.getByLabelText('Node'), { target: { value: '["marker"]' } });
      await ready();
      fireEvent.click(screen.getByRole('button', { name: 'Add keyframe' }));
      await ready();
      await field('Keyframe time (ms)', '250');
      await field('Keyframe value (JSON)', '[10,20,0]');
      fireEvent.change(screen.getByLabelText('Easing'), { target: { value: 'cubic-bezier' } });
      await ready();
      await field('x1', '0.4');
      const expectedStage =
        useProjectStore.getState().admittedProject!.stages.foreground!.data.motionTracks!;
      expect(expectedStage[0]?.root).toMatchObject({
        target: ['marker'],
        frames: [{ timeMs: 0 }, { timeMs: 250, value: [10, 20, 0], easing: { x1: 0.4 } }],
      });

      view.rerender(<Timeline key="composition" collection="compositions" id="panel" />);
      fireEvent.click(screen.getByRole('button', { name: 'Add track' }));
      fireEvent.click(await screen.findByRole('button', { name: 'Segment tree' }));
      await ready();
      fireEvent.click(screen.getByRole('button', { name: 'Add marker' }));
      await ready();
      await field('Marker name', 'arrival');
      await field('Marker time (ms)', '500');
      await field('Signal (JSON)', '{"name":"arrived","payload":{"strength":{"literal":0.75}}}');
      const expectedComposition =
        useProjectStore.getState().admittedProject!.compositions.panel!.data.motionTracks!;
      expect(expectedComposition[0]?.markers).toEqual([
        {
          name: 'arrival',
          timeMs: 500,
          signal: { name: 'arrived', payload: { strength: { literal: 0.75 } } },
        },
      ]);
      expect(onError.mock.calls.filter(([message]) => message !== null)).toEqual([]);

      // Undo/redo must reach the same native revision stream as ordinary edits.
      // Keep the intermediate state so the real native replay can prove that
      // it did not merely retain the last compiled timeline.
      const undoPatchStart = fixture.patch.mock.calls.length;
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      const undoneComposition =
        useProjectStore.getState().admittedProject!.compositions.panel!.data.motionTracks!;
      expect(undoneComposition).not.toEqual(expectedComposition);
      const redoPatchStart = fixture.patch.mock.calls.length;
      expect(redoPatchStart).toBeGreaterThan(undoPatchStart);
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
      expect(
        useProjectStore.getState().admittedProject!.compositions.panel!.data.motionTracks,
      ).toEqual(expectedComposition);

      // Capture the exact CommandBus patch batches, not a second handcrafted
      // animation representation. Replay them through the real C++ authority.
      let revision = opened.workingRevision;
      for (const [index, [, , patches]] of fixture.patch.mock.calls.entries()) {
        const result = accepted(
          binding.patch(
            handle,
            revision,
            JSON.stringify(patches.map(({ op, ...patch }) => ({ operation: op, ...patch }))),
          ),
        );
        revision = result.workingRevision;
        if (index + 1 === redoPatchStart) {
          const undone = accepted(binding.prepareCompleteWorking(handle, revision, ''));
          expect(undone.completeProject.compositions.panel.data.motionTracks).toMatchObject(
            undoneComposition,
          );
        }
      }
      const redone = accepted(binding.prepareCompleteWorking(handle, revision, ''));
      expect(redone.completeProject.compositions.panel.data.motionTracks).toMatchObject(
        expectedComposition,
      );
      expect(await readFile(stageFile, 'utf8')).toBe(originalStage);
      expect(await readFile(compositionFile, 'utf8')).toBe(originalComposition);
      const stageSave = accepted(
        binding.saveOwners(handle, revision, JSON.stringify(['stages/foreground']), false, 'keep'),
      );
      expect(await readFile(stageFile, 'utf8')).not.toBe(originalStage);
      expect(await readFile(compositionFile, 'utf8')).toBe(originalComposition);
      accepted(
        binding.saveOwners(
          handle,
          stageSave.snapshot.workingRevision,
          JSON.stringify(['compositions/panel']),
          false,
          'keep',
        ),
      );
      binding.close(handle);
      handle = undefined;
      command('validate');
      command('fmt');
      const formatted = await Promise.all([
        readFile(stageFile, 'utf8'),
        readFile(compositionFile, 'utf8'),
      ]);
      command('fmt');
      expect(
        await Promise.all([readFile(stageFile, 'utf8'), readFile(compositionFile, 'utf8')]),
      ).toEqual(formatted);
      command('validate');
      expect(
        command('entity', 'inspect', 'stages', 'foreground').record.data.motionTracks,
      ).toMatchObject(expectedStage);
      expect(
        command('entity', 'inspect', 'compositions', 'panel').record.data.motionTracks,
      ).toMatchObject(expectedComposition);
      // Export twice from the saved source, proving that the changed timeline
      // is accepted by the native compiler and the cached export is stable.
      const firstPackage = path.join(scratch, 'first.ntpkg');
      const secondPackage = path.join(scratch, 'second.ntpkg');
      const firstExport = command('package', 'export', '--output', firstPackage);
      const secondExport = command('package', 'export', '--output', secondPackage);
      expect(firstExport.native.checksums).not.toEqual(originalExport.native.checksums);
      expect(await readFile(firstPackage)).not.toEqual(await readFile(originalPackage));
      expect(secondExport.native.manifest).toEqual(firstExport.native.manifest);
      expect(secondExport.native.checksums).toEqual(firstExport.native.checksums);
      expect(await readFile(secondPackage)).toEqual(await readFile(firstPackage));
    } finally {
      cleanup();
      if (handle !== undefined) binding.close(handle);
      useProjectStore.getState().clearProject();
      useCommandStore.getState().resetCommandHistory();
      await rm(scratch, { recursive: true, force: true, maxRetries: 10 });
    }
  }, 120_000);
});
