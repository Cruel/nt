import { describe, expect, it, vi } from 'vite-plus/test';
import { mkdtemp, mkdir, readFile, readdir, rm, symlink, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { ActiveProjectSessionService } from '../../main/services/active-project-session-service';
import { openNativeEditorProject } from '../../main/services/native-editor-project-open';
import { emptyEditorProjectState } from '../../shared/project-schema/editor-project-state';
import { projectWorkspaceLocalStateFile } from '../../shared/editor-local-state-file';

async function workspace() {
  const root = await mkdtemp(path.join(tmpdir(), 'native-open-contract-'));
  await writeFile(path.join(root, 'project.yaml'), 'schema: native-test\n');
  return root;
}

function nativeStub() {
  const savedProject = createAuthoringProject({ id: 'native-source', name: 'Native Source' });
  return {
    savedProject,
    admitFromNative: vi.fn(async (_projectSessionId: string) => ({
      savedProject,
      revision: 2,
      diagnostics: [] as Array<{
        code: string;
        severity: 'error' | 'warning' | 'info';
        path: string;
        sourcePath?: string;
        message: string;
      }>,
      sourceRevisions: {},
    })),
    recoveredContentProject: vi.fn(() => null),
    recoveredConflicts: vi.fn(() => ({})),
    recoveredTextSources: vi.fn(() => ({})),
    close: vi.fn(),
  };
}

async function admitIncumbent(
  sessions: ActiveProjectSessionService,
  projectFile: string,
  project: ReturnType<typeof createAuthoringProject>,
): Promise<string> {
  const generation = sessions.beginProjectActivation();
  const id = await sessions.stageNativeProjectFile(projectFile, generation);
  await sessions.acceptNativeProject(id, project);
  sessions.commitStagedNativeProject(id, generation);
  return id;
}

describe('native-only editor Open lifecycle', () => {
  it('shows only native-verified invalid YAML owners as raw source files', async () => {
    const root = await workspace();
    const sessions = new ActiveProjectSessionService();
    const native = nativeStub();
    const roomRoot = path.join(root, 'records', 'rooms');
    await mkdir(roomRoot, { recursive: true });
    const rawText = '# original source\nid: broken\ndata: [\n';
    await writeFile(path.join(roomRoot, 'broken.yaml'), rawText);
    await symlink('broken.yaml', path.join(roomRoot, 'alias.yaml'));
    const revision = 'xxh3-128:123456789012345678901234567890ab';
    sessions.setNativeSourceRevisionFor(() => revision);
    native.admitFromNative.mockResolvedValueOnce({
      savedProject: native.savedProject,
      revision: 2,
      diagnostics: [],
      sourceRevisions: {
        'records/rooms/broken.yaml': revision,
        'records/rooms/alias.yaml': revision,
        'records/unknown/hidden.yaml': revision,
      },
    });
    try {
      const opened = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        native,
      );
      expect(opened.success).toBe(true);
      const listed = await sessions.listProjectSourceFiles({
        projectSessionId: opened.projectSessionId!,
      });
      expect(listed.files.map((file) => file.id)).toEqual(['records/rooms/broken.yaml']);
      expect(listed.files[0].kind).toBe('yaml');
      const read = await sessions.read({
        projectSessionId: opened.projectSessionId!,
        entries: [
          {
            readKey: 'broken',
            projectRelativePath: 'records/rooms/broken.yaml',
            expectedContentHash: null,
          },
        ],
      });
      expect(read.entries[0]).toMatchObject({ status: 'ready', text: rawText });
    } finally {
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  });

  it('preserves the previous session on an attempted unverified Project handoff', async () => {
    const original = await workspace();
    const candidate = await workspace();
    const sessions = new ActiveProjectSessionService();
    const native = nativeStub();
    native.admitFromNative.mockRejectedValueOnce(new Error('Native candidate verification failed'));
    try {
      const originalId = await admitIncumbent(
        sessions,
        path.join(original, 'project.yaml'),
        native.savedProject,
      );
      const attempted = await openNativeEditorProject(
        candidate,
        sessions.beginProjectActivation(),
        sessions,
        native,
      );
      expect(attempted.success).toBe(false);
      expect(attempted.error).toMatch(/candidate verification failed/);
      expect(sessions.currentSessionId()).toBe(originalId);
      expect(native.admitFromNative).toHaveBeenCalledOnce();
      expect(native.close).toHaveBeenCalledOnce();
    } finally {
      sessions.dispose();
      await Promise.all(
        [original, candidate].map((root) => rm(root, { recursive: true, force: true })),
      );
    }
  });

  it('keeps the incumbent visible through native admission and promotes only after verification', async () => {
    const original = await workspace();
    const candidate = await workspace();
    const sessions = new ActiveProjectSessionService();
    const native = nativeStub();
    try {
      const originalId = await admitIncumbent(
        sessions,
        path.join(original, 'project.yaml'),
        native.savedProject,
      );
      native.admitFromNative.mockImplementationOnce(async (id) => {
        expect(sessions.currentSessionId()).toBe(originalId);
        expect(sessions.isCurrent(originalId)).toBe(true);
        expect(sessions.isCurrent(id)).toBe(true);
        expect(sessions.requireActiveProjectRoot(id)).toBe(candidate);
        return {
          savedProject: native.savedProject,
          revision: 2,
          diagnostics: [],
          sourceRevisions: {},
        };
      });
      const opened = await openNativeEditorProject(
        candidate,
        sessions.beginProjectActivation(),
        sessions,
        native,
      );
      expect(opened.success).toBe(true);
      expect(opened.projectSessionId).not.toBe(originalId);
      expect(sessions.currentSessionId()).toBe(opened.projectSessionId);
      expect(sessions.isCurrent(originalId)).toBe(false);
      expect(native.close).not.toHaveBeenCalled();
    } finally {
      sessions.dispose();
      await Promise.all(
        [original, candidate].map((root) => rm(root, { recursive: true, force: true })),
      );
    }
  });

  it('admits a Project with localization diagnostics instead of treating them as an Open failure', async () => {
    const root = await workspace();
    const sessions = new ActiveProjectSessionService();
    const native = nativeStub();
    native.admitFromNative.mockResolvedValueOnce({
      savedProject: native.savedProject,
      revision: 2,
      sourceRevisions: {},
      diagnostics: [
        {
          code: 'authoring.localization.named_message_missing',
          severity: 'error',
          path: '/rooms/director-completion-demo/data/description/source/key',
          sourcePath: 'records/rooms/director-completion-demo.yaml',
          message: "Named Message 'director_completion_demo.description' does not exist.",
        },
      ],
    });
    try {
      const response = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        native,
      );
      expect(response.success).toBe(true);
      expect(response.nativeWorkingRevision).toBe(2);
      expect(response.diagnostics).toEqual([
        expect.objectContaining({
          code: 'authoring.localization.named_message_missing',
          category: 'Project validation',
          path: '/rooms/director-completion-demo/data/description/source/key',
          sourcePath: 'records/rooms/director-completion-demo.yaml',
        }),
      ]);
      expect(sessions.currentSessionId()).toBe(response.projectSessionId);
      expect(native.close).not.toHaveBeenCalled();
    } finally {
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  });

  it('rejects native Project admission without retrying the TypeScript reader', async () => {
    const root = await workspace();
    const sessions = new ActiveProjectSessionService();
    const native = nativeStub();
    native.admitFromNative.mockRejectedValueOnce(new Error('Native Project admission rejected'));
    try {
      const response = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        native,
      );
      expect(response.success).toBe(false);
      expect(response.error).toMatch(/Native Project admission rejected/);
      expect(native.admitFromNative).toHaveBeenCalledOnce();
      expect(sessions.currentSessionId()).toBeNull();
      expect(native.close).toHaveBeenCalledOnce();
    } finally {
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  });

  it('publishes only native Project content and an admitted identity with no TS workspace', async () => {
    const root = await workspace();
    const sessions = new ActiveProjectSessionService();
    const native = nativeStub();
    try {
      const response = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        native,
      );
      expect(response.success).toBe(true);
      expect(response.contentProject).toEqual(native.savedProject);
      expect(response.nativeWorkingRevision).toBe(2);
      expect(response.editorState?.chapters).toEqual(native.savedProject.editor.chapters);
      expect(sessions.currentProjectIdentity()).toEqual({
        id: 'native-source',
        name: 'Native Source',
      });
      expect('requireActiveWorkspace' in sessions).toBe(false);
    } finally {
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  });

  it('opens the saved Project and archives corrupt local recovery without falling back to a TS reader', async () => {
    const root = await workspace();
    const sessions = new ActiveProjectSessionService();
    const native = nativeStub();
    try {
      const dirname = path.join(root, '.noveltea', 'editor');
      await mkdir(dirname, { recursive: true });
      const filename = path.join(dirname, 'state.json');
      await writeFile(filename, '{bad json');
      const result = await openNativeEditorProject(
        path.join(root, 'project.yaml'),
        sessions.beginProjectActivation(),
        sessions,
        native,
      );
      expect(result.success).toBe(true);
      expect(sessions.currentSessionId()).toBe(result.projectSessionId);
      expect(native.close).not.toHaveBeenCalled();
      expect(result.diagnostics).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            code: 'editor.recovery.local-quarantined',
            severity: 'warning',
          }),
        ]),
      );
      const archives = (await readdir(dirname)).filter((name) =>
        name.startsWith('state.json.quarantine-'),
      );
      expect(archives).toHaveLength(1);
      expect(await readFile(path.join(dirname, archives[0]!), 'utf8')).toBe('{bad json');
    } finally {
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  });

  it('opens after a crash leaves renderer patches but an empty native checkpoint, preserving the original recovery', async () => {
    const root = await workspace();
    const sessions = new ActiveProjectSessionService();
    const native = nativeStub();
    try {
      const directory = path.join(root, '.noveltea', 'editor');
      await mkdir(directory, { recursive: true });
      const state = emptyEditorProjectState();
      state.previewLocale = 'ja';
      state.recovery.saveUnitsById['project:settings'] = {
        sequence: 3,
        patches: [{ op: 'replace', path: '/project/name', value: 'Orphaned unsaved name' }],
        affectedPaths: ['/project/name'],
        pendingRawInputByPath: { '/project/name': { value: 'unfinished input' } },
        atomicTransactionGroupIds: [],
      };
      const original = projectWorkspaceLocalStateFile(state);
      await writeFile(path.join(directory, 'state.json'), original);
      const result = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        native,
      );
      expect(result.success, result.error).toBe(true);
      expect(result.contentProject).toMatchObject({ project: { name: 'Native Source' } });
      expect(result.nativeRecoveredContentProject).toBeUndefined();
      expect(result.editorState?.previewLocale).toBe('ja');
      expect(result.editorState?.recovery.saveUnitsById['project:settings']).toMatchObject({
        patches: [],
        pendingRawInputByPath: { '/project/name': { value: 'unfinished input' } },
      });
      expect(result.diagnostics).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            code: 'editor.recovery.local-quarantined',
            severity: 'warning',
          }),
        ]),
      );
      const archives = (await readdir(directory)).filter((name) =>
        name.startsWith('state.json.quarantine-'),
      );
      expect(archives).toHaveLength(1);
      expect(await readFile(path.join(directory, archives[0]!), 'utf8')).toBe(original);
      const reopened = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        native,
      );
      expect(reopened.success).toBe(true);
      expect(reopened.diagnostics.some((d) => d.code === 'editor.recovery.local-quarantined')).toBe(
        false,
      );
      expect(reopened.editorState?.previewLocale).toBe('ja');
      expect(await readFile(path.join(root, 'project.yaml'), 'utf8')).toBe('schema: native-test\n');
    } finally {
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  });
});
