import { describe, expect, it } from 'vite-plus/test';
import { compileNativeFixture, nativeIt } from './native-compiler-fixture';
import { parseAuthoringProject } from '../../shared/project-schema/authoring-project';
import { createPlatformExportAcceptanceFixture } from '../../shared/project-schema/platform-export-acceptance-fixture';

describe('platform export acceptance fixture', () => {
  it('is one parseable cross-platform input with every required feature class', async () => {
    const project = parseAuthoringProject(createPlatformExportAcceptanceFixture());
    expect(Object.values(project.assets).map((record) => record.data.kind)).toEqual(
      expect.arrayContaining(['image', 'font', 'audio']),
    );
    expect(Object.values(project.assets).map((record) => record.data.kind)).not.toEqual(
      expect.arrayContaining(['script', 'shader-source']),
    );
    expect(Object.keys(project.layouts)).toHaveLength(1);
    expect(Object.keys(project.materials)).toHaveLength(1);
    expect(project.rooms.foyer?.data.exits).toHaveLength(1);
  });
  nativeIt('publishes the complete compiled resource and execution contract', async () => {
    const project = createPlatformExportAcceptanceFixture();
    const result = compileNativeFixture(project);
    expect(result).toHaveProperty('resources.layouts');
    expect(result).toHaveProperty('definitions.scenes');
    expect(result).toHaveProperty('definitions.rooms');
  });
});
