import type { ExportCapability, ExportPlatform } from './platform-export-contracts';

// Display-only preview of the fixed engine capability policy. Native export
// derives and verifies the actual deployment metadata.
export function derivedPlatformCapabilities(target: ExportPlatform): ExportCapability[] {
  const capabilities: ExportCapability[] = ['external-url'];
  if (target === 'android') capabilities.push('vibration');
  return capabilities;
}
