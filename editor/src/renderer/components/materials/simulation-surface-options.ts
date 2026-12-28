import { createContext } from 'react';

export type SurfaceReference = { node: string; export?: string };

export function surfaceReferenceKey(reference: SurfaceReference) {
  return JSON.stringify([reference.node, reference.export ?? null]);
}

export type SimulationSurfaceTarget = {
  reference: SurfaceReference;
  label: string;
  attachmentCount: number;
};

export const SimulationSurfaceOptions = createContext<readonly SimulationSurfaceTarget[]>([]);
