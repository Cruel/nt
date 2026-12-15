import { describe, expect, it } from 'vite-plus/test';
import { derivedPlatformCapabilities } from '../../shared/project-schema/platform-deployment';

describe('platform capability display', () => {
  it('shows the fixed engine policy without granting network or notifications', () => {
    expect(derivedPlatformCapabilities('web')).toEqual(['external-url']);
    expect(derivedPlatformCapabilities('windows')).toEqual(['external-url']);
    expect(derivedPlatformCapabilities('android')).toEqual(['external-url', 'vibration']);
  });
});
