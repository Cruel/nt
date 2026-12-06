import type { TFunction } from 'i18next';
import {
  ROOM_VIEWPORT_TARGET_KINDS,
  type RoomViewportTarget,
  type RoomViewportTargetKind,
} from '../../../shared/preview-protocol';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type {
  RoomCameraView,
  RoomData,
  RoomPresentationSpace,
} from '../../../shared/project-schema/authoring-rooms';

export { ROOM_VIEWPORT_TARGET_KINDS };
export type RoomEditSelectionKind = RoomViewportTargetKind;
export type RoomEditSelection = RoomViewportTarget;

export interface RoomSize {
  width: number;
  height: number;
}

export interface RoomRect extends RoomSize {
  x: number;
  y: number;
}

export function roomEditSelectionKey(selection: RoomEditSelection) {
  return `${selection.kind}:${selection.id}`;
}

export function roomEditSelectionsEqual(
  left: RoomEditSelection | null | undefined,
  right: RoomEditSelection | null | undefined,
) {
  return Boolean(left && right && left.kind === right.kind && left.id === right.id);
}

export function describeRoomEditSelection(
  project: AuthoringProject,
  room: RoomData,
  selection: RoomEditSelection,
  t: TFunction<'workspace'>,
) {
  switch (selection.kind) {
    case 'placement': {
      const occupantCount =
        room.interactables.filter((item) => item.placementId === selection.id).length +
        room.props.filter((item) => item.placementId === selection.id).length +
        room.cast.filter((item) => item.placementId === selection.id).length;
      return occupantCount > 0
        ? t('roomEditor.compositionPane.selection.placementOccupied', {
            id: selection.id,
            count: occupantCount,
          })
        : t('roomEditor.compositionPane.selection.placement', { id: selection.id });
    }
    case 'placement-layout': {
      const placement = room.placements.find((item) => item.id === selection.id);
      const layoutId = placement?.presentation.layout?.$ref.id;
      return t('roomEditor.compositionPane.selection.layout', {
        label: layoutId ? (project.layouts[layoutId]?.label ?? layoutId) : selection.id,
      });
    }
    case 'anchor':
      return t('roomEditor.compositionPane.selection.anchor', { id: selection.id });
    case 'interactable': {
      const occurrence = room.interactables.find((item) => item.id === selection.id);
      const instanceId = occurrence?.interactable.$ref.id;
      const instance = instanceId ? project.interactableInstances[instanceId] : null;
      const definitionId = instance?.definition.$ref.id;
      const label =
        instance?.editorLabel ??
        (definitionId ? project.interactables[definitionId]?.label : null) ??
        instanceId ??
        selection.id;
      return t('roomEditor.compositionPane.selection.interactable', {
        label,
        id: selection.id,
      });
    }
    case 'cast': {
      const occurrence = room.cast.find((item) => item.id === selection.id);
      const characterId = occurrence?.character.$ref.id;
      return t('roomEditor.compositionPane.selection.cast', {
        label: characterId ? (project.characters[characterId]?.label ?? characterId) : selection.id,
        id: selection.id,
      });
    }
    case 'prop':
      return t('roomEditor.compositionPane.selection.prop', { id: selection.id });
    case 'environment':
      return t('roomEditor.compositionPane.selection.environment', { id: selection.id });
    case 'overlay': {
      const overlay = room.overlays.find((item) => item.id === selection.id);
      const layoutId = overlay?.layout.$ref.id;
      return t('roomEditor.compositionPane.selection.overlay', {
        label: layoutId ? (project.layouts[layoutId]?.label ?? layoutId) : selection.id,
        id: selection.id,
      });
    }
    case 'hotspot': {
      const hotspot = room.hotspots.find((item) => item.id === selection.id);
      return t('roomEditor.compositionPane.selection.hotspot', {
        label: hotspot?.label ?? selection.id,
        id: selection.id,
      });
    }
  }
}

export function roomEditSelectionExists(room: RoomData, selection: RoomEditSelection) {
  switch (selection.kind) {
    case 'placement':
      return room.placements.some((item) => item.id === selection.id);
    case 'placement-layout':
      return room.placements.some(
        (item) => item.id === selection.id && item.presentation.layout !== null,
      );
    case 'anchor':
      return room.anchors.some((item) => item.id === selection.id);
    case 'interactable':
      return room.interactables.some((item) => item.id === selection.id);
    case 'prop':
      return room.props.some((item) => item.id === selection.id);
    case 'cast':
      return room.cast.some((item) => item.id === selection.id);
    case 'environment':
      return room.environments.some((item) => item.id === selection.id);
    case 'overlay':
      return room.overlays.some((item) => item.id === selection.id);
    case 'hotspot':
      return room.hotspots.some((item) => item.id === selection.id);
  }
}

function fitBackground(
  viewport: RoomSize,
  texture: RoomSize | null,
  fit: RoomData['background']['fit'],
): { rect: RoomRect; uv: RoomRect } {
  const rect: RoomRect = { x: 0, y: 0, ...viewport };
  const uv: RoomRect = { x: 0, y: 0, width: 1, height: 1 };
  if (!texture || texture.width <= 0 || texture.height <= 0 || fit === 'stretch')
    return { rect, uv };

  const textureAspect = texture.width / texture.height;
  const viewportAspect = viewport.width / viewport.height;
  if (fit === 'cover') {
    if (textureAspect > viewportAspect) {
      uv.width = viewportAspect / textureAspect;
      uv.x = (1 - uv.width) * 0.5;
    } else if (textureAspect < viewportAspect) {
      uv.height = textureAspect / viewportAspect;
      uv.y = (1 - uv.height) * 0.5;
    }
    return { rect, uv };
  }

  if (fit === 'contain') {
    const scale = Math.min(viewport.width / texture.width, viewport.height / texture.height);
    rect.width = texture.width * scale;
    rect.height = texture.height * scale;
  } else {
    rect.width = texture.width;
    rect.height = texture.height;
  }
  rect.x = (viewport.width - rect.width) * 0.5;
  rect.y = (viewport.height - rect.height) * 0.5;
  return { rect, uv };
}

function clampCamera(
  presentationSpace: RoomPresentationSpace,
  camera: RoomCameraView,
): RoomCameraView {
  if (presentationSpace.edgePolicy !== 'contain') return camera;
  const bounds = presentationSpace.bounds ?? {
    x: 0,
    y: 0,
    width: presentationSpace.size.width,
    height: presentationSpace.size.height,
  };
  const radians = (camera.rotationDegrees * Math.PI) / 180;
  const cosine = Math.abs(Math.cos(radians));
  const sine = Math.abs(Math.sin(radians));
  const halfWidth =
    (cosine * presentationSpace.size.width + sine * presentationSpace.size.height) /
    (2 * camera.zoom);
  const halfHeight =
    (sine * presentationSpace.size.width + cosine * presentationSpace.size.height) /
    (2 * camera.zoom);
  const clampAxis = (center: number, start: number, extent: number, halfExtent: number) => {
    if (halfExtent * 2 >= extent) return start + extent * 0.5;
    return Math.min(start + extent - halfExtent, Math.max(start + halfExtent, center));
  };
  return {
    ...camera,
    center: {
      x: clampAxis(camera.center.x, bounds.x, bounds.width, halfWidth),
      y: clampAxis(camera.center.y, bounds.y, bounds.height, halfHeight),
    },
  };
}

/** Resolve the fitted Room background rect/UV for Hotspot Focus zoom transitions. */
export function resolveRoomBackgroundFit(
  room: RoomData,
  viewport: RoomSize,
  backgroundImageSize: RoomSize | null,
): { rect: RoomRect; uv: RoomRect; rotationDegrees: number } {
  const fitted = fitBackground(viewport, backgroundImageSize, room.background.fit);
  const camera = clampCamera(room.presentationSpace, room.presentationSpace.defaultView);
  const centerX = (camera.center.x / room.presentationSpace.size.width) * viewport.width;
  const centerY = (camera.center.y / room.presentationSpace.size.height) * viewport.height;
  return {
    rect: {
      x: (fitted.rect.x - centerX) * camera.zoom + viewport.width * 0.5,
      y: (fitted.rect.y - centerY) * camera.zoom + viewport.height * 0.5,
      width: fitted.rect.width * camera.zoom,
      height: fitted.rect.height * camera.zoom,
    },
    uv: fitted.uv,
    rotationDegrees: -camera.rotationDegrees,
  };
}
