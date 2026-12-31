import { describe, expect, it } from 'vite-plus/test';
import {
  authoringTypographySchema,
  speechBlipOverrideSchema,
} from '../../shared/project-schema/authoring-typography';

const font = (id: string) => ({ $ref: { collection: 'assets', id } });

describe('Typography authoring schema', () => {
  it('admits a minimal document and defaults synthetic face styling', () => {
    expect(authoringTypographySchema.parse({})).toEqual({
      fallbackFontStack: [],
      fontFamilies: {},
      styles: {},
    });
    const typography = authoringTypographySchema.parse({
      defaultFontFamily: 'body',
      fallbackFontStack: ['sys'],
      fontFamilies: { body: { regular: font('regular'), boldItalic: font('bold-italic') } },
      styles: {
        dialogue: {
          fontFamily: 'body',
          size: 24,
          localeOverrides: { 'fr-CA': { sizeScale: 1.2 } },
        },
      },
    });
    expect(typography.fontFamilies.body?.syntheticStyles).toBe(true);
    expect(typography.styles.dialogue?.localeOverrides?.['fr-CA']?.sizeScale).toBe(1.2);
  });

  it('rejects raw font stacks, missing regular faces and invalid SDF bounds', () => {
    for (const input of [
      { fallbackFontStack: [font('regular')] },
      { fontFamilies: { body: { bold: font('bold') } } },
      { styles: { body: { outline: { color: '#fff', size: 7 } } } },
      { styles: { body: { glow: { color: '#fff', radius: -1, intensity: 1 } } } },
      { styles: { body: { localeOverrides: { fr: { sizeScale: 0 } } } } },
      { styles: { body: { openTypeFeatures: { kern: -1 } } } },
      { text: { defaultFont: font('regular') } },
    ]) {
      expect(authoringTypographySchema.safeParse(input).success).toBe(false);
    }
  });

  it('validates speech blip defaults, character disablement, and bounds', () => {
    const parsed = authoringTypographySchema.parse({
      styles: {
        dialogue: {
          speechBlip: { asset: font('blip-sfx') },
        },
      },
    });
    expect(parsed.styles.dialogue?.speechBlip).toEqual({
      asset: font('blip-sfx'),
      gain: 1,
      cadenceGraphemes: 1,
      minIntervalMs: 45,
      pitchJitter: 0.05,
      skipWhitespace: true,
      skipPunctuation: true,
    });
    expect(speechBlipOverrideSchema.safeParse({ enabled: false }).success).toBe(true);
    expect(speechBlipOverrideSchema.safeParse({ enabled: true }).success).toBe(false);
    expect(
      authoringTypographySchema.safeParse({
        styles: { dialogue: { speechBlip: { asset: font('blip-sfx'), gain: 1.5 } } },
      }).success,
    ).toBe(false);
    expect(
      authoringTypographySchema.safeParse({
        styles: { dialogue: { speechBlip: { asset: font('blip-sfx'), pitchJitter: 0.8 } } },
      }).success,
    ).toBe(false);
  });
});
