import { readFileSync } from 'node:fs';
import path from 'node:path';

const recipes = [
  {
    id: 'stage-activity-puzzle',
    title: 'Run a modal Stage Activity',
    files: [
      'records/variables/score.yaml',
      'records/stages/activity.yaml',
      'records/scripts/activity.yaml',
      'scripts/activity.lua',
      'records/layouts/puzzle-hud/layout.yaml',
      'records/layouts/puzzle-hud/layout.rml',
      'records/scenes/start.yaml',
      'records/tests/example.yaml',
    ],
  },
  {
    id: 'custom-dialogue-layout',
    title: 'Replace the Dialogue System Layout',
    files: [
      'project.yaml',
      'records/dialogues/intro.yaml',
      'records/layouts/reader/layout.yaml',
      'records/layouts/reader/layout.rml',
      'records/layouts/reader/layout.rcss',
    ],
  },
  {
    id: 'model-articulation',
    title: 'Play a clip, set a morph weight and direct gaze',
    files: [
      'records/assets/animated.yaml',
      'records/assets/bone-gaze.yaml',
      'records/stages/studio.yaml',
      'records/scripts/animation-control.yaml',
      'scripts/animation-control.lua',
    ],
  },
  {
    id: 'audio-voice-speech',
    title: 'Attribute speech and filter looping music',
    files: [
      'records/characters/hero.yaml',
      'records/assets/voice.yaml',
      'records/scenes/start.yaml',
    ],
  },
  {
    id: 'composition-inputs',
    title: 'Set and ease Composition Inputs from Lua',
    files: [
      'records/compositions/lantern.yaml',
      'records/stages/porch.yaml',
      'scripts/bootstrap.lua',
      'records/scripts/porch-light.yaml',
      'scripts/porch-light.lua',
      'records/scenes/storm.yaml',
    ],
  },
] as const;

export function loadDocExamples(root: string) {
  return recipes.map(({ id, title, files }) => ({
    id,
    title,
    excerpts: files.map((file) => {
      const source = readFileSync(path.join(root, id, file), 'utf8').replaceAll('\r\n', '\n');
      const text =
        file === 'project.yaml'
          ? source.match(/^# excerpt: dialogue layout\n([\s\S]+?)^# end excerpt$/m)?.[1]
          : source;
      if (!text) throw new Error(`Missing documentation excerpt in ${id}/${file}`);
      const extension = path.extname(file).slice(1);
      const language = extension === 'rml' ? 'html' : extension === 'rcss' ? 'css' : extension;
      return { file, language, text };
    }),
  }));
}
