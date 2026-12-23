# ComfyUI Workflows

How the editor finds, imports, checks and runs ComfyUI workflows. Commands for the terminal, including `run` and its
output rules, are in the [CLI reference](../CLI_COMMANDS.md).

## Main files

| Job | File |
| --- | --- |
| Manifest format, checks and binding | `editor/src/shared/comfyui-workflows.ts` |
| Guessing bindings during import | `editor/src/shared/comfyui-workflow-inference.ts`, `comfyui-metadata.ts` |
| Server settings, limits and server identity | `editor/src/shared/comfyui.ts` |
| Library: sources, copying, repair, verification | `editor/src/main/services/comfyui-workflow-library-service.ts` |
| Running a workflow | `comfyui-editor-run-adapter.ts` and `comfyui-run-service.ts` in `editor/src/main/services/` |
| Checking and uploading images | `comfyui-image-media-service.ts` beside them |
| Saving results as Assets | `native-comfyui-asset-publication.ts` beside them |
| ComfyUI Workflows tab | `editor/src/renderer/editors/comfyui/ComfyUiWorkflowsEditor.tsx` |
| Generate and Edit Image | `editor/src/renderer/editors/comfyui/ImageGenerationEditor.tsx` |
| Import dialog | `editor/src/renderer/editors/project/ComfyUiWorkflowImportDialog.tsx` |
| Command line | `tools/editor_tool/native_cli_comfyui.cpp` |

The editor runs workflows in TypeScript and the CLI in C++. A change to the manifest, verification, uploads, results or
the shared files below must be made in both, and tested in `tests/native_cli/comfyui.py` and `comfyui_run.py` as well.

## Where workflows come from

| Source | Location |
| --- | --- |
| Project | `workflows/` in the Project |
| User | `comfyui/workflows/` in the NovelTea user folder |
| Built-in | `editor/assets/comfyui/workflows/`, embedded in the CLI when it is built |

If several have the same `id`, the first in this order is used. The user folder is `~/.noveltea`, or
`NOVELTEA_USER_CONFIG_ROOT` if set, and the editor and CLI share it.

A package is a manifest and an exported workflow. The built-in ones cannot be changed, so copy one to the user or
Project source first. Code that acts on one package uses its `workflowKey`, such as `user:custom.manifest.json`, because
an `id` can exist in several sources.

The server URL, timeout and default workflow for each classification are in the user `config.json`, never in a Project.
If that file is invalid, both programs ignore it as a whole. A default workflow that is missing stays selected and is
marked unavailable. Turning ComfyUI on and how often to check the server are editor preferences.

## Importing a workflow

1. Build and test the workflow in ComfyUI.
2. Optionally give important nodes these titles, which make the guesses reliable: `noveltea.prompt`,
   `noveltea.negativePrompt`, `noveltea.model`, `noveltea.sourceImage`, `noveltea.width`, `noveltea.height`,
   `noveltea.seed`, `noveltea.steps`, `noveltea.cfg`, `noveltea.filenamePrefix` and `noveltea.output`. `noveltea.model` only names the model for
   display. It is not an input.
3. Export it with **File → Export Workflow (API)**. Ordinary ComfyUI save files are rejected and never converted.
4. Import it from the ComfyUI Workflows tab. Check the guessed inputs, choose the output nodes, set defaults and save.
   For anything other than image generation or editing, use **Edit generic manifest JSON**.

## Manifest

`ComfyUiWorkflowManifest` in `comfyui-workflows.ts` is the format. Only its exact current shape is accepted.

- The keys of `contract.inputs` and `contract.outputs` are public names that scripts use, so keep them stable. They need
  not match NovelTea's image terms.
- An input has a type, whether it is required, and optionally a default and a label. `bindings` connects it to one or
  more node inputs. Bindings also store the node's title and class, so that a changed node ID can be found again.
- An output has a media type, whether it is required, and `one` or `many`. `outputBindings` names its nodes, so that
  preview images are not imported. Only `image` outputs can run now. Others are listed but cannot run.
- `classification` is optional, such as `image.generate`. It selects defaults and the image tools, and unknown values are
  allowed. It never changes the inputs or outputs.

## Checking and repairing

- **Offline checks** cover the package, bindings and outputs. **Verification** asks the server's `/object_info` whether
  every needed node class and input exists.
- Successful verifications are cached by server, package hash and ComfyUI version. The editor and CLI must compute the
  same server identity (`comfyUiServerIdentity()`), because they share the cache. Refreshing in the editor skips cached
  successes, and `noveltea comfyui verify` always checks again.
- **Repair** fixes the bindings of a user or Project workflow and leaves the workflow file unchanged. If the workflow
  itself changed a lot, import it again.
- Copying an identical package does nothing. Copying a different one with the same `id` must replace it.

## Running from the editor

Generate Image and Edit Image need an open Project, because the results become Assets.

- The renderer sends the Project session, the workflow and the values, never a folder. Main finds the Project itself. If
  the Project closes or changes during a run, the run may no longer report progress or save anything.
- Edit Image sends an Asset ID. Main checks the file's location, size and hash, and passes a temporary copy to the
  uploader.
- A local image is uploaded only over plain HTTP to a literal loopback address, such as `http://127.0.0.1:8188`.
  `localhost`, HTTPS and other hosts are refused. Without a local image, any HTTP or HTTPS server works.
- Every result is downloaded and checked before any of them is saved, so a failed run leaves no partial results.
- Cancelling removes only this run's prompt from the queue. Never call `/interrupt`, which stops other jobs.
- Input sizes are limited by `COMFYUI_IPC_LIMITS`. The library also limits the size and number of packages it reads.

## Running from the command line

`noveltea comfyui run` follows the same rules for local images, checking results and cancelling. It runs in a
[disposable worker](../CLI_DAEMON.md) when the daemon is used.

- Choose the workflow by ID, or with `--type` and the default configured for that classification. One of them is required,
  and a missing default is an error. The CLI never picks another workflow.
- `--input name=value` is split at the first `=`. Unknown and repeated names are errors.
- Each output goes to one place. Without a route it becomes an Asset in `assets/generated/`, one for each image.
  `--output name=<path>` writes it to disk instead, and `--output <path>` works when there is only one output. Without a
  Project, every output needs a route.
- The path is a file for a `one` output and a folder for `many`. The folder must already exist. The file extension must
  match the returned image, because nothing is converted.
- The number of images must match the manifest: exactly one or at least one if required, and otherwise also none.
- `--force` replaces existing files named with `--output`. It never replaces an Asset.
- Files and Assets from one run are saved together. If saving one of them fails, the others are rolled back.

## Testing

The `comfyui-*.test.ts` files and `native-comfyui-publication.test.ts` in `editor/src/renderer/test/`, and
`ctest -R native_cli_comfyui` for the CLI.
