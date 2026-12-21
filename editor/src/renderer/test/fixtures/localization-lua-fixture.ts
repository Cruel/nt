import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { defaultLayoutData } from '../../../shared/project-schema/authoring-layouts';

export function luaFixture(project: AuthoringProject) {
  return (project.layouts.bootstrap ??= {
    id: 'bootstrap',
    label: 'Lua test layout',
    data: defaultLayoutData('Lua test layout'),
  }).data.lua;
}
