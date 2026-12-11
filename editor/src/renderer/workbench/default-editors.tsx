import {
  BookOpen,
  Clapperboard,
  DoorOpen,
  FileCode,
  Image,
  Images,
  Languages,
  Layers,
  ListChecks,
  MessageSquareText,
  MonitorPlay,
  Palette,
  Puzzle,
  Settings,
  SlidersHorizontal,
  Tags,
  Type,
  User,
  Workflow,
} from 'lucide-react';
import { ArchetypeEditor } from '@/editors/archetypes/ArchetypeEditor';
import { AssetEditor } from '@/editors/assets/AssetEditor';
import { AssetLibraryEditor } from '@/editors/assets/AssetLibraryEditor';
import { CharacterEditor } from '@/editors/characters/CharacterEditor';
import { InteractableEditor } from '@/editors/interactables/InteractableEditor';
import { ImageGenerationEditor } from '@/editors/comfyui/ImageGenerationEditor';
import { ComfyUiWorkflowsEditor } from '@/editors/comfyui/ComfyUiWorkflowsEditor';
import { DialogueEditor } from '@/editors/dialogues/DialogueEditor';
import { LayoutEditor } from '@/editors/layouts/LayoutEditor';
import { LocalizationEditor } from '@/editors/localization/LocalizationEditor';
import { MaterialEditor } from '@/editors/materials/MaterialEditor';
import { MaterialsLibraryEditor } from '@/editors/materials/MaterialsLibraryEditor';
import { PlaceholderEntityEditor } from '@/editors/placeholder/PlaceholderEntityEditor';
import { AnimationEditor } from '@/editors/animations/AnimationEditor';
import { InteractionEditor } from '@/editors/interactions/InteractionEditor';
import { MapEditor } from '@/editors/maps/MapEditor';
import { ScriptModuleEditor } from '@/editors/scripts/ScriptModuleEditor';
import { SourceFileEditor } from '@/editors/source/SourceFileEditor';
import { CandidateRepairEditor } from '@/editors/source/CandidateRepairEditor';
import { EngineShaderSourceEditor } from '@/editors/source/EngineShaderSourceEditor';
import { VerbEditor } from '@/editors/verbs/VerbEditor';
import { RoomEditor } from '@/editors/rooms/RoomEditor';
import { StageEditor } from '@/editors/stages/StageEditor';
import { CompositionEditor } from '@/editors/stages/CompositionEditor';
import { MotionTrackPresetEditor } from '@/editors/stages/MotionTrackTimeline';
import { SceneEditor } from '@/editors/scenes/SceneEditor';
import { TestsEditor } from '@/editors/tests/TestsEditor';
import { TestSuiteEditor } from '@/editors/tests/TestSuiteEditor';
import { TraitsEditor } from '@/editors/traits/TraitsEditor';
import { TypographyEditor } from '@/editors/typography/TypographyEditor';
import { EnginePreviewEditor } from '@/editors/preview/EnginePreviewEditor';
import { FullGamePreviewEditor } from '@/editors/preview/FullGamePreviewEditor';
import { ChaptersEditor } from '@/editors/project/ChaptersEditor';
import { ProjectSettingsEditor } from '@/editors/project/ProjectSettingsEditor';
import { PlatformExportEditor } from '@/editors/project/PlatformExportEditor';
import { TagsEditor } from '@/editors/project/TagsEditor';
import { ComponentsTabEditor } from '@/editors/utility/ComponentsTabEditor';
import { SettingsTabEditor } from '@/editors/utility/SettingsTabEditor';
import { VariablesEditor } from '@/editors/variables/VariablesEditor';
import { createEditorRegistry, type WorkbenchEditorRegistration } from './editor-registry';

export const defaultEditorRegistrations: WorkbenchEditorRegistration[] = [
  {
    type: 'engine-preview',
    label: 'Engine Preview',
    icon: MonitorPlay,
    component: EnginePreviewEditor,
  },
  {
    type: 'full-game-preview',
    label: 'Play',
    icon: MonitorPlay,
    component: FullGamePreviewEditor,
    mountPolicy: 'keep-mounted-while-open',
    previewHostPolicy: 'dedicated-while-open',
    previewPersistence: 'stateful',
  },
  {
    type: 'asset-library',
    label: 'Assets',
    icon: Image,
    component: AssetLibraryEditor,
  },
  {
    type: 'asset-detail',
    label: 'Asset Detail',
    icon: Image,
    component: AssetEditor,
  },
  {
    type: 'image-generation',
    label: 'Image Generation',
    icon: Images,
    component: ImageGenerationEditor,
  },
  {
    type: 'comfyui-workflows',
    label: 'ComfyUI Workflows',
    icon: Workflow,
    component: ComfyUiWorkflowsEditor,
  },
  {
    type: 'material-library',
    label: 'Materials',
    icon: Palette,
    component: MaterialsLibraryEditor,
  },
  {
    type: 'material-detail',
    label: 'Material Detail',
    icon: Palette,
    component: MaterialEditor,
  },
  {
    type: 'layout-detail',
    label: 'Layout Detail',
    icon: Layers,
    component: LayoutEditor,
    previewHostPolicy: 'dedicated-while-open',
    previewPersistence: 'derived',
  },
  {
    type: 'archetype-detail',
    label: 'Archetype Detail',
    icon: Puzzle,
    component: ArchetypeEditor,
  },
  {
    type: 'character-detail',
    label: 'Character Detail',
    icon: User,
    component: CharacterEditor,
    previewHostPolicy: 'dedicated-while-open',
    previewPersistence: 'derived',
  },
  {
    type: 'room-detail',
    label: 'Room Detail',
    icon: DoorOpen,
    component: RoomEditor,
    previewHostPolicy: 'dedicated-while-open',
    previewPersistence: 'derived',
  },
  {
    type: 'stage-detail',
    label: 'Stage',
    icon: Layers,
    component: StageEditor,
    mountPolicy: 'keep-mounted-while-open',
    previewHostPolicy: 'dedicated-while-open',
    previewPersistence: 'derived',
  },
  {
    type: 'composition-detail',
    label: 'Composition',
    icon: Layers,
    component: CompositionEditor,
    mountPolicy: 'keep-mounted-while-open',
    previewHostPolicy: 'dedicated-while-open',
    previewPersistence: 'derived',
  },
  {
    type: 'motion-track-detail',
    label: 'Motion Track',
    icon: Clapperboard,
    component: MotionTrackPresetEditor,
  },
  {
    type: 'interactable-detail',
    label: 'Interactable Detail',
    icon: Puzzle,
    component: InteractableEditor,
  },
  {
    type: 'dialogue-detail',
    label: 'Dialogue Detail',
    icon: MessageSquareText,
    component: DialogueEditor,
    previewHostPolicy: 'dedicated-while-open',
    previewPersistence: 'derived',
  },
  {
    type: 'scene-detail',
    label: 'Scene Detail',
    icon: Clapperboard,
    component: SceneEditor,
    previewHostPolicy: 'dedicated-while-open',
    previewPersistence: 'derived',
  },
  {
    type: 'test-suite',
    label: 'Tests',
    icon: ListChecks,
    component: TestSuiteEditor,
  },
  {
    type: 'test-detail',
    label: 'Test Detail',
    icon: ListChecks,
    component: TestsEditor,
  },
  {
    type: 'animation-detail',
    label: 'Animation Detail',
    icon: Clapperboard,
    component: AnimationEditor,
  },
  {
    type: 'placeholder-entity',
    label: 'Placeholder Entity',
    icon: Puzzle,
    component: PlaceholderEntityEditor,
  },
  {
    type: 'verb-detail',
    label: 'Verb Detail',
    icon: Puzzle,
    component: VerbEditor,
  },
  {
    type: 'interaction-detail',
    label: 'Interaction Detail',
    icon: Puzzle,
    component: InteractionEditor,
  },
  {
    type: 'map-detail',
    label: 'Map Detail',
    icon: Puzzle,
    component: MapEditor,
  },
  {
    type: 'source-file',
    label: 'Source File',
    icon: FileCode,
    component: SourceFileEditor,
    mountPolicy: 'keep-mounted-while-open',
  },
  {
    type: 'candidate-repair',
    label: 'Project Candidate Repair',
    icon: FileCode,
    component: CandidateRepairEditor,
  },
  {
    type: 'engine-shader-source',
    label: 'Built-in Shader Source',
    icon: FileCode,
    component: EngineShaderSourceEditor,
  },
  {
    type: 'script-module-detail',
    label: 'Script Module Detail',
    icon: FileCode,
    component: ScriptModuleEditor,
  },
  {
    type: 'variables',
    label: 'Variables',
    icon: SlidersHorizontal,
    component: VariablesEditor,
  },
  {
    type: 'traits',
    label: 'Traits',
    icon: Puzzle,
    component: TraitsEditor,
  },
  {
    type: 'typography',
    label: 'Typography',
    icon: Type,
    component: TypographyEditor,
    mountPolicy: 'keep-mounted-while-open',
    previewHostPolicy: 'dedicated-while-open',
    previewPersistence: 'derived',
  },
  {
    type: 'components',
    label: 'Components',
    icon: Puzzle,
    component: ComponentsTabEditor,
  },
  {
    type: 'settings',
    label: 'Settings',
    icon: Settings,
    component: SettingsTabEditor,
    mountPolicy: 'keep-mounted-while-open',
  },
  {
    type: 'project-settings',
    label: 'Project Settings',
    icon: Settings,
    component: ProjectSettingsEditor,
  },
  {
    type: 'localization',
    label: 'Localization',
    icon: Languages,
    component: LocalizationEditor,
  },
  {
    type: 'platform-export',
    label: 'Export',
    icon: MonitorPlay,
    component: PlatformExportEditor,
  },
  {
    type: 'project-chapters',
    label: 'Chapters',
    icon: BookOpen,
    component: ChaptersEditor,
  },
  {
    type: 'project-tags',
    label: 'Tags',
    icon: Tags,
    component: TagsEditor,
  },
];

export const defaultEditorRegistry = createEditorRegistry(defaultEditorRegistrations);
