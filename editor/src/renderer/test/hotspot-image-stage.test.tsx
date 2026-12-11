import { fireEvent, render, screen, waitFor } from '@testing-library/react';
import { describe, expect, it, vi } from 'vite-plus/test';
import { HotspotImageStage } from '@/components/image-stage/HotspotImageStage';
import {
  clampImageStageCamera,
  imageRectToStage,
  imagePixelToUv,
  imageStageRect,
  imageUvToStage,
  imageUvToPixel,
  moveNormalizedRectByImagePixels,
  normalizedRectFromPoints,
  referenceRectToStage,
  resizeNormalizedRect,
  resizeNormalizedRectToImagePixels,
  roomBackgroundImageRect,
  roomBackgroundTransform,
  snapNormalizedRectToImagePixels,
  stageToImageUv,
} from '@/components/image-stage/image-stage-transforms';
import {
  defaultHotspotViewState,
  parseHotspotViewTabState,
  restoreHotspotViewState,
} from '@/components/image-stage/hotspot-view-state';

describe('hotspot image-stage transforms', () => {
  it('keeps image UV coordinates stable across viewport, zoom, pan, and DPR-independent CSS sizing', () => {
    const uv = { x: 0.25, y: 0.75 };
    for (const viewport of [
      { width: 800, height: 600 },
      { width: 1600, height: 900 },
    ]) {
      for (const camera of [
        { zoom: 1, pan: { x: 0, y: 0 } },
        { zoom: 2.5, pan: { x: 117, y: -43 } },
      ]) {
        const imageRect = imageStageRect(viewport, { width: 1920, height: 1080 }, camera);
        const stage = imageUvToStage(uv, imageRect);
        expect(stageToImageUv(stage, imageRect)).toEqual(uv);
      }
    }
  });

  it('projects normalized rectangles and Room reference bounds without mixing coordinate domains', () => {
    const bounds = { x: 0.1, y: 0.2, width: 0.3, height: 0.4 };
    expect(imageRectToStage(bounds, { x: 100, y: 50, width: 1000, height: 500 })).toEqual({
      x: 200,
      y: 150,
      width: 300,
      height: 200,
    });
    expect(referenceRectToStage(bounds, { width: 1920, height: 1080 })).toEqual({
      x: 192,
      y: 216,
      width: 576,
      height: 432,
    });
  });

  it('matches cover, contain, stretch, and center Room background geometry', () => {
    const viewport = { width: 1920, height: 1080 };
    const portrait = { width: 1000, height: 2000 };
    expect(roomBackgroundImageRect(viewport, portrait, 'cover')).toEqual({
      x: 0,
      y: -1380,
      width: 1920,
      height: 3840,
    });
    expect(roomBackgroundImageRect(viewport, portrait, 'contain')).toEqual({
      x: 690,
      y: 0,
      width: 540,
      height: 1080,
    });
    expect(roomBackgroundImageRect(viewport, portrait, 'stretch')).toEqual({
      x: 0,
      y: 0,
      width: 1920,
      height: 1080,
    });
    expect(roomBackgroundImageRect(viewport, portrait, 'center')).toEqual({
      x: 460,
      y: -460,
      width: 1000,
      height: 2000,
    });
    expect(roomBackgroundImageRect(viewport, { width: 640, height: 360 }, 'center')).toEqual({
      x: 640,
      y: 360,
      width: 640,
      height: 360,
    });
    expect(roomBackgroundTransform(viewport, portrait, 'cover').visibleImageUv).toEqual({
      x: 0,
      y: 0.359375,
      width: 1,
      height: 0.28125,
    });
  });

  it('round-trips source pixels and clamps pointer rectangles to image UV bounds', () => {
    const image = { width: 1920, height: 1080 };
    const pixels = { x: 480, y: 810 };
    expect(imageUvToPixel(imagePixelToUv(pixels, image), image)).toEqual(pixels);
    expect(normalizedRectFromPoints({ x: -0.5, y: 0.25 }, { x: 1.5, y: 2 })).toEqual({
      x: 0,
      y: 0.25,
      width: 1,
      height: 0.75,
    });
  });

  it('clamps resize handles inside image space and preserves the opposite edge', () => {
    expect(
      resizeNormalizedRect(
        { x: 0.25, y: 0.25, width: 0.5, height: 0.5 },
        'nw',
        { x: -1, y: 0.2 },
        { x: 0.05, y: 0.05 },
      ),
    ).toEqual({ x: 0, y: 0.45, width: 0.75, height: 0.3 });
  });

  it('snaps rectangle edges, movement, and resized edges to source-image pixels', () => {
    const image = { width: 10, height: 8 };
    expect(
      snapNormalizedRectToImagePixels({ x: 0.14, y: 0.19, width: 0.49, height: 0.43 }, image),
    ).toEqual({ x: 0.1, y: 0.25, width: 0.5, height: 0.375 });

    const moved = moveNormalizedRectByImagePixels(
      { x: 0.1, y: 0.25, width: 0.5, height: 0.375 },
      { x: 0.16, y: -0.14 },
      image,
    );
    expect(moved.x).toBeCloseTo(0.3);
    expect(moved.y).toBeCloseTo(0.125);
    expect(moved.width).toBeCloseTo(0.5);
    expect(moved.height).toBeCloseTo(0.375);

    const resized = resizeNormalizedRectToImagePixels(
      { x: 0.1, y: 0.25, width: 0.5, height: 0.375 },
      'se',
      { x: 0.14, y: 0.18 },
      { x: 0.01, y: 0.01 },
      image,
    );
    expect(resized).toEqual({ x: 0.1, y: 0.25, width: 0.6, height: 0.5 });
  });

  it('clamps restored cameras while keeping at least 32 CSS pixels visible on each axis', () => {
    expect(
      clampImageStageCamera(
        { width: 400, height: 300 },
        { width: 100, height: 100 },
        { zoom: 1, pan: { x: 1000, y: -1000 } },
      ),
    ).toEqual({ zoom: 1, pan: { x: 318, y: -268 } });
  });
});

describe('hotspot view-state contract', () => {
  it('accepts only noveltea.editor.hotspot-view version 1 state', () => {
    const value = {
      ...defaultHotspotViewState(),
      tool: 'draw-rect' as const,
      panX: 12,
      panY: -8,
      zoom: 2,
      selectedHotspotId: 'door',
    };
    expect(parseHotspotViewTabState(value)).toEqual(value);
    expect(parseHotspotViewTabState({ ...value, schemaVersion: 2 })).toBeUndefined();
    expect(parseHotspotViewTabState({ ...value, schema: 'legacy.hotspot-view' })).toBeUndefined();
    expect(
      restoreHotspotViewState(
        { ...value, zoom: 99, panX: 10000, panY: -10000, selectedHotspotId: 'missing' },
        ['door'],
        {
          viewport: { width: 400, height: 300 },
          image: { width: 100, height: 100 },
        },
      ),
    ).toMatchObject({ zoom: 16, panX: 2568, panY: -2518, selectedHotspotId: null });
  });
});

describe('HotspotImageStage', () => {
  it('reveals image geometry atomically after the source image loads', () => {
    render(
      <HotspotImageStage
        imageUrl="noveltea-asset://source/session/image"
        imageSize={{ width: 100, height: 100 }}
        hotspots={[
          { id: 'door', label: 'Door', bounds: { x: 0.1, y: 0.2, width: 0.3, height: 0.4 } },
        ]}
        selectedHotspotId="door"
        tool="select"
        camera={{ zoom: 1, pan: { x: 0, y: 0 } }}
        onSelectionChange={vi.fn()}
        onCameraChange={vi.fn()}
        onCreate={vi.fn()}
        onCommitBounds={vi.fn()}
        onDelete={vi.fn()}
        deferSpatialLayersUntilImageReady
      />,
    );

    const imageLayer = document.querySelector<HTMLElement>('[data-image-layer]')!;
    const geometryLayer = document.querySelector<SVGElement>('[data-geometry-layer]')!;
    const handlesLayer = document.querySelector<SVGElement>('[data-handles-feedback-layer]')!;
    expect(imageLayer).toHaveStyle({ visibility: 'hidden' });
    expect(geometryLayer).toHaveStyle({ visibility: 'hidden' });
    expect(handlesLayer).toHaveStyle({ visibility: 'hidden' });

    fireEvent.load(imageLayer.querySelector('img')!);

    expect(imageLayer).toHaveStyle({ visibility: 'visible' });
    expect(geometryLayer).toHaveStyle({ visibility: 'visible' });
    expect(handlesLayer).toHaveStyle({ visibility: 'visible' });
  });

  it('reports updated image geometry when the camera pan changes', async () => {
    Object.defineProperties(HTMLElement.prototype, {
      clientWidth: { configurable: true, get: () => 400 },
      clientHeight: { configurable: true, get: () => 300 },
    });
    const onImageRectChange = vi.fn();
    const commonProps = {
      imageSize: { width: 100, height: 100 },
      hotspots: [],
      selectedHotspotId: null,
      tool: 'pan' as const,
      zoomBasis: 'native' as const,
      onSelectionChange: vi.fn(),
      onCameraChange: vi.fn(),
      onCreate: vi.fn(),
      onCommitBounds: vi.fn(),
      onDelete: vi.fn(),
      onImageRectChange,
    };
    const view = render(
      <HotspotImageStage {...commonProps} camera={{ zoom: 1, pan: { x: 0, y: 0 } }} />,
    );
    await waitFor(() =>
      expect(onImageRectChange).toHaveBeenLastCalledWith({
        x: 150,
        y: 100,
        width: 100,
        height: 100,
      }),
    );

    view.rerender(
      <HotspotImageStage {...commonProps} camera={{ zoom: 1, pan: { x: -120, y: 0 } }} />,
    );
    await waitFor(() =>
      expect(onImageRectChange).toHaveBeenLastCalledWith({
        x: 30,
        y: 100,
        width: 100,
        height: 100,
      }),
    );
  });

  it('supports list selection, alpha visualization, and keyboard deletion without owner wrappers', () => {
    const onSelectionChange = vi.fn();
    const onDelete = vi.fn();
    const putImageData = vi.fn();
    const getContext = vi
      .spyOn(HTMLCanvasElement.prototype, 'getContext')
      .mockImplementation(() => ({ putImageData }) as unknown as CanvasRenderingContext2D);
    try {
      const alphaCoverage = {
        width: 2,
        height: 1,
        data: new Uint8ClampedArray([255, 255, 255, 255, 255, 255, 255, 0]),
      } as ImageData;
      render(
        <HotspotImageStage
          imageSize={{ width: 100, height: 100 }}
          hotspots={[
            { id: 'door', label: 'Door', bounds: { x: 0.1, y: 0.2, width: 0.3, height: 0.4 } },
          ]}
          selectedHotspotId="door"
          tool="select"
          camera={{ zoom: 1, pan: { x: 0, y: 0 } }}
          alphaVisualization
          alphaCoverage={alphaCoverage}
          onSelectionChange={onSelectionChange}
          onCameraChange={vi.fn()}
          onCreate={vi.fn()}
          onCommitBounds={vi.fn()}
          onDelete={onDelete}
        />,
      );
      expect(document.querySelector('[data-alpha-visualization]')).not.toBeNull();
      expect(putImageData).toHaveBeenCalledWith(alphaCoverage, 0, 0);
      expect(document.querySelector('[data-geometry-layer]')).not.toBeNull();
      expect(document.querySelector('[data-handles-feedback-layer]')).not.toBeNull();
      fireEvent.click(screen.getAllByRole('button', { name: 'Door' })[1]!);
      expect(onSelectionChange).toHaveBeenCalledWith('door');
      const stage = document.querySelector<HTMLElement>(
        '[data-hotspot-image-stage] > div[tabindex]',
      )!;
      fireEvent.keyDown(stage, { key: 'Delete' });
      expect(onDelete).toHaveBeenCalledWith('door');
    } finally {
      getContext.mockRestore();
    }
  });

  it('keeps geometry-less visual-alpha entries selectable in the item list without inventing rectangles', () => {
    const onSelectionChange = vi.fn();
    render(
      <HotspotImageStage
        imageSize={{ width: 100, height: 100 }}
        hotspots={[{ id: 'alpha', label: 'Opaque pixels', inputOrder: 3 }]}
        selectedHotspotId="alpha"
        tool="select"
        camera={{ zoom: 1, pan: { x: 0, y: 0 } }}
        alphaVisualization
        onSelectionChange={onSelectionChange}
        onCameraChange={vi.fn()}
        onCreate={vi.fn()}
        onCommitBounds={vi.fn()}
        onDelete={vi.fn()}
        keyboardDeleteEnabled={false}
      />,
    );

    expect(document.querySelector('[data-hotspot-id="alpha"]')).toBeNull();
    fireEvent.click(screen.getByRole('button', { name: /Opaque pixels/ }));
    expect(onSelectionChange).toHaveBeenCalledWith('alpha');
    expect(screen.getByText('Order 3')).toBeInTheDocument();
  });

  it('renders the Room runtime-visible image guide without changing editable UV geometry', () => {
    Object.defineProperties(HTMLElement.prototype, {
      clientWidth: { configurable: true, get: () => 400 },
      clientHeight: { configurable: true, get: () => 300 },
    });
    render(
      <HotspotImageStage
        imageSize={{ width: 1000, height: 2000 }}
        hotspots={[
          { id: 'door', label: 'Door', bounds: { x: 0.1, y: 0.2, width: 0.3, height: 0.4 } },
        ]}
        visibleImageGuide={{ x: 0, y: 0.359375, width: 1, height: 0.28125 }}
        selectedHotspotId="door"
        tool="select"
        camera={{ zoom: 1, pan: { x: 0, y: 0 } }}
        onSelectionChange={vi.fn()}
        onCameraChange={vi.fn()}
        onCreate={vi.fn()}
        onCommitBounds={vi.fn()}
        onDelete={vi.fn()}
      />,
    );

    expect(document.querySelector('[data-runtime-visible-area-guide]')).not.toBeNull();
    expect(document.querySelector('[data-hotspot-id="door"]')).not.toBeNull();
  });

  it('exposes polygon-ready display and selection without enabling polygon editing', () => {
    const onSelectionChange = vi.fn();
    render(
      <HotspotImageStage
        imageSize={{ width: 100, height: 100 }}
        hotspots={[
          {
            id: 'triangle',
            label: 'Triangle',
            inputOrder: 7,
            geometry: {
              kind: 'polygon',
              vertices: [
                { x: 0.1, y: 0.1 },
                { x: 0.9, y: 0.1 },
                { x: 0.5, y: 0.9 },
              ],
            },
          },
        ]}
        selectedHotspotId="triangle"
        tool="select"
        camera={{ zoom: 1, pan: { x: 0, y: 0 } }}
        onSelectionChange={onSelectionChange}
        onCameraChange={vi.fn()}
        onCreate={vi.fn()}
        onCommitBounds={vi.fn()}
        onDelete={vi.fn()}
      />,
    );
    const polygon = document.querySelector<SVGGElement>(
      '[data-hotspot-id="triangle"][data-hotspot-geometry="polygon"]',
    )!;
    expect(polygon).not.toBeNull();
    expect(document.querySelector('[data-resize-handle]')).toBeNull();
    expect(screen.getByText('Order 7')).toBeInTheDocument();
    fireEvent.mouseDown(polygon, { button: 0 });
    expect(onSelectionChange).toHaveBeenCalledWith('triangle');
  });

  it('renders the exact mask and its additional tolerance independently of the geometry guide', () => {
    const path = 'M10,10L20,10L20,20L10,20Z';
    render(
      <HotspotImageStage
        imageSize={{ width: 100, height: 100 }}
        hotspots={[
          {
            id: 'masked',
            label: 'Masked',
            bounds: { x: 0, y: 0, width: 1, height: 1 },
            masked: true,
            hitTolerance: { x: 0.05, y: 0.05 },
          },
        ]}
        selectedHotspotId="masked"
        tool="select"
        camera={{ zoom: 1, pan: { x: 0, y: 0 } }}
        maskFeedback={{
          regionId: 'masked',
          path,
          logicalSize: { width: 100, height: 100 },
          tolerance: 5,
        }}
        onSelectionChange={vi.fn()}
        onCameraChange={vi.fn()}
        onCreate={vi.fn()}
        onCommitBounds={vi.fn()}
        onDelete={vi.fn()}
      />,
    );
    const exact = document.querySelector('[data-mask-exact-coverage]');
    const tolerance = document.querySelector('[data-mask-hit-tolerance]');
    expect(exact).toHaveAttribute('d', path);
    expect(exact).not.toHaveAttribute('stroke-width');
    expect(tolerance).toHaveAttribute('d', path);
    expect(tolerance).toHaveAttribute('stroke-width', '10');
    expect(document.querySelector('[data-hit-tolerance-guide]')).toBeNull();
  });

  it('normalizes restored pan after stage dimensions become available', async () => {
    Object.defineProperties(HTMLElement.prototype, {
      clientWidth: { configurable: true, get: () => 400 },
      clientHeight: { configurable: true, get: () => 300 },
    });
    const onCameraChange = vi.fn();
    render(
      <HotspotImageStage
        imageSize={{ width: 100, height: 100 }}
        hotspots={[]}
        selectedHotspotId={null}
        tool="select"
        camera={{ zoom: 1, pan: { x: 1000, y: -1000 } }}
        onSelectionChange={vi.fn()}
        onCameraChange={onCameraChange}
        onCreate={vi.fn()}
        onCommitBounds={vi.fn()}
        onDelete={vi.fn()}
      />,
    );
    await waitFor(() =>
      expect(onCameraChange).toHaveBeenCalledWith({ zoom: 1, pan: { x: 318, y: -268 } }),
    );
  });

  it('pixel-snaps moves by default and lets Alt temporarily invert snapping', () => {
    Object.defineProperties(HTMLElement.prototype, {
      clientWidth: { configurable: true, get: () => 400 },
      clientHeight: { configurable: true, get: () => 400 },
    });
    const onCommitBounds = vi.fn();
    const view = render(
      <HotspotImageStage
        imageSize={{ width: 100, height: 100 }}
        hotspots={[
          { id: 'door', label: 'Door', bounds: { x: 0.1, y: 0.1, width: 0.2, height: 0.2 } },
        ]}
        selectedHotspotId="door"
        tool="select"
        camera={{ zoom: 1.3, pan: { x: 0, y: 0 } }}
        zoomBasis="native"
        snapToImagePixels
        onSelectionChange={vi.fn()}
        onCameraChange={vi.fn()}
        onCreate={vi.fn()}
        onCommitBounds={onCommitBounds}
        onDelete={vi.fn()}
      />,
    );
    let hotspot = document.querySelector<HTMLElement>('[data-hotspot-id="door"]')!;
    fireEvent.mouseDown(hotspot, { button: 0, clientX: 200, clientY: 200 });
    fireEvent.mouseMove(window, { clientX: 205, clientY: 205 });
    fireEvent.mouseUp(window, { clientX: 205, clientY: 205 });
    const [, snapped] = onCommitBounds.mock.calls[0]!;
    expect(snapped.x).toBeCloseTo(0.14);
    expect(snapped.y).toBeCloseTo(0.14);
    expect(snapped.width).toBeCloseTo(0.2);
    expect(snapped.height).toBeCloseTo(0.2);

    onCommitBounds.mockClear();
    view.rerender(
      <HotspotImageStage
        imageSize={{ width: 100, height: 100 }}
        hotspots={[
          { id: 'door', label: 'Door', bounds: { x: 0.1, y: 0.1, width: 0.2, height: 0.2 } },
        ]}
        selectedHotspotId="door"
        tool="select"
        camera={{ zoom: 1.3, pan: { x: 0, y: 0 } }}
        zoomBasis="native"
        snapToImagePixels
        onSelectionChange={vi.fn()}
        onCameraChange={vi.fn()}
        onCreate={vi.fn()}
        onCommitBounds={onCommitBounds}
        onDelete={vi.fn()}
      />,
    );
    hotspot = document.querySelector<HTMLElement>('[data-hotspot-id="door"]')!;
    fireEvent.mouseDown(hotspot, { button: 0, clientX: 200, clientY: 200 });
    fireEvent.mouseMove(window, { clientX: 205, clientY: 205, altKey: true });
    fireEvent.mouseUp(window, { clientX: 205, clientY: 205, altKey: true });
    const [, unsnapped] = onCommitBounds.mock.calls[0]!;
    expect(unsnapped.x).toBeCloseTo(0.1 + 5 / 130);
    expect(unsnapped.y).toBeCloseTo(0.1 + 5 / 130);
  });

  it('commits a move exactly once when the pointer gesture ends', () => {
    Object.defineProperties(HTMLElement.prototype, {
      clientWidth: { configurable: true, get: () => 400 },
      clientHeight: { configurable: true, get: () => 400 },
    });
    const onCommitBounds = vi.fn();
    render(
      <HotspotImageStage
        imageSize={{ width: 100, height: 100 }}
        hotspots={[
          { id: 'door', label: 'Door', bounds: { x: 0.1, y: 0.1, width: 0.2, height: 0.2 } },
        ]}
        selectedHotspotId="door"
        tool="select"
        camera={{ zoom: 1, pan: { x: 0, y: 0 } }}
        onSelectionChange={vi.fn()}
        onCameraChange={vi.fn()}
        onCreate={vi.fn()}
        onCommitBounds={onCommitBounds}
        onDelete={vi.fn()}
      />,
    );
    const hotspot = document.querySelector<HTMLElement>('[data-hotspot-id="door"]')!;
    fireEvent.mouseDown(hotspot, { button: 0, clientX: 40, clientY: 40 });
    fireEvent.mouseMove(window, { clientX: 80, clientY: 80 });
    expect(onCommitBounds).not.toHaveBeenCalled();
    fireEvent.mouseUp(window, { clientX: 80, clientY: 80 });
    expect(onCommitBounds).toHaveBeenCalledTimes(1);
    expect(onCommitBounds).toHaveBeenCalledWith('door', {
      x: 0.2,
      y: 0.2,
      width: 0.2,
      height: 0.2,
    });
  });

  it('draws and resizes with one callback per completed gesture and cancels drafts with Escape', () => {
    Object.defineProperties(HTMLElement.prototype, {
      clientWidth: { configurable: true, get: () => 400 },
      clientHeight: { configurable: true, get: () => 400 },
    });
    const onCreate = vi.fn();
    const onCancelCreate = vi.fn();
    const onCommitBounds = vi.fn();
    const view = render(
      <HotspotImageStage
        imageSize={{ width: 100, height: 100 }}
        hotspots={[]}
        selectedHotspotId={null}
        tool="draw-rect"
        camera={{ zoom: 1, pan: { x: 0, y: 0 } }}
        onSelectionChange={vi.fn()}
        onCameraChange={vi.fn()}
        onCreate={onCreate}
        onCancelCreate={onCancelCreate}
        onCommitBounds={onCommitBounds}
        onDelete={vi.fn()}
      />,
    );
    const stage = document.querySelector<HTMLElement>(
      '[data-hotspot-image-stage] > div[tabindex]',
    )!;
    fireEvent.mouseDown(stage, { button: 0, clientX: 40, clientY: 40 });
    fireEvent.mouseMove(window, { clientX: 120, clientY: 120 });
    fireEvent.keyDown(stage, { key: 'Escape' });
    fireEvent.mouseUp(window, { clientX: 120, clientY: 120 });
    expect(onCreate).not.toHaveBeenCalled();
    expect(onCancelCreate).toHaveBeenCalledOnce();

    fireEvent.mouseDown(stage, { button: 0, clientX: 40, clientY: 40 });
    fireEvent.mouseMove(window, { clientX: 120, clientY: 120 });
    fireEvent.mouseUp(window, { clientX: 120, clientY: 120 });
    expect(onCreate).toHaveBeenCalledTimes(1);

    view.rerender(
      <HotspotImageStage
        imageSize={{ width: 100, height: 100 }}
        hotspots={[
          { id: 'door', label: 'Door', bounds: { x: 0.1, y: 0.1, width: 0.2, height: 0.2 } },
        ]}
        selectedHotspotId="door"
        tool="select"
        camera={{ zoom: 1, pan: { x: 0, y: 0 } }}
        onSelectionChange={vi.fn()}
        onCameraChange={vi.fn()}
        onCreate={onCreate}
        onCommitBounds={onCommitBounds}
        onDelete={vi.fn()}
      />,
    );
    const handle = document.querySelector<SVGRectElement>('[data-resize-handle="se"]')!;
    expect(handle.getAttribute('width')).toBe('20');
    expect(document.querySelector('[data-resize-handle-visual="se"]')).not.toBeNull();
    fireEvent.mouseDown(handle, { button: 0, clientX: 120, clientY: 120 });
    fireEvent.mouseMove(window, { clientX: 160, clientY: 160 });
    expect(onCommitBounds).not.toHaveBeenCalled();
    fireEvent.mouseUp(window, { clientX: 160, clientY: 160 });
    expect(onCommitBounds).toHaveBeenCalledTimes(1);
    const [resizedId, resizedBounds] = onCommitBounds.mock.calls[0]!;
    expect(resizedId).toBe('door');
    expect(resizedBounds.x).toBeCloseTo(0.1);
    expect(resizedBounds.y).toBeCloseTo(0.1);
    expect(resizedBounds.width).toBeCloseTo(0.3);
    expect(resizedBounds.height).toBeCloseTo(0.3);
  });

  it('captures Focus keyboard commands outside the stage and cancels move/resize before mouse-up', () => {
    Object.defineProperties(HTMLElement.prototype, {
      clientWidth: { configurable: true, get: () => 400 },
      clientHeight: { configurable: true, get: () => 400 },
    });
    const onCommitBounds = vi.fn();
    const onDelete = vi.fn();
    render(
      <div>
        <button type="button">Toolbar</button>
        <input aria-label="Text field" />
        <HotspotImageStage
          imageSize={{ width: 100, height: 100 }}
          hotspots={[
            { id: 'door', label: 'Door', bounds: { x: 0.1, y: 0.1, width: 0.2, height: 0.2 } },
          ]}
          selectedHotspotId="door"
          tool="select"
          camera={{ zoom: 1, pan: { x: 0, y: 0 } }}
          onSelectionChange={vi.fn()}
          onCameraChange={vi.fn()}
          onCreate={vi.fn()}
          onCommitBounds={onCommitBounds}
          onDelete={onDelete}
          captureWindowKeyboard
        />
      </div>,
    );
    const toolbar = screen.getByRole('button', { name: 'Toolbar' });
    const hotspot = document.querySelector<SVGGElement>('[data-hotspot-id="door"]')!;
    fireEvent.mouseDown(hotspot, { button: 0, clientX: 40, clientY: 40 });
    fireEvent.mouseMove(window, { clientX: 80, clientY: 80 });
    fireEvent.keyDown(toolbar, { key: 'Escape' });
    fireEvent.mouseUp(window, { clientX: 80, clientY: 80 });
    expect(onCommitBounds).not.toHaveBeenCalled();

    const handle = document.querySelector<SVGRectElement>('[data-resize-handle="se"]')!;
    fireEvent.mouseDown(handle, { button: 0, clientX: 120, clientY: 120 });
    fireEvent.mouseMove(window, { clientX: 160, clientY: 160 });
    fireEvent.keyDown(document.body, { key: 'Escape' });
    fireEvent.mouseUp(window, { clientX: 160, clientY: 160 });
    expect(onCommitBounds).not.toHaveBeenCalled();

    fireEvent.keyDown(toolbar, { key: 'Delete' });
    expect(onDelete).toHaveBeenCalledWith('door');
    const input = screen.getByRole('textbox', { name: 'Text field' });
    fireEvent.keyDown(input, { key: 'Backspace' });
    expect(onDelete).toHaveBeenCalledTimes(1);
  });

  it('pans empty image space by default, clears selection on an empty click, and keeps wheel zoom', () => {
    Object.defineProperties(HTMLElement.prototype, {
      clientWidth: { configurable: true, get: () => 400 },
      clientHeight: { configurable: true, get: () => 400 },
    });
    const onCameraChange = vi.fn();
    const onSelectionChange = vi.fn();
    render(
      <HotspotImageStage
        imageSize={{ width: 100, height: 100 }}
        hotspots={[]}
        selectedHotspotId="door"
        tool="select"
        camera={{ zoom: 1, pan: { x: 0, y: 0 } }}
        onSelectionChange={onSelectionChange}
        onCameraChange={onCameraChange}
        onCreate={vi.fn()}
        onCommitBounds={vi.fn()}
        onDelete={vi.fn()}
      />,
    );
    const stage = document.querySelector<HTMLElement>(
      '[data-hotspot-image-stage] > div[tabindex]',
    )!;
    fireEvent.mouseDown(stage, { button: 0, clientX: 50, clientY: 60 });
    fireEvent.mouseMove(window, { clientX: 80, clientY: 90 });
    fireEvent.mouseUp(window, { clientX: 80, clientY: 90 });
    expect(onCameraChange).toHaveBeenCalledWith({ zoom: 1, pan: { x: 30, y: 30 } });
    expect(onSelectionChange).not.toHaveBeenCalled();

    fireEvent.mouseDown(stage, { button: 0, clientX: 80, clientY: 90 });
    fireEvent.mouseUp(window, { clientX: 80, clientY: 90 });
    expect(onSelectionChange).toHaveBeenCalledWith(null);

    fireEvent.wheel(stage, { deltaY: -100 });
    expect(onCameraChange).toHaveBeenCalledTimes(2);
    expect(onCameraChange.mock.calls[1]?.[0].zoom).toBeGreaterThan(1);
  });

  it('prevents the browser from scrolling the editor surface while zooming', () => {
    Object.defineProperties(HTMLElement.prototype, {
      clientWidth: { configurable: true, get: () => 400 },
      clientHeight: { configurable: true, get: () => 400 },
    });
    const onCameraChange = vi.fn();
    render(
      <HotspotImageStage
        imageSize={{ width: 100, height: 100 }}
        hotspots={[]}
        selectedHotspotId={null}
        tool="select"
        camera={{ zoom: 1, pan: { x: 0, y: 0 } }}
        onSelectionChange={vi.fn()}
        onCameraChange={onCameraChange}
        onCreate={vi.fn()}
        onCommitBounds={vi.fn()}
        onDelete={vi.fn()}
      />,
    );
    const stage = document.querySelector<HTMLElement>(
      '[data-hotspot-image-stage] > div[tabindex]',
    )!;
    const event = new WheelEvent('wheel', { deltaY: -100, bubbles: true, cancelable: true });
    stage.dispatchEvent(event);

    expect(event.defaultPrevented).toBe(true);
    expect(onCameraChange).toHaveBeenCalledTimes(1);
  });
});
