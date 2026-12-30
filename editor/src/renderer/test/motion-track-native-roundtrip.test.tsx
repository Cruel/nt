import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vite-plus/test';
import { cleanup, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { createRequire } from 'node:module';
import { spawnSync } from 'node:child_process';
import { cp, mkdir, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { MotionTrackTimeline } from '@/editors/stages/MotionTrackTimeline';
import {
  animatableField,
  fittingShapes,
  planAddToTrack,
  planAnimate,
  planLocalCopy,
  planSaveReusable,
  type ConvertPlan,
} from '@/editors/stages/motion-animate';
import type { ParameterOwner } from '@/editors/stages/parameter-control';
import { commitNodeMotion, commitSpatialNodes } from '@/editors/stages/spatial-record-editing';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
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
    const user = userEvent.setup({ delay: null });
    const choose = async (label: string, name: string) => {
      fireEvent.click(screen.getByRole('combobox', { name: label }));
      await user.click(await screen.findByRole('option', { name }));
      await ready();
    };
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
      await choose('Node', 'marker');
      fireEvent.click(screen.getByRole('button', { name: 'Add keyframe' }));
      await ready();
      await field('Keyframe time (ms)', '250');
      await field('Keyframe value (JSON)', '[10,20,0]');
      await choose('Easing', 'cubic-bezier');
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

  it('accepts every animated field type and both conversions in the engine', async () => {
    const binding = createRequire(import.meta.url)(path.resolve(addon!));
    const scratch = await mkdtemp(path.join(tmpdir(), 'noveltea-motion-animate-1032-'));
    const root = path.join(scratch, 'project');
    let handle: unknown;
    const accepted = (raw: string) => {
      const result = JSON.parse(raw);
      expect(result.accepted, JSON.stringify(result)).toBe(true);
      return result;
    };
    try {
      await cp(path.resolve(process.cwd(), '../tests/projects/spatial-reference-b'), root, {
        recursive: true,
        filter: (file) => !file.split(path.sep).includes('.noveltea'),
      });
      await mkdir(path.join(root, 'records/compositions'), { recursive: true });
      await writeFile(
        path.join(root, 'records/compositions/lamp.yaml'),
        'id: lamp\nlabel: Lamp\ndata:\n  nodes: [{id: box}]\n  inputs:\n' +
          '    power: {type: number, default: 0.5, min: 0, max: 1}\n' +
          '    offset: {type: vec2, default: [1, 2]}\n' +
          '    place: {type: vec3, default: [1, 2, 3]}\n' +
          "    glow: {type: color, default: '#ff8800'}\n",
      );
      handle = binding.open(root);
      const opened = JSON.parse(binding.snapshot(handle));
      expect(opened.valid, JSON.stringify(opened.diagnostics)).toBe(true);
      const prepared = accepted(binding.prepareCompleteWorking(handle, opened.workingRevision, ''));
      const fixture = admitNativeRendererCommandFixture({
        ...createAuthoringProject(),
        ...prepared.completeProject,
      });
      const fields: [string, string, unknown][] = [
        ['spot', 'transform.position', [0, 1, 0]],
        ['spot', 'transform.rotationDeg', [0, 0, 0]],
        ['spot', 'transform.scale', [1, 1, 1]],
        ['spot', 'transform.pivot', [0, 0, 0]],
        ['spot', 'visible', true],
        ['spot', 'light.color', '#ffcc88'],
        ['spot', 'light.intensity', 2],
        ['spot', 'light.range', 8],
        ['cone', 'light.innerConeAngleDeg', 10],
        ['cone', 'light.outerConeAngleDeg', 30],
        ['sky', 'light.skyColor', '#88aaff'],
        ['sky', 'light.groundColor', '#443322'],
        ['mount', 'inputs.power', 0.5],
        ['mount', 'inputs.offset', [1, 2]],
        ['mount', 'inputs.place', [1, 2, 3]],
        ['mount', 'inputs.glow', '#ff8800'],
      ];
      const added = await commitSpatialNodes(
        'stages',
        'world',
        useProjectStore.getState().admittedProject!.stages.world!.data.nodes,
        (nodes) => [
          ...nodes,
          { id: 'spot', light: { kind: 'point', color: '#ffcc88', intensity: 2, range: 8 } },
          {
            id: 'cone',
            light: {
              kind: 'spot',
              color: '#ffffff',
              intensity: 1,
              range: 8,
              innerConeAngleDeg: 10,
              outerConeAngleDeg: 30,
            },
          },
          {
            id: 'sky',
            light: {
              kind: 'hemisphere',
              skyColor: '#88aaff',
              groundColor: '#443322',
              intensity: 1,
            },
          },
          { id: 'mount', composition: { $ref: { collection: 'compositions', id: 'lamp' } } },
        ],
        'Add Nodes',
      );
      expect(added.ok, JSON.stringify(added)).toBe(true);
      const owner = (id: string): ParameterOwner => {
        const project = useProjectStore.getState().admittedProject!;
        const { nodes, motionTracks = [] } = project.stages.world!.data;
        const node = nodes.find((item) => item.id === id)!;
        return { project, node, nodePath: [id], nodes, motionTracks, space: 'world-3d' };
      };
      const commit = async (from: ParameterOwner, plan: ConvertPlan) => {
        const result = await commitNodeMotion(
          'stages',
          'world',
          from.nodePath,
          { motion: from.node.motion, motionTracks: [...from.motionTracks] },
          plan,
          'Animate',
          plan.record,
        );
        expect(result.ok, JSON.stringify(result)).toBe(true);
      };
      const shapes = new Set<string>();
      for (const [id, fieldPath, value] of fields) {
        const from = owner(id);
        const field = animatableField(from, fieldPath, value)!;
        for (const shape of fittingShapes(field, from.space)) {
          await commit(from, planAnimate(from, fieldPath, field, shape));
          shapes.add(shape);
          // Every shape must pass, but the entries would soon fill the Node.
          expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
        }
        const last = owner(id);
        const first = last.node.motion?.[0]?.id;
        await commit(
          last,
          first
            ? planAddToTrack(last, fieldPath, field, first)
            : planAnimate(last, fieldPath, field, 'keyframes'),
        );
      }
      expect([...shapes].sort()).toEqual(['flicker', 'keyframes', 'pulse', 'sway']);
      const convert = async (plan: typeof planSaveReusable) => {
        const from = owner('spot');
        const converted = plan(from, from.node.motion![0]!.id);
        if (typeof converted === 'string') throw new Error(converted);
        await commit(from, converted);
      };
      await convert(planSaveReusable);
      expect(owner('spot').motionTracks.map((track) => track.id)).not.toContain('spot-position');
      await convert(planLocalCopy);
      const expected = useProjectStore.getState().admittedProject!;
      let revision = opened.workingRevision;
      for (const [, , patches] of fixture.patch.mock.calls)
        revision = accepted(
          binding.patch(
            handle,
            revision,
            JSON.stringify(patches.map(({ op, ...patch }) => ({ operation: op, ...patch }))),
          ),
        ).workingRevision;
      const replayed = accepted(binding.prepareCompleteWorking(handle, revision, ''));
      expect(replayed.completeProject.stages.world.data.motionTracks).toMatchObject(
        expected.stages.world!.data.motionTracks!,
      );
      expect(replayed.completeProject['motion-tracks']['spot-position'].data).toMatchObject(
        expected['motion-tracks']['spot-position']!.data,
      );
      accepted(
        binding.saveOwners(
          handle,
          revision,
          JSON.stringify(['stages/world', 'motion-tracks/spot-position']),
          false,
          'keep',
        ),
      );
      binding.close(handle);
      handle = undefined;
      for (const args of [
        ['validate'],
        ['package', 'export', '--output', path.join(scratch, 'animated.ntpkg')],
      ]) {
        const run = spawnSync(
          path.resolve(cli!),
          ['--no-daemon', '--json', '--project', root, ...args],
          { encoding: 'utf8', timeout: 60_000 },
        );
        expect(run.status, `${run.stdout}\n${run.stderr}`).toBe(0);
      }
    } finally {
      if (handle !== undefined) binding.close(handle);
      useProjectStore.getState().clearProject();
      useCommandStore.getState().resetCommandHistory();
      await rm(scratch, { recursive: true, force: true, maxRetries: 10 });
    }
  }, 120_000);
});
