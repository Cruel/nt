import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { expect, it } from 'vite-plus/test';
import {
  loadNovelTeaUserPreferences,
  saveNovelTeaUserPreferences,
  novelTeaUserConfigPath,
} from '../../main/services/user-config-service';
import { defaultWorldViewportStyle } from '../../shared/preview-protocol';

it('round-trips normalized viewport preferences in the canonical user config', async () => {
  const previous = process.env.NOVELTEA_USER_CONFIG_ROOT;
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-viewport-preferences-'));
  process.env.NOVELTEA_USER_CONFIG_ROOT = root;
  try {
    expect(await loadNovelTeaUserPreferences()).not.toHaveProperty('worldViewportStyle');
    const style = {
      ...defaultWorldViewportStyle(),
      gizmoSize: 200,
      gizmoThickness: 0.25,
      outlineWidth: 10,
      editableColor: '#123456',
    };
    expect(
      await saveNovelTeaUserPreferences({
        theme: 'dark',
        worldViewportStyle: {
          ...style,
          gizmoSize: 500,
          showHitRegions: true,
        },
      }),
    ).toEqual({ theme: 'dark', worldViewportStyle: style, canvasViewportStyle: style });
    const disk = JSON.parse(fs.readFileSync(novelTeaUserConfigPath(), 'utf8'));
    expect(disk.preferences).toEqual({
      theme: 'dark',
      worldViewportStyle: style,
      canvasViewportStyle: style,
    });
    expect(await loadNovelTeaUserPreferences()).toEqual(disk.preferences);
    const canvasStyle = { ...style, gizmoSize: 60, gizmoThickness: 2.5 };
    await saveNovelTeaUserPreferences({ ...disk.preferences, canvasViewportStyle: canvasStyle });
    expect(await loadNovelTeaUserPreferences()).toEqual({
      ...disk.preferences,
      canvasViewportStyle: canvasStyle,
    });
    disk.preferences.canvasViewportStyle = canvasStyle;
    disk.preferences.worldViewportStyle = {
      gizmoSize: 'invalid',
      pickTolerance: -1,
      readOnlyColor: '#bad',
    };
    fs.writeFileSync(novelTeaUserConfigPath(), JSON.stringify(disk));
    expect(await loadNovelTeaUserPreferences()).toEqual({
      theme: 'dark',
      worldViewportStyle: { ...defaultWorldViewportStyle(), pickTolerance: 0 },
      canvasViewportStyle: canvasStyle,
    });
  } finally {
    if (previous === undefined) delete process.env.NOVELTEA_USER_CONFIG_ROOT;
    else process.env.NOVELTEA_USER_CONFIG_ROOT = previous;
    fs.rmSync(root, { recursive: true, force: true });
  }
});
