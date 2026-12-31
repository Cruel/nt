import path from 'node:path';
import { cp, mkdtemp, readFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { expect, it } from 'vite-plus/test';
import { ActiveProjectSessionService } from '../../main/services/active-project-session-service';
import { NativeAuthoringSessionBridge } from '../../main/services/native-authoring-session-bridge';
import { NativeAuthoringWorkingProject } from '../../main/services/native-authoring-working-project';
import { NativeEditorSessionController } from '../../main/services/native-editor-session-controller';
import { speechSidecarSchema } from '../../shared/project-schema/authoring-speech';

const addonPath = process.env.NOVELTEA_AUTHORING_NODE_ADDON;
const featureLab = path.resolve(process.cwd(), '../tests/projects/feature-lab');
const asset = 'court-voice-en';

// The editor writes these fingerprints into tracks. If they differ from what validation computes,
// every track made in the editor is silently left out of the game.
it.skipIf(!addonPath)(
  'reports the fingerprints that make a timing track current',
  async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-speech-text-'));
    await cp(featureLab, root, {
      recursive: true,
      filter: (candidate) => !candidate.split(path.sep).includes('.noveltea'),
    });
    const sessions = new ActiveProjectSessionService();
    const bridge = new NativeAuthoringSessionBridge(sessions, {
      addonPath: addonPath!,
      workerScript: path.resolve(
        process.cwd(),
        'dist-electron/authoring-worker/native-authoring-worker.cjs',
      ),
      pollIntervalMs: 100,
    });
    const controller = new NativeEditorSessionController(
      sessions,
      bridge,
      new NativeAuthoringWorkingProject(bridge),
    );
    try {
      const generation = sessions.beginProjectActivation();
      const id = await sessions.stageNativeProjectFile(path.join(root, 'project.yaml'), generation);
      const admitted = await controller.admitFromNative(id);
      await sessions.acceptNativeProject(id, admitted.savedProject);
      sessions.commitStagedNativeProject(id, generation);

      const sidecar = speechSidecarSchema.parse(
        JSON.parse(await readFile(path.join(root, `speech/${asset}.json`), 'utf8')),
      );
      expect(sidecar.revealTimingTracks.length).toBeGreaterThan(0);
      for (const track of sidecar.revealTimingTracks) {
        const { dialogue, line, voiceCue, textLocale } = track;
        const reply = await controller.speechText(id, asset, {
          dialogue,
          line,
          voiceCue,
          textLocale,
        });
        expect(reply).toMatchObject({
          error: null,
          speechText: {
            displayFingerprint: track.displayFingerprint,
            spokenFingerprint: track.spokenFingerprint,
            recordingFingerprint: sidecar.recording.fingerprint,
          },
        });
        expect(reply.speechText!.units).toHaveLength(track.markers.at(-1)!.grapheme);
      }

      const { dialogue, line, textLocale } = sidecar.revealTimingTracks[0]!;
      const missing = await controller.speechText(id, asset, {
        dialogue,
        line,
        voiceCue: 'no-such-cue',
        textLocale,
      });
      expect(missing).toMatchObject({ speechText: null, error: expect.any(String) });
    } finally {
      await bridge.closeAndWait();
      await rm(root, { recursive: true, force: true });
    }
  },
  60_000,
);
