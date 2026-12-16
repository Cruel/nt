import { describe, expect, it } from 'vite-plus/test';
import { mkdtemp, mkdir, readFile, readdir, rm, symlink, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { emptyEditorProjectState } from '../../shared/project-schema/editor-project-state';
import { EDITOR_LOCAL_STATE_SCHEMA } from '../../shared/project-workspace/project-workspace-contracts';
import { readNativeEditorLocalState } from '../../main/services/native-editor-local-state';
import { saveProjectEditorMetadata } from '../../main/services/project-editor-metadata-service';
import { guardNativeEditorProjectAuthority } from '../../shared/project-workspace/legacy-project-authority-guard';

describe('native Project Open local-only editor recovery', () => {
  it('overlays a newer accepted CLI export identity without changing editor-owned recovery bytes', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-cli-identity-'));
    try {
      const project = createAuthoringProject({ id: 'native-local', name: 'Native Local' });
      const state = emptyEditorProjectState();
      state.previewLocale = 'ja';
      state.recovery.sequence = 23;
      state.lastSuccessfulPlatformExportIdentity = {
        applicationId: 'org.example.old',
        saveNamespace: 'old',
        completedAt: '2026-10-01T00:00:00.000Z',
      };
      const directory = path.join(root, '.noveltea', 'editor');
      await mkdir(directory, { recursive: true });
      const { chapters: _chapters, tags: _tags, recordMetadata: _metadata, ...local } = state;
      const original = JSON.stringify({ ...local, schema: EDITOR_LOCAL_STATE_SCHEMA });
      await writeFile(path.join(directory, 'state.json'), original);
      await writeFile(
        path.join(directory, 'platform-export-identity.json'),
        JSON.stringify({
          format: 'noveltea.platform-export-identity',
          applicationId: 'org.example.new',
          saveNamespace: 'new',
          completedAt: '2026-10-26T12:00:00.123Z',
        }),
      );
      const recovered = await readNativeEditorLocalState(root, project);
      expect(recovered.lastSuccessfulPlatformExportIdentity?.applicationId).toBe('org.example.new');
      expect(recovered.recovery.sequence).toBe(23);
      expect(recovered.previewLocale).toBe('ja');
      expect(await readFile(path.join(directory, 'state.json'), 'utf8')).toBe(original);
      state.lastSuccessfulPlatformExportIdentity = {
        applicationId: 'org.example.latest-editor',
        saveNamespace: 'latest',
        completedAt: '2026-10-27T12:00:00.000Z',
      };
      await writeFile(
        path.join(directory, 'state.json'),
        JSON.stringify({
          ...local,
          lastSuccessfulPlatformExportIdentity: state.lastSuccessfulPlatformExportIdentity,
          schema: EDITOR_LOCAL_STATE_SCHEMA,
        }),
      );
      expect(
        (await readNativeEditorLocalState(root, project)).lastSuccessfulPlatformExportIdentity
          ?.applicationId,
      ).toBe('org.example.latest-editor');
    } finally {
      await rm(root, { recursive: true, force: true });
    }
  });

  it('persists local view/recovery state with legacy authority disabled and leaves native dirty work untouched', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-save-local-'));
    const release = guardNativeEditorProjectAuthority();
    try {
      const project = createAuthoringProject({ id: 'native-local', name: 'Native Local' });
      const state = emptyEditorProjectState();
      state.previewLocale = 'ja';
      state.recovery.sequence = 7;
      state.recovery.saveUnitsById['project-settings'] = {
        sequence: 7,
        patches: [],
        affectedPaths: ['/settings/window/width'],
        pendingRawInputByPath: { '/settings/window/width': { value: 'unfinished input' } },
        atomicTransactionGroupIds: [],
      };
      await mkdir(path.join(root, '.noveltea', 'editor'), { recursive: true });
      const nativeDirty = path.join(root, '.noveltea', 'editor', 'native-dirty-state.json');
      const checkpoint = 'native checkpoint is independently owned';
      await writeFile(nativeDirty, checkpoint);
      const saved = await saveProjectEditorMetadata(root, state);
      expect(saved.success, saved.error).toBe(true);
      const recovered = await readNativeEditorLocalState(root, project);
      expect(recovered.previewLocale).toBe('ja');
      expect(recovered.recovery).toEqual(state.recovery);
      expect(await readFile(nativeDirty, 'utf8')).toBe(checkpoint);
    } finally {
      release();
      await rm(root, { recursive: true, force: true });
    }
  });

  it('uses tracked native editor.yaml organization even when a local recovery file exists', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-local-'));
    try {
      const project = createAuthoringProject({ id: 'native-local', name: 'Native Local' });
      project.editor.chapters.records.chapter = { id: 'chapter', label: 'Native chapter' };
      const {
        chapters: _chapters,
        tags: _tags,
        recordMetadata: _metadata,
        ...local
      } = emptyEditorProjectState();
      const bytes = JSON.stringify({
        ...local,
        schema: EDITOR_LOCAL_STATE_SCHEMA,
        previewLocale: 'ja',
        recovery: { sequence: 7, saveUnitsById: {} },
      });
      await mkdir(path.join(root, '.noveltea', 'editor'), { recursive: true });
      await writeFile(path.join(root, '.noveltea', 'editor', 'state.json'), bytes);
      const state = await readNativeEditorLocalState(root, project);
      expect(state.chapters).toEqual(project.editor.chapters);
      expect(state.recordMetadata).toEqual(project.editor.recordMetadata);
      expect(state.previewLocale).toBe('ja');
      expect(state.recovery.sequence).toBe(7);
    } finally {
      await rm(root, { recursive: true, force: true });
    }
  });

  it('rejects even contained recovery-directory links rather than persisting state that native Open cannot recover', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-linked-local-'));
    const release = guardNativeEditorProjectAuthority();
    try {
      const target = path.join(root, '.noveltea', 'recovery-store');
      await mkdir(target, { recursive: true });
      const filename = path.join(target, 'state.json');
      await writeFile(filename, 'existing recovery');
      await symlink(target, path.join(root, '.noveltea', 'editor'), 'junction');
      const saved = await saveProjectEditorMetadata(root, emptyEditorProjectState());
      expect(saved.success).toBe(false);
      expect(await readFile(filename, 'utf8')).toBe('existing recovery');
    } finally {
      release();
      await rm(root, { recursive: true, force: true });
    }
  });

  it('opens with defaults after preserving incompatible local state', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-invalid-'));
    try {
      const project = createAuthoringProject({ id: 'native-local', name: 'Native Local' });
      expect(await readNativeEditorLocalState(root, project)).toEqual(project.editor);
      await mkdir(path.join(root, '.noveltea', 'editor'), { recursive: true });
      const filename = path.join(root, '.noveltea', 'editor', 'state.json');
      const corrupt = '{"schema":"unknown","recovery":{"sequence":11}}';
      await writeFile(filename, corrupt);
      const warnings: string[] = [];
      expect(
        await readNativeEditorLocalState(root, project, (warning) => warnings.push(warning)),
      ).toEqual(project.editor);
      expect(warnings).toHaveLength(1);
      const archives = (await readdir(path.dirname(filename))).filter((name) =>
        name.startsWith('state.json.quarantine-'),
      );
      expect(archives).toHaveLength(1);
      expect(await readFile(path.join(path.dirname(filename), archives[0]!), 'utf8')).toBe(corrupt);
      expect(
        await readNativeEditorLocalState(root, project, (warning) => warnings.push(warning)),
      ).toEqual(project.editor);
      expect(warnings).toHaveLength(1);
    } finally {
      await rm(root, { recursive: true, force: true });
    }
  });

  it('persists save-unit attribution and pending input without a competing content journal', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-content-authority-'));
    try {
      const project = createAuthoringProject({ id: 'native-local', name: 'Native Local' });
      const state = emptyEditorProjectState();
      state.recovery.saveUnitsById['project:settings'] = {
        sequence: 1,
        patches: [{ op: 'replace', path: '/project/name', value: 'Acknowledged name' }],
        affectedPaths: ['/project/name'],
        pendingRawInputByPath: { '/project/name': { value: 'unfinished input' } },
        atomicTransactionGroupIds: ['native-transaction'],
      };
      const saved = await saveProjectEditorMetadata(root, state);
      expect(saved.success, saved.error).toBe(true);
      // The response remains the live renderer snapshot, not a replacement
      // for its current dirty indicators.
      expect(saved.editorState?.recovery).toEqual(state.recovery);
      const recovered = await readNativeEditorLocalState(root, project);
      expect(recovered.recovery.saveUnitsById['project:settings']).toEqual({
        ...state.recovery.saveUnitsById['project:settings'],
        patches: [],
      });
    } finally {
      await rm(root, { recursive: true, force: true });
    }
  });

  it('preserves a divergent text buffer and projects the acknowledged native source', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-text-authority-'));
    try {
      const project = createAuthoringProject({ id: 'native-local', name: 'Native Local' });
      const state = emptyEditorProjectState();
      const source = 'scripts/helper.lua';
      const revision = `xxh3-128:${'a'.repeat(32)}` as const;
      state.sourceRecoveryById[source] = {
        file: { id: source, displayPath: source, projectRelativePath: source, kind: 'lua' },
        text: 'renderer buffer',
        baseText: 'saved text',
        baseContentHash: revision,
      };
      const directory = path.join(root, '.noveltea', 'editor');
      await mkdir(directory, { recursive: true });
      const { chapters: _chapters, tags: _tags, recordMetadata: _metadata, ...local } = state;
      const bytes = JSON.stringify({ ...local, schema: EDITOR_LOCAL_STATE_SCHEMA });
      await writeFile(path.join(directory, 'state.json'), bytes);
      const warnings: string[] = [];
      const textSources = { [source]: { text: 'native buffer', diskRevision: revision } };
      const recovered = await readNativeEditorLocalState(
        root,
        project,
        (warning) => warnings.push(warning),
        textSources,
      );
      expect(recovered.sourceRecoveryById[source]?.text).toBe('native buffer');
      expect(warnings).toHaveLength(1);
      const archives = (await readdir(directory)).filter((name) =>
        name.startsWith('state.json.quarantine-'),
      );
      expect(archives).toHaveLength(1);
      expect(await readFile(path.join(directory, archives[0]!), 'utf8')).toBe(bytes);
      await readNativeEditorLocalState(
        root,
        project,
        (warning) => warnings.push(warning),
        textSources,
      );
      expect(warnings).toHaveLength(1);
    } finally {
      await rm(root, { recursive: true, force: true });
    }
  });
});
