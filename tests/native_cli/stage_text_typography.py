"""Narrow Stage Text closed-domain export and font-coverage witness."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile


cli, writer, source = (Path(value).resolve() for value in sys.argv[1:4])


def invoke(binary, args, value=None, expected=0):
    result = subprocess.run([str(binary), *map(str, args)],
                            input=None if value is None else json.dumps(value),
                            text=True, capture_output=True, timeout=120)
    assert result.returncode == expected, (result.returncode, result.stdout[-3000:], result.stderr[-3000:])
    return json.loads(result.stdout)


def main():
    with TemporaryDirectory(prefix="nt-stage-text-typography-") as temp:
        root = Path(temp) / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", root,
                        ignore=shutil.ignore_patterns(".noveltea"))
        lab = source / "tests/projects/feature-lab"
        (root / "assets/fonts").mkdir(parents=True, exist_ok=True)
        for record, filename in (("dejavusans", "DejaVuSans.ttf"), ("ipag", "ipag.ttf")):
            shutil.copy2(lab / "records/assets" / (record + ".yaml"),
                         root / "records/assets" / (record + ".yaml"))
            shutil.copy2(lab / "assets/fonts" / filename, root / "assets/fonts" / filename)
        materials = root / "records/materials"
        materials.mkdir(exist_ok=True)
        for name in ("caption-accent-fx", "caption-outside-fx"):
            (materials / (name + ".yaml")).write_text(
                f"id: {name}\nlabel: {name}\ndata:\n  base: {{kind: preset, preset: active-text}}\n"
                "  parameters: {}\n  textures: {}\n")
        typography = root / "typography.yaml"
        original = '''fontFamilies:
  caption-accent-family:
    regular: {$ref: {collection: assets, id: dejavusans}}
  caption-outside-family:
    regular: {$ref: {collection: assets, id: ipag}}
styles:
  caption-normal:
    fontFamily: sys
    size: 64
  caption-accent:
    fontFamily: caption-accent-family
    size: 72
    material: {material: {$ref: {collection: materials, id: caption-accent-fx}}, parameters: {}, textures: {}}
  caption-outside:
    fontFamily: caption-outside-family
    size: 80
    material: {material: {$ref: {collection: materials, id: caption-outside-fx}}, parameters: {}, textures: {}}
'''
        typography.write_text(original)
        caption = root / "records/compositions/caption.yaml"
        caption_source = '''id: caption
label: Caption
data:
  inputs:
    appearance:
      type: text-style
      allowedStyles: [caption-normal, caption-accent]
      default: {kind: text-style, id: caption-normal}
  nodes:
    - id: label
      transform: {position: [150, 200, 0]}
      text:
        content: {markup: active-text, source: {kind: inline, text: "[b]Sample[/b]"}}
        style: caption-normal
        bounds: {x: 0, "y": 0, width: 800, height: 200}
      bindings: {text.style: appearance}
'''
        caption.write_text(caption_source)
        stage = root / "records/stages/layered.yaml"
        stage.write_text(stage.read_text() + "    - id: caption\n      composition: caption\n")

        def validate(expected=0):
            return invoke(cli, ["--no-daemon", "--json", "--project", root, "validate"], expected=expected)

        def prepare(physical=False):
            result = invoke(writer, [root, "--emit-native-physical" if physical else "--emit-native-prepared"])
            assert result["status"] == "prepared", result.get("diagnostics", result.get("error"))
            return result["artifact"]

        validate()
        artifact = prepare(True)
        game = artifact["compiledProject"]
        assert set(game["typography"]["styles"]) == {"caption-normal", "caption-accent"}
        assert set(game["typography"]["fontFamilies"]) == {"caption-accent-family"}
        assert set(artifact["shaderMaterialMetadata"]["materials"]) == {"caption-accent-fx", "tint"}
        assets = {asset["id"] for asset in game["resources"]["assets"]}
        assert "dejavusans" in assets and "ipag" not in assets
        verified = invoke(writer, ["--verify-compiled-stdin"], game)
        assert verified["verified"], verified
        baseline = game["saveContract"]
        # Export preserves the full admitted Project's compatibility hash;
        # recomputing against the pruned resource table is not its contract.
        assert baseline.startswith("sc2:")
        output = Path(temp) / "caption.ntpkg"
        result = invoke(writer, ["--write-native-package-stdin"], {
            "project": game, "options": artifact["packageOptions"], "outputPath": str(output),
        })
        assert result.get("ok") and result.get("success"), result
        with ZipFile(output) as package:
            assert "assets/fonts/DejaVuSans.ttf" in package.namelist()
            assert "assets/fonts/ipag.ttf" not in package.namelist()
            assert set(json.loads(package.read("shader-materials.json"))["materials"]) == {"caption-accent-fx", "tint"}
            assert json.loads(package.read("game")) == game

        if "--render" in sys.argv[4:]:
            # Exercise the non-default choice through the real focused
            # renderer as well as the retained package graph.
            from focused_render import decode_png
            output = Path(temp) / "caption.png"
            args = ["--no-daemon", "--json", "--project", root, "render", "composition", "caption",
                    "--output", output, "--backend", "software", "--width", "640", "--time-ms", "250"]
            invoke(cli, args)
            default_png = output.read_bytes()
            inputs = Path(temp) / "inputs.json"
            inputs.write_text(json.dumps({"appearance": {"kind": "text-style", "id": "caption-accent"}}))
            invoke(cli, [*args, "--inputs", inputs])
            accent_png = output.read_bytes()
            assert accent_png != default_png
            _, _, pixels = decode_png(output)
            assert sum(1 for i in range(0, len(pixels), 4) if pixels[i] > 200) > 100
            inputs.write_text(json.dumps({"appearance": {"kind": "text-style", "id": "caption-outside"}}))
            invoke(cli, [*args, "--inputs", inputs], expected=4)
            assert output.read_bytes() == accent_png

        caption.write_text(caption_source.replace("[caption-normal, caption-accent]", "[caption-accent, caption-normal]"))
        assert prepare()["compiledProject"]["saveContract"] == baseline
        typography.write_text(original.replace("size: 72", "size: 84"))
        assert prepare()["compiledProject"]["saveContract"] == baseline
        caption.write_text(caption_source.replace("[caption-normal, caption-accent]", "[caption-normal]"))
        reduced = prepare()["compiledProject"]
        assert reduced["saveContract"] != baseline
        assert set(reduced["typography"]["styles"]) == {"caption-normal"}

        # A glyph supported only by the base face must also be checked with
        # the non-default runtime choice. The system fallback lacks this glyph.
        typography.write_text(original.replace("fontFamily: sys", "fontFamily: caption-outside-family", 1))
        caption.write_text(caption_source.replace("[b]Sample[/b]", "珍"))
        missing = validate(6)
        gaps = [d for d in missing["diagnostics"] if d["code"] == "localization.font_coverage"]
        assert any("caption-accent" in d["message"] and "/compositions/caption/" in d["path"] for d in gaps), gaps
        assert not any("Text Style: caption-normal." in d["message"] for d in gaps), gaps
        # Repeat with the same glyph supplied by a named Message, rather than
        # the inline structured Message. Its usage must select the same domain.
        message_file = root / "i18n/messages.yaml"
        message_source = message_file.read_text()
        message_file.write_text(message_source.replace("messages: {}", '''messages:
  17111111-1111-4111-8111-111111111111:
    kind: named
    key: caption.sample
    source: "珍"'''))
        caption.write_text(caption_source.replace('kind: inline, text: "[b]Sample[/b]"',
                                                   'kind: localized, key: caption.sample'))
        missing = validate(6)
        gaps = [d for d in missing["diagnostics"] if d["code"] == "localization.font_coverage"]
        assert any("caption-accent" in d["message"] and "/compositions/caption/" in d["path"] for d in gaps), gaps
        assert not any("Text Style: caption-normal." in d["message"] for d in gaps), gaps
        message_file.write_text(message_source)
        typography.write_text(original)
        caption.write_text(caption_source.replace("[b]Sample[/b]", "[wait]Forbidden"))
        invalid = validate(4)
        assert any("Dialogue-flow tags are not permitted in static text" in d["message"]
                   for d in invalid["diagnostics"]), invalid
        caption.write_text(caption_source.replace("[b]Sample[/b]", "[f=caption-accent-family]Sample[/f]"))
        invalid = validate(4)
        assert any(d["code"] == "rich_text.invalid_tag"
                   and d["sourceUrl"] == "project:/records/compositions/caption.yaml"
                   and d["path"].endswith("/text/content/source/text")
                   and d["line"] > 1
                   and "technical/ACTIVE_TEXT.md" in d["message"]
                   for d in invalid["diagnostics"]), invalid
        print("Stage Text Typography export, Save Contract, and alternative font coverage passed.")


if __name__ == "__main__":
    main()
