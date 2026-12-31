import { beforeEach, describe, expect, it } from 'vite-plus/test';
import { useCommandStore } from '@/commands/command-store';
import type { JsonValue } from '@/project/json-value';
import { startAuthoringDependencyGraphService } from '@/project/authoring-dependency-graph-runtime';
import { saveActiveSaveUnit } from '@/project/project-save-coordinator';
import { useProjectStore } from '@/project/project-store';
import { recordSaveUnitId, speechSaveUnitId } from '@/project/save-unit-registry';
import { useCloseGuardStore } from '@/workbench/close-guard-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { ROOT_GROUP_ID } from '@/workbench/workbench-model';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import {
  createAuthoringProject,
  type AuthoringProject,
} from '../../shared/project-schema/authoring-project';
import { defaultDialogueData } from '../../shared/project-schema/authoring-dialogues';
import { inlineTextContent } from '../../shared/project-schema/authoring-flow';
import { structuredMessageId } from '../../shared/authoring-structured-messages';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { publishNativeViewGraphFixture } from '../test-support/native-renderer-graph-fixture';
import { testTranslation } from './fixtures/localization-workflow';

const fingerprint = (digit: string) => `xxh3-128:${digit.repeat(32)}`;
const track = (dialogue: string, line: string, voiceCue: string, textLocale = 'en') => ({
  dialogue,
  line,
  voiceCue,
  textLocale,
  displayFingerprint: fingerprint('1'),
  spokenFingerprint: fingerprint('2'),
  markers: [
    { timeMs: 0, grapheme: 0, locked: true as const },
    { timeMs: 500, grapheme: 5 },
  ],
});
const sidecar = (...tracks: ReturnType<typeof track>[]) => ({
  recording: { fingerprint: fingerprint('0'), durationMs: 1000 },
  revealTimingTracks: tracks,
});

let blockId = '';
let messageId = '';

/** Two recordings of the Line `hello` in `intro`, and one unrelated Room. */
function speechProject(): AuthoringProject {
  const project = createAuthoringProject();
  for (const id of ['voice', 'voice-fr'])
    project.assets[id] = {
      id,
      label: id,
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: `assets/${id}.wav` },
        aliases: [],
        imageMetadata: null,
        speechSidecar: true,
      },
    };
  const data = defaultDialogueData('Intro');
  const block = data.blocks[0];
  if (block?.type !== 'sequence' || block.segments[0]?.type !== 'line')
    throw new Error('Expected a default Line.');
  blockId = block.id;
  Object.assign(block.segments[0], {
    id: 'hello',
    text: inlineTextContent('Hello.'),
    cues: [
      {
        id: 'say',
        kind: 'voice',
        position: { start: 0, order: 0 },
        asset: { $ref: { collection: 'assets', id: 'voice' } },
        pausePolicy: 'gameplay',
        gain: 1,
        pan: 0,
        waitForCompletion: false,
        skipBehavior: 'stop',
      },
    ],
  });
  project.dialogues.intro = { id: 'intro', label: 'Intro', data };
  messageId = structuredMessageId(`/dialogues/intro/data/blocks/@${blockId}/segments/@hello/text`);
  project.localization.locales.fr = { supported: false, parentLocale: null, fontStack: null };
  project.localization.translations.fr = {
    [messageId]: {
      ...testTranslation('Bonjour.'),
      dialogueCues: [{ id: 'say', position: { start: 0, order: 0 } }],
    },
  };
  project.speech = {
    voice: sidecar(track('intro', 'hello', 'say'), track('other', 'hello', 'say')),
    'voice-fr': sidecar(track('intro', 'hello', 'say', 'fr')),
  };
  return project;
}

const document = () => useProjectStore.getState().document as unknown as AuthoringProject;
const execute = (
  type: string,
  payload: object,
  originSaveUnitId = recordSaveUnitId('dialogues', 'intro'),
) =>
  useCommandStore.getState().executeCommandAsync({
    type,
    payload: payload as JsonValue,
    originSaveUnitId,
    persistencePolicy: originSaveUnitId.startsWith('structure:') ? 'auto-commit' : 'manual-save',
  });
/** Entity commands need a current semantic graph. */
const executeEntity = async (type: string, payload: { collection: string }) => {
  const stopGraph = startAuthoringDependencyGraphService();
  try {
    await publishNativeViewGraphFixture();
    return await execute(type, payload, `structure:${payload.collection}`);
  } finally {
    stopGraph();
  }
};
const undo = () => useCommandStore.getState().undoAsync();
const redo = () => useCommandStore.getState().redoAsync();
const patchTiming = (asset: string, value: unknown) =>
  useCommandStore.getState().executeCommandAsync({
    type: 'project.applyPatch',
    payload: [{ op: 'replace', path: `/speech/${asset}/revealTimingTracks`, value }] as JsonValue,
    originSaveUnitId: speechSaveUnitId(asset),
    persistencePolicy: 'manual-save',
  });

function tab(editorType: 'asset-detail' | 'dialogue-detail', id: string): WorkbenchTab {
  const collection = editorType === 'asset-detail' ? 'assets' : 'dialogues';
  return {
    id: `${collection}-${id}`,
    title: id,
    editorType,
    resource: {
      kind: 'record',
      stableId: `record:${collection}:${id}`,
      collection,
      entityId: id,
    },
  };
}

beforeEach(() => {
  useProjectStore.getState().clearProject();
  useCommandStore.getState().resetCommandHistory();
  useWorkbenchStore.getState().resetWorkbench();
  useCloseGuardStore.getState().clearPendingClose();
  globalThis.document.body.replaceChildren();
});

describe('Speech Sidecar renames', () => {
  it.each([
    {
      name: 'Line segment',
      type: 'dialogue.renameSegment',
      payload: { dialogueId: 'intro', segmentId: 'hello', nextId: 'greet' },
      line: 'greet',
      cue: 'say',
    },
    {
      name: 'Voice Cue',
      type: 'dialogue.renameCue',
      payload: { dialogueId: 'intro', segmentId: 'hello', cueId: 'say', nextId: 'speak' },
      line: 'hello',
      cue: 'speak',
    },
  ])('renames a $name everywhere as one undoable, atomic edit', async (testCase) => {
    const project = speechProject();
    const native = admitNativeRendererCommandFixture(project);
    const before = structuredClone(document());
    const timing = track('intro', testCase.line, testCase.cue);

    expect(await execute(testCase.type, testCase.payload)).toMatchObject({ ok: true });
    const renamed = structuredClone(document());
    // Only the name changes, and only for this Dialogue.
    expect(renamed.speech).toEqual({
      voice: sidecar(timing, track('other', 'hello', 'say')),
      'voice-fr': sidecar({ ...timing, textLocale: 'fr' }),
    });
    const [translation] = Object.values(renamed.localization.translations.fr!);
    expect(translation?.dialogueCues?.[0]?.id).toBe(testCase.cue);

    expect(await undo()).toMatchObject({ ok: true });
    expect(document()).toEqual(before);
    expect(await redo()).toMatchObject({ ok: true });
    expect(document()).toEqual(renamed);

    // Saving either side of the edit saves all of it.
    useWorkbenchStore.getState().openTab(tab('dialogue-detail', 'intro'));
    expect(await saveActiveSaveUnit()).toMatchObject({ success: true });
    expect(native.save.mock.calls.at(-1)?.[2]).toEqual(
      expect.arrayContaining(['record:dialogues:intro', 'speech:voice', 'speech:voice-fr']),
    );
  });

  it('moves the sidecar with a renamed Audio Asset and rewrites a renamed Dialogue', async () => {
    const native = admitNativeRendererCommandFixture(speechProject());
    const timing = document().speech!.voice;

    const asset = { collection: 'assets', fromId: 'voice', toId: 'greeting' };
    expect((await executeEntity('entity.renameId', asset)).diagnostics).toEqual([]);
    expect(document().speech).toMatchObject({ greeting: timing });
    expect(document().speech).not.toHaveProperty('voice');

    const committed = native.save.mock.calls.at(-1)?.[3]?.structuralPathsByOwner;
    expect(Object.keys(committed ?? {})).toEqual(
      expect.arrayContaining([
        'assets/voice',
        'assets/greeting',
        'speech/voice',
        'speech/greeting',
      ]),
    );

    const dialogue = { collection: 'dialogues', fromId: 'intro', toId: 'opening' };
    expect((await executeEntity('entity.renameId', dialogue)).diagnostics).toEqual([]);
    expect(document().speech).toEqual({
      greeting: sidecar(track('opening', 'hello', 'say'), track('other', 'hello', 'say')),
      'voice-fr': sidecar(track('opening', 'hello', 'say', 'fr')),
    });
  });

  it.each([
    ['dialogue.renameSegment', { dialogueId: 'intro', segmentId: 'hello', nextId: 'gone' }],
    [
      'dialogue.renameCue',
      { dialogueId: 'intro', segmentId: 'hello', cueId: 'say', nextId: 'lost' },
    ],
    ['entity.renameId', { collection: 'dialogues', fromId: 'intro', toId: 'absent' }],
    ['entity.renameId', { collection: 'assets', fromId: 'voice', toId: 'orphan' }],
  ])('%s refuses to join timing that already has the new name', async (type, payload) => {
    const project = speechProject();
    project.speech!['voice-fr'] = sidecar(
      track('intro', 'hello', 'say', 'fr'),
      track('intro', 'gone', 'say', 'fr'),
      track('intro', 'hello', 'lost', 'fr'),
      track('absent', 'hello', 'say', 'fr'),
    );
    project.speech!.orphan = sidecar();
    admitNativeRendererCommandFixture(project);
    const before = structuredClone(document());

    const result =
      'collection' in payload
        ? await executeEntity(type, payload as { collection: string })
        : await execute(type, payload);
    expect(result.ok).toBe(false);
    expect(result.diagnostics[0]?.message).toMatch(/already/);
    expect(document()).toEqual(before);
  });

  it.each([
    ['entity.deleteRecord', { collection: 'assets', entityId: 'voice-fr' }],
    ['asset.deleteAsset', { collection: 'assets', assetId: 'voice-fr' }],
  ])('%s removes the sidecar of an Audio Asset, and Undo restores it', async (type, payload) => {
    const project = speechProject();
    project.dialogues = {};
    admitNativeRendererCommandFixture(project);
    const timing = document().speech!['voice-fr'];
    expect((await executeEntity(type, payload)).diagnostics).toEqual([]);
    expect(document().speech).not.toHaveProperty('voice-fr');
    // This fixture has no Asset trash to restore the recording from.
    if (type === 'asset.deleteAsset') return;
    expect((await undo()).diagnostics).toEqual([]);
    expect(document().speech).toMatchObject({ 'voice-fr': timing });
  });
});

describe('speech Save unit', () => {
  it('saves only the timing under focus, and the Dialogue otherwise', async () => {
    const native = admitNativeRendererCommandFixture(speechProject());
    useWorkbenchStore.getState().openTab(tab('dialogue-detail', 'intro'));
    await patchTiming('voice', [track('intro', 'hello', 'say')]);
    await patchTiming('voice-fr', []);

    const waveform = globalThis.document.createElement('div');
    waveform.dataset.saveUnit = 'speech:voice';
    const marker = waveform.appendChild(globalThis.document.createElement('button'));
    globalThis.document.body.append(waveform);
    marker.focus();
    expect(await saveActiveSaveUnit()).toMatchObject({
      success: true,
      savedSaveUnitIds: ['speech:voice'],
    });
    expect(native.save.mock.calls.at(-1)?.[2]).toEqual('speech:voice');

    marker.blur();
    expect(await saveActiveSaveUnit()).toMatchObject({ status: 'nothing-to-save' });
    expect(native.save).toHaveBeenCalledTimes(1);
  });

  it('prompts only when the last of two views of unsaved timing closes', async () => {
    admitNativeRendererCommandFixture(speechProject());
    const views = [tab('dialogue-detail', 'intro'), tab('asset-detail', 'voice')];
    for (const view of views) useWorkbenchStore.getState().openTab(view);
    await patchTiming('voice', [track('intro', 'hello', 'say')]);

    const guard = useCloseGuardStore.getState();
    guard.requestCloseTab(ROOT_GROUP_ID, views[0]!.id);
    await expect.poll(() => useWorkbenchStore.getState().tabsById[views[0]!.id]).toBeUndefined();
    guard.requestCloseTab(ROOT_GROUP_ID, views[1]!.id);
    await expect.poll(() => useCloseGuardStore.getState().pendingClose).toBeTruthy();
    expect(useWorkbenchStore.getState().tabsById[views[1]!.id]).toBeDefined();
  });
});
