import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { projectEdits } from '@/commands/project-editing';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import { useProjectStore } from '@/project/project-store';
import { useProjectSourceStore } from '@/project/project-source-store';
import { parseScriptModuleData } from '../../../shared/project-schema/authoring-script-modules';
import { authoringProjectFromDocument } from '@/editors/interactions/InteractionProgramEditor';
import { buildProjectSourceTab, type WorkbenchEditorProps } from '@/workbench/editor-registry';
import { useWorkbenchStore } from '@/workbench/workbench-store';

export function ScriptModuleEditor({ tab }: WorkbenchEditorProps) {
  const document = useProjectStore((state) => state.document);
  const projectSessionId = useProjectStore((state) => state.projectSessionId);
  const project = authoringProjectFromDocument(document);
  const id = tab.resource?.entityId;
  const record = id && project ? project.scripts[id] : null;
  const data = parseScriptModuleData(record?.data);
  const sourceFile = useProjectSourceStore((state) =>
    projectSessionId && state.projectSessionId === projectSessionId
      ? state.files.find((file) => file.kind === 'lua' && file.id === data?.source.path)
      : undefined,
  );
  const openTab = useWorkbenchStore((state) => state.openTab);
  if (!project || !id || !record || !data)
    return <div className="p-4 text-sm text-muted-foreground">Script Module record not found.</div>;
  const commit = (next: typeof data) =>
    projectEdits.execute({
      type: 'script.replaceData',
      label: 'Update Script Module',
      payload: { scriptId: id, data: next },
      originSaveUnitId: recordSaveUnitId('scripts', id),
      persistencePolicy: 'manual-save',
    });
  return (
    <div className="h-full overflow-auto bg-background p-4">
      <div className="mb-4 flex flex-wrap gap-2">
        <h2 className="text-lg font-semibold">{record.label}</h2>
        <Badge variant="outline">{id}</Badge>
      </div>
      <div className="space-y-3">
        <div className="space-y-1">
          <Label htmlFor="script-module-source-path">Project-relative Lua path</Label>
          <Input
            id="script-module-source-path"
            value={data.source.path}
            onChange={(event) =>
              commit({
                ...data,
                source: { kind: 'project-file', path: event.currentTarget.value },
              })
            }
          />
          <p className="text-xs text-muted-foreground">
            Source files must remain under scripts/ and use a .lua extension.
          </p>
        </div>
        {sourceFile ? (
          <Button variant="outline" onClick={() => openTab(buildProjectSourceTab(sourceFile))}>
            Open Lua file
          </Button>
        ) : null}
      </div>
    </div>
  );
}
