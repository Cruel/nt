"""Real interactive focused Stage Text: pinned locale, family and reveal track."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


preparation, harness, source = (Path(value).resolve() for value in sys.argv[1:4])


def compare_native_wasm(native, wasm, width=1280, height=720):
    # The native renderer supplies RGBA and Chromium supplies BGRA. The
    # fixture paints white glyphs, so channel ordering is immaterial here.
    # Use a spatial tolerance, not a whole-frame mean that could hide missing
    # text in a mostly empty viewport. Allow at most 2px displacement and 5%
    # unmatched foreground in either direction, and 15% coverage variation.
    assert len(native) == len(wasm) == width * height * 4
    def mask(pixels):
        return {(i % width, i // width) for i in range(width * height)
                if min(pixels[i * 4:i * 4 + 3]) > 180}
    a, b = mask(native), mask(wasm)
    assert min(len(a), len(b)) > 100, (len(a), len(b))
    def unmatched(left, right):
        return sum(not any((x + dx, y + dy) in right
                           for dx in range(-2, 3) for dy in range(-2, 3))
                   for x, y in left) / len(left)
    missing, extra = unmatched(a, b), unmatched(b, a)
    ratio = len(b) / len(a)
    print(f"Native/WASM white glyph coverage: {len(a)}/{len(b)}, ratio={ratio:.4f}, "
          f"unmatched native={missing:.4f}, unmatched WASM={extra:.4f}")
    assert 0.85 <= ratio <= 1.15 and max(missing, extra) <= 0.05


def main():
    with TemporaryDirectory(prefix="nt-interactive-stage-text-") as folder:
        base = Path(folder)
        root, transport, mount = (base / name for name in ("project", "transport", "mount"))
        shutil.copytree(source / "tests/projects/spatial-reference-a", root,
                        ignore=shutil.ignore_patterns(".noveltea"))
        lab = source / "tests/projects/feature-lab"
        (root / "assets/fonts").mkdir(exist_ok=True)
        for font in ("dejavusans", "dejavusans-bold"):
            shutil.copy2(lab / "records/assets" / (font + ".yaml"), root / "records/assets" / (font + ".yaml"))
        for filename in ("DejaVuSans.ttf", "DejaVuSans-Bold.ttf"):
            shutil.copy2(lab / "assets/fonts" / filename, root / "assets/fonts" / filename)
        (root / "records/materials/caption-fx.yaml").write_text('''id: caption-fx
label: Caption Effect
data:
  base: {kind: preset, preset: active-text}
  parameters: {}
  textures: {}
''')
        (root / "typography.yaml").write_text('''fontFamilies:
  caption-family:
    regular: dejavusans
    bold: dejavusans-bold
styles:
  caption-style:
    fontFamily: caption-family
    size: 96
    color: "#ffffff"
    material: {material: caption-fx, parameters: {}, textures: {}}
''')
        (root / "i18n/messages.yaml").write_text('''messages:
  17111111-1111-4111-8111-111111111111:
    kind: named
    key: caption.sample
    source: "[b][icon=red] Localized Stage Text[/b]"
structuredMessageIds: {}
''')
        (root / "records/stages/text-stage.yaml").write_text('''id: text-stage
label: Stage Text
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera: {projection: canvas-2d, referenceSize: [1920, 1080], parallaxReferenceDistance: 1000}
    - id: title
      transform: {position: [300, 400, 0]}
      text:
        style: caption-style
        content: {localized: caption.sample, markup: active-text}
        bounds: {x: 0, "y": 0, width: 1500, height: 200}
      motion:
        - id: reveal
          track: {kind: record, track: reveal}
''')
        tracks = root / "records/motion-tracks"
        tracks.mkdir(exist_ok=True)
        (tracks / "reveal.yaml").write_text('''id: reveal
label: Reveal
data:
  durationMs: 1000
  loop: once
  blend: replace
  root:
    type: keyframes
    durationMs: 1000
    target: self
    property: textReveal
    frames:
      - {timeMs: 0, value: 0}
      - {timeMs: 1000, value: 1}
''')
        transport.mkdir()
        mount.mkdir()
        subprocess.run([str(preparation), "--emit-interactive-witness", str(root),
                        "stage", "text-stage", "en", str(transport), "glsl-330"],
                       check=True, timeout=120)
        document = json.loads((transport / "focused-document.json").read_text())
        assert document["data"]["sampleTimeMs"] is None
        assert document["data"]["localization"]["defaultLocale"] == "en"
        assert "caption-style" in document["data"]["typography"]["styles"]
        assert any(resource.get("assetId") == "red" and resource["kind"] == "image"
                   for resource in document["resources"])
        for index, resource in enumerate(document["resources"]):
            destination = mount / resource["logicalPath"].removeprefix("project:/")
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(transport / "__focused-prepared" / ("a" * 32) / str(index), destination)
        shutil.copy2(transport / "focused-document.json", mount / "focused-document.json")
        # The engine harness consumes the same pinned interactive document as
        # the editor, but uses native logical paths instead of the HTTP server.
        sample = base / "scrub-500.rgba"
        subprocess.run([str(harness), "[stage-text][gpu]", "--reporter", "compact"],
                       env={**os.environ, "NOVELTEA_STAGE_TEXT_FOCUSED": str(mount),
                            "NOVELTEA_STAGE_TEXT_PARITY": str(sample)},
                       check=True, timeout=120)
        if len(sys.argv) > 4:
            from focused_render import decode_png
            cli = Path(sys.argv[4]).resolve()
            png = base / "cli-500.png"
            subprocess.run([str(cli), "--no-daemon", "--project", str(root), "render", "stage",
                            "text-stage", "--backend", "software", "--locale", "en",
                            "--width", "1280", "--height", "720", "--time-ms", "500",
                            "--output", str(png)], check=True, timeout=120)
            width, height, pixels = decode_png(png)
            assert (width, height) == (1280, 720)
            assert pixels == sample.read_bytes(), "CLI and focused scrub pixels differ at 500 ms"
            print("Matched native CLI and focused scrub pixels at 500 ms.")
        if len(sys.argv) > 5:
            web = Path(sys.argv[5]).resolve()
            web_transport = base / "web-transport"
            web_transport.mkdir()
            subprocess.run([str(preparation), "--emit-interactive-witness", str(root),
                            "stage", "text-stage", "en", str(web_transport), "essl-300"],
                           check=True, timeout=120)
            subprocess.run([str(source / "editor/node_modules/.bin/electron"), "--no-sandbox",
                            str(source / "editor/scripts/certify-stage-transform-delta.cjs"),
                            str(web), str(web_transport), "--native-prepared-only",
                            "--stage-text-parity"], check=True, timeout=120,
                           env={**os.environ, "ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})
            compare_native_wasm(sample.read_bytes(), (web_transport / "wasm-500.bgra").read_bytes())

        # Exercise native Text Style playback separately from Stage Text's
        # static markup and motion-track reveal contract.
        playback_transport = base / "playback-transport"
        playback_mount = base / "playback-mount"
        playback_transport.mkdir()
        playback_mount.mkdir()
        subprocess.run([str(preparation), "--emit-interactive-witness", str(root),
                        "text-style", "caption-style", "en", str(playback_transport), "glsl-330"],
                       check=True, timeout=120)
        playback_document = json.loads((playback_transport / "focused-document.json").read_text())
        assert playback_document["data"]["textStylePlayback"] is True
        for index, resource in enumerate(playback_document["resources"]):
            destination = playback_mount / resource["logicalPath"].removeprefix("project:/")
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(playback_transport / "__focused-prepared" / ("a" * 32) / str(index), destination)
        shutil.copy2(playback_transport / "focused-document.json", playback_mount / "focused-document.json")
        playback_pixels = base / "playback.rgba"
        subprocess.run([str(harness), "[typography-preview][gpu]", "--reporter", "compact"],
                       env={**os.environ, "NOVELTEA_STAGE_TEXT_FOCUSED": str(playback_mount),
                            "NOVELTEA_STAGE_TEXT_PARITY": str(playback_pixels)},
                       check=True, timeout=120)
        if len(sys.argv) > 5:
            web_playback = base / "web-playback"
            web_playback.mkdir()
            subprocess.run([str(preparation), "--emit-interactive-witness", str(root),
                            "text-style", "caption-style", "en", str(web_playback), "essl-300"],
                           check=True, timeout=120)
            subprocess.run([str(source / "editor/node_modules/.bin/electron"), "--no-sandbox",
                            str(source / "editor/scripts/certify-stage-transform-delta.cjs"),
                            str(web), str(web_playback), "--native-prepared-only",
                            "--stage-text-parity"], check=True, timeout=120,
                           env={**os.environ, "ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})
            compare_native_wasm(playback_pixels.read_bytes(), (web_playback / "wasm-playback.bgra").read_bytes())


if __name__ == "__main__":
    main()
