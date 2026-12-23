# Project Settings

The tab for settings that belong to the game. The editor's own preferences, such as theme and shortcuts, are on the
separate Settings page.

## Main files

| Job | File |
| --- | --- |
| The editor, its categories and navigation targets | `editor/src/renderer/editors/project/ProjectSettingsEditor.tsx` |
| Profiles, Input Actions and Rollback | `PlayerLoopSettingsEditors.tsx` beside it |
| Session Stages | `SessionStagesEditor.tsx` beside it |
| The Project changes for each setting | `editor/src/renderer/project/project-settings-operations.ts` |
| Saving automatically | `editor/src/renderer/project/project-configuration-autosave.ts` |
| Which paths this tab saves | `PROJECT_SETTINGS_OWNED_PATHS` in `editor/src/renderer/project/save-unit-registry.ts` |
| Fields and defaults | `authoring-project.ts`, `authoring-project-settings.ts` and `authoring-project-identity.ts` in `editor/src/shared/project-schema/` |

[Project](../../engine/PROJECT.md) explains what the settings mean to the engine.

## Add a setting

1. Add the field and its default to the schema. Follow
   [the record change route](../../engine/RECORD_CHANGE_ROUTE.md) for native validation, the compiled Project and the
   runtime.
2. If it is not under a path in `PROJECT_SETTINGS_OWNED_PATHS`, add it there, or it will not be saved with this tab.
3. Add its change to `project-settings-operations.ts` and its control to the matching category.
4. Add its path to `PROJECT_SETTINGS_FIELD_ANCHORS`, so that diagnostics can link to it. Also check
   `projectSettingsCategoryForTarget()`: an unmatched `projectSettings.field.*` target opens App Identity, and any
   other opens Status.
5. Test it in `project-settings-editor.test.tsx` and `project-settings-operations.test.ts`.

## Editing and saving

There is no Apply button. Each edit is an undoable command and shows at once.

- **Invalid values that fit the field's type are kept**, such as an empty required name, a malformed color or a
  missing reference. They show as errors in Problems and on the field, and are never changed or reverted for the
  author.
- **Text that is not yet a number**, such as `-` or `1.`, is kept as pending input for that field. It survives closing
  the Project, and blocks saving only this tab.
- Changing a mode may replace fields that the new mode does not use in the same command, so the Project is never
  briefly invalid. Values of a hidden mode stay stored. For example, `Cut` hides the transition duration but keeps it.

Project Settings and export profiles save themselves shortly after the last edit is acknowledged. Autosave:

- saves only its own save unit, never other dirty records
- does not show the unsaved dot. The dot means that the author must act: a save failed or is blocked, or changes were
  recovered from an earlier session.
- never saves recovered changes just because the Project opened
- stops on invalid input, a conflict with the disk, or a change that also belongs to another save unit

`Ctrl+S` saves this tab at once. [Saving and recovery](PROJECT_SAVE_UNITS_AND_RECOVERY.md) has the full rules, and
[the diagnostic matrix](PROJECT_VALIDATION_DIAGNOSTIC_MATRIX.md) lists the errors.

## Rules for single settings

- **Startup:** the entrypoint is a Room, Scene or Dialogue. The Bootstrap Module is a Script Module, so there is no
  startup Lua in the settings. A missing entrypoint is a warning while editing and an error in export.
- **System Layouts and fonts:** an empty role uses the engine's built-in Layout, and an empty font uses the built-in
  font. Neither is an error. Default font and fallbacks belong to Typography, and a language can replace the fallbacks
  in Localization.
- **Reference resolution:** changing it asks for confirmation and changes only the width and height. Aspect ratio and
  orientation are derived.
- **UI and text scale:** an enabled range must include `1.0`. Turning a range off keeps its values.
- **Starting inventory:** removing a row moves that Interactable Instance to `unplaced`. It does not delete it.
- **Named cursors:** the image must be static and at most 128 × 128, with the hotspot inside it. Renaming one updates
  the Project's references, including Layout styles and Lua calls with a fixed name, in one command. Lua names built at
  runtime are reported as a risk. A used cursor cannot be deleted, except with **Force Delete**, which leaves the
  references broken so that validation reports them.
- **Voice languages:** edited in Localization, because they are saved with it.
- **Identity:** changing the application ID or save namespace after an export needs confirmation when exporting, because
  players' saves may move. The last exported identity is local editor data and does not make the Project dirty.
- **Distribution notices:** see [package export](../../runtime/PACKAGE_EXPORT.md).
- **Asset memory policies:** see [asset memory](../../assets/ASSET_MEMORY_PROFILES.md).

## ComfyUI

The Integrations category shows how many workflows the Project can use and opens the ComfyUI Workflows tab. Server
settings, default workflows and the shared library belong to the user, so never write them into the Project. See
[ComfyUI workflows](../comfyui/WORKFLOW_IMPORT.md).
