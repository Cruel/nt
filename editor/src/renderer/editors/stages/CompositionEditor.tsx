import { useMemo, useState } from 'react';
import { useProjectStore } from '@/project/project-store';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import { CompositionInputControl, type CompositionValue } from './CompositionInputControl';
import { CompositionNumericField, isNumericInput } from './CompositionNumericField';
import type { ParameterValue } from './parameter-control';
import { CompositionContractPanel } from './CompositionContractPanel';
import { valueMatches } from './composition-contract-editing';
import { StageEditor } from './StageEditor';

/** Standalone Composition editing shares the native spatial viewport, with a
 * distinct owner and a purely ephemeral preview-space / input context. */
export function CompositionEditor({ tab }: WorkbenchEditorProps) {
  const id = tab.resource?.entityId ?? '';
  const project = useProjectStore((state) => state.admittedProject);
  const record = project?.compositions[id];
  const [space, setSpace] = useState<'canvas-2d' | 'world-3d'>('canvas-2d');
  const [testInputs, setTestInputs] = useState<Record<string, CompositionValue>>({});
  // A drag previews here, so that cancelling it leaves the chosen test value alone.
  const [liveInput, setLiveInput] = useState<Record<string, CompositionValue>>({});
  // Do not change the input object on an unrelated transform publication.
  const declarations = record?.data.inputs;
  const effectiveInputKey = JSON.stringify(
    Object.fromEntries(
      Object.entries({ ...testInputs, ...liveInput }).filter(([name, value]) => {
        const declaration = declarations?.[name];
        return !!project && !!declaration && valueMatches(declaration, value, project);
      }),
    ),
  );
  const effectiveTestInputs = useMemo(
    () => JSON.parse(effectiveInputKey) as Record<string, CompositionValue>,
    [effectiveInputKey],
  );
  const setTestInput = (name: string, value: CompositionValue) => {
    setLiveInput({});
    setTestInputs((previous) => ({ ...previous, [name]: value }));
  };
  if (!record || !project)
    return <p className="p-4 text-sm text-muted-foreground">Composition not found.</p>;
  return (
    <StageEditor
      tab={tab}
      composition={{
        space,
        setSpace,
        testInputs: effectiveTestInputs,
        inspector: (selection, onError, readOnlySelection, onOpenUse) =>
          readOnlySelection ? null : (
            <div className="mt-4 space-y-3">
              <CompositionContractPanel
                key={id}
                tabId={tab.id}
                id={id}
                data={record.data}
                project={project}
                selection={selection}
                onError={onError}
                onOpenUse={onOpenUse}
              />
              {!selection && <h2 className="text-xs font-medium">Test inputs</h2>}
              {!selection &&
                Object.entries(record.data.inputs ?? {}).map(([name, declaration]) => (
                  <div key={name} className="space-y-1">
                    {isNumericInput(declaration) ? (
                      <CompositionNumericField
                        declaration={declaration}
                        label={declaration.label ?? name}
                        value={
                          (valueMatches(declaration, testInputs[name], project)
                            ? testInputs[name]
                            : declaration.default) as ParameterValue
                        }
                        onScrub={(value) => setLiveInput({ [name]: value })}
                        onScrubCancel={() => setLiveInput({})}
                        onCommit={(value) => setTestInput(name, value)}
                      />
                    ) : (
                      <CompositionInputControl
                        name={name}
                        declaration={declaration}
                        value={effectiveTestInputs[name] ?? declaration.default}
                        project={project}
                        onValue={(value) => setTestInput(name, value)}
                      />
                    )}
                    {Object.hasOwn(testInputs, name) && (
                      <button
                        type="button"
                        className="text-xs text-muted-foreground"
                        onClick={() =>
                          setTestInputs((previous) => {
                            const next = { ...previous };
                            delete next[name];
                            return next;
                          })
                        }
                      >
                        Reset {declaration.label ?? name}
                      </button>
                    )}
                  </div>
                ))}
            </div>
          ),
      }}
    />
  );
}
