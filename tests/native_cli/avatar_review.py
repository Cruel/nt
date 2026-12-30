#!/usr/bin/env python3
"""Avatar Review (`noveltea review`) behavioral tests through the public CLI."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from focused_render import decode_png
from procedural_vrm_fixtures import avatar, generate, glb, negative_avatar, reference_avatar

SOURCE = Path(__file__).resolve().parents[1] / "projects/humanoid-character-reference"
STILL_FILES = {
    "front": "still-front.png",
    "back": "still-back.png",
    "left": "still-left.png",
    "right": "still-right.png",
    "three-quarter": "still-three-quarter.png",
}
EXPECTED_EXPRESSIONS = [
    ("neutral", "neutral"),
    ("happy", "emotions"),
    ("angry", "emotions"),
    ("sad", "emotions"),
    ("relaxed", "emotions"),
    ("surprised", "emotions"),
    ("aa", "vowels"),
    ("ih", "vowels"),
    ("ou", "vowels"),
    ("ee", "vowels"),
    ("oh", "vowels"),
    ("blink", "blinks"),
    ("blinkLeft", "blinks"),
    ("blinkRight", "blinks"),
]


def run_cli(cli, args, *, cwd=None, json_mode=True, env=None, code=0):
    full = [str(cli)]
    if json_mode:
        full.append("--json")
    full.extend(map(str, args))
    result = subprocess.run(
        full,
        cwd=str(cwd) if cwd else None,
        env={**os.environ, "NOVELTEA_NO_DAEMON": "1", **(env or {})},
        capture_output=True,
        text=True,
        timeout=300,
    )
    assert result.returncode == code, (full, result.returncode, result.stdout, result.stderr)
    if json_mode:
        assert not result.stderr, (full, result.stderr)
        payload = json.loads(result.stdout)
        assert payload["success"] == (code == 0) and payload["exitCode"] == code, payload
        if code:
            assert payload["diagnostics"][-1]["message"], payload
        return payload
    return result.stdout


def extract_embedded_json(html):
    match = re.search(
        r'<script id="noveltea-review-data" type="application/json">(.*?)</script>',
        html,
        re.DOTALL,
    )
    assert match, "index.html is missing the embedded review data script tag"
    return json.loads(match.group(1))


def verify_review_folder(avatar_dir, *, width, height, expected_skipped=None):
    expected_files = {"review.json", "index.html", "expressions.png", *STILL_FILES.values()}
    actual_files = {p.name for p in avatar_dir.iterdir()}
    assert actual_files == expected_files, (actual_files, expected_files)

    manifest = json.loads((avatar_dir / "review.json").read_text(encoding="utf-8"))
    assert manifest["schema"] == "noveltea.avatar-review"
    assert manifest["version"] == 1
    assert manifest["preset"] == "humanoid-review"
    assert manifest["width"] == width and manifest["height"] == height

    stills = manifest["stills"]
    assert [s["view"] for s in stills] == list(STILL_FILES.keys())
    for still in stills:
        assert still["file"] == STILL_FILES[still["view"]]
        raw = (avatar_dir / still["file"]).read_bytes()
        assert still["sha256"] == "sha256:" + hashlib.sha256(raw).hexdigest()
        w, h, _ = decode_png(avatar_dir / still["file"])
        assert (w, h) == (still["width"], still["height"])
        assert w <= width and h <= height

    sheet = manifest["expressionSheet"]
    assert sheet["file"] == "expressions.png"
    sheet_raw = (avatar_dir / "expressions.png").read_bytes()
    assert sheet["sha256"] == "sha256:" + hashlib.sha256(sheet_raw).hexdigest()
    sw, sh, _ = decode_png(avatar_dir / "expressions.png")
    assert (sw, sh) == (sheet["width"], sheet["height"])

    items = [(i["name"], i["group"]) for i in sheet["items"]]
    assert items == EXPECTED_EXPRESSIONS, items

    skipped_names = {s["name"] for s in manifest["skipped"] if s["kind"] == "expression"}
    if expected_skipped is not None:
        assert skipped_names == expected_skipped, (skipped_names, expected_skipped)
    for item in manifest["skipped"]:
        assert item["reason"], item

    html = (avatar_dir / "index.html").read_text(encoding="utf-8")
    embedded = extract_embedded_json(html)
    assert embedded == manifest, "Embedded HTML JSON does not match review.json"
    assert "Content-Security-Policy" in html
    assert "default-src 'none'" in html
    return manifest, html


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cli", type=Path, required=True)
    args = parser.parse_args()
    cli = args.cli.resolve()

    with tempfile.TemporaryDirectory(prefix="noveltea-review-test-") as raw_tmp:
        tmp = Path(raw_tmp)
        empty = tmp / "empty-cwd"
        empty.mkdir()

        # 1. Local VRM with missing expressions (only 'happy' defined), no --output-dir (JSON + text).
        doc, data = avatar()
        vrm_path = tmp / "sample.vrm"
        vrm_bytes = glb(doc, bytearray(data))
        vrm_path.write_bytes(vrm_bytes)

        created_temps = []
        try:
            payload = run_cli(
                cli,
                ["review", vrm_path, "--width", 160, "--height", 160, "--backend", "software"],
                cwd=empty,
            )
            assert list(empty.iterdir()) == [], "Review must not create files in cwd"
            assert vrm_path.read_bytes() == vrm_bytes, "Review must not modify input avatar"
            review_info = payload["review"]
            assert review_info["temporary"] is True
            out_root = Path(review_info["output"])
            created_temps.append(out_root)
            assert out_root.is_dir()
            assert out_root.resolve().is_relative_to(Path(tempfile.gettempdir()).resolve())
            avatar_dir = Path(review_info["avatarDir"])
            assert avatar_dir == out_root / "sample"
            expected_skipped = {name for name, _ in EXPECTED_EXPRESSIONS if name != "happy"}
            manifest, _ = verify_review_folder(
                avatar_dir, width=160, height=160, expected_skipped=expected_skipped
            )
            assert manifest["avatar"]["file"] == "sample.vrm"
            assert manifest["summary"]["name"] == "Procedural Avatar"
            assert manifest["summary"]["counts"]["springs"] == 1
            assert manifest["summary"]["counts"]["humanoidBones"] == 15

            # Text output without --output-dir must also report an existing, complete folder.
            text_out = run_cli(
                cli,
                ["review", vrm_path, "--width", 160, "--height", 160, "--backend", "software"],
                cwd=empty,
                json_mode=False,
            )
            assert list(empty.iterdir()) == []
            page_match = re.search(r"^Page: (.+)$", text_out, re.MULTILINE)
            assert page_match, text_out
            text_page = Path(page_match.group(1).strip())
            created_temps.append(text_page.parent.parent)
            assert text_page.is_file()
            verify_review_folder(
                text_page.parent, width=160, height=160, expected_skipped=expected_skipped
            )

            # 2. --output-dir placement, replacement, and protection rules.
            out_dir = tmp / "reviews"
            first = run_cli(
                cli,
                [
                    "review",
                    vrm_path,
                    "--output-dir",
                    out_dir,
                    "--width",
                    160,
                    "--height",
                    160,
                    "--backend",
                    "software",
                ],
                cwd=empty,
            )
            assert first["review"]["temporary"] is False
            assert Path(first["review"]["avatarDir"]) == out_dir / "sample"
            verify_review_folder(out_dir / "sample", width=160, height=160, expected_skipped=expected_skipped)

            # Re-running replaces NovelTea's own review folder cleanly.
            second = run_cli(
                cli,
                [
                    "review",
                    vrm_path,
                    "--output-dir",
                    out_dir,
                    "--width",
                    160,
                    "--height",
                    160,
                    "--backend",
                    "software",
                ],
                cwd=empty,
            )
            assert second["success"] is True
            verify_review_folder(out_dir / "sample", width=160, height=160, expected_skipped=expected_skipped)

            # Refuse unrelated non-empty output root.
            unrelated_root = tmp / "unrelated"
            unrelated_root.mkdir()
            (unrelated_root / "keep.txt").write_text("do not delete")
            run_cli(cli, ["review", vrm_path, "--output-dir", unrelated_root], code=5)
            assert (unrelated_root / "keep.txt").read_text() == "do not delete"

            # Refuse unrelated avatar subfolder.
            unrelated_sub = tmp / "unrelated-sub"
            (unrelated_sub / "sample").mkdir(parents=True)
            (unrelated_sub / "sample" / "keep.txt").write_text("keep")
            run_cli(cli, ["review", vrm_path, "--output-dir", unrelated_sub], code=5)
            assert (unrelated_sub / "sample" / "keep.txt").read_text() == "keep"

            # Refuse wrong-schema review.json marker.
            bad_marker = tmp / "bad-marker"
            (bad_marker / "sample").mkdir(parents=True)
            (bad_marker / "sample" / "review.json").write_text(
                json.dumps({"schema": "other.format", "version": 1})
            )
            run_cli(cli, ["review", vrm_path, "--output-dir", bad_marker], code=5)

            # Refuse missing parent directory.
            run_cli(cli, ["review", vrm_path, "--output-dir", tmp / "missing" / "out"], code=5)

            # 3. Hostile avatar filename and metadata must be safely escaped in HTML JSON and plain text.
            hdoc, hdata = reference_avatar()
            hostile_name = "</script><script>window.__xss=1</script>"
            hdoc["extensions"]["VRMC_vrm"]["meta"].update(
                {
                    "name": hostile_name,
                    "authors": ["<b>evil</b>", "a & b"],
                    "copyrightInformation": "<svg onload=alert(1)>",
                    "licenseUrl": "javascript:alert(1)",
                }
            )
            hostile_vrm = tmp / "<img src=x onerror=alert(1)>.vrm"
            hostile_vrm.write_bytes(glb(hdoc, bytearray(hdata)))
            hostile_out = tmp / "hostile-out"
            hostile_res = run_cli(
                cli,
                [
                    "review",
                    hostile_vrm,
                    "--output-dir",
                    hostile_out,
                    "--width",
                    160,
                    "--height",
                    160,
                    "--backend",
                    "software",
                ],
                cwd=empty,
            )
            h_dir = Path(hostile_res["review"]["avatarDir"])
            h_manifest, h_html = verify_review_folder(h_dir, width=160, height=160)
            assert h_manifest["summary"]["name"] == hostile_name
            assert h_manifest["avatar"]["file"] == hostile_vrm.name
            assert "</script><script>window.__xss=1</script>" not in h_html
            assert "<svg onload=alert(1)>" not in h_html
            assert "<img src=x onerror=alert(1)>" not in h_html
            assert "\\u003c/script\\u003e\\u003cscript\\u003e" in h_html

            # 4. Invalid avatar, missing file, usage errors, and Asset ID without a Project.
            invalid_vrm = tmp / "broken.vrm"
            invalid_vrm.write_bytes(b"not a vrm")
            bad_res = run_cli(cli, ["review", invalid_vrm, "--backend", "software"], code=4)
            assert "broken.vrm" in bad_res["diagnostics"][-1]["message"], bad_res

            neg_doc, neg_data = negative_avatar("legacy")
            neg_vrm = tmp / "incomplete.vrm"
            neg_vrm.write_bytes(glb(neg_doc, bytearray(neg_data)))
            neg_res = run_cli(cli, ["review", neg_vrm, "--backend", "software"], code=4)
            assert "incomplete.vrm" in neg_res["diagnostics"][-1]["message"], neg_res

            missing_res = run_cli(cli, ["review", tmp / "nope.vrm"], code=4)
            assert "nope.vrm" in missing_res["diagnostics"][-1]["message"], missing_res

            run_cli(cli, ["review", tmp / "model.glb"], code=2)
            run_cli(cli, ["review", tmp / "clip.vrma"], code=2)
            run_cli(cli, ["review", vrm_path, vrm_path], code=2)
            run_cli(cli, ["review", vrm_path, "--unknown"], code=2)
            run_cli(cli, ["review", "avatar"], cwd=empty, code=3)

            # 5. Project Asset ID review.
            project = tmp / "project"
            shutil.copytree(SOURCE, project)
            generate(project / "assets/models", reference=True)
            proj_out = tmp / "proj-out"
            proj_res = run_cli(
                cli,
                [
                    "--project",
                    project,
                    "review",
                    "avatar",
                    "--output-dir",
                    proj_out,
                    "--width",
                    160,
                    "--height",
                    160,
                    "--backend",
                    "software",
                ],
            )
            p_manifest, _ = verify_review_folder(Path(proj_res["review"]["avatarDir"]), width=160, height=160)
            assert p_manifest["avatar"]["assetId"] == "avatar"
            assert not (project / ".noveltea/saves").exists()
        finally:
            for folder in created_temps:
                shutil.rmtree(folder, ignore_errors=True)


if __name__ == "__main__":
    main()
