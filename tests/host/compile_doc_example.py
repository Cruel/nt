"""Compile a loose Project for GameHost without linking authoring tools into the test."""
import json
from pathlib import Path
import subprocess
import sys

compiler, source, destination = sys.argv[1:]
result = subprocess.run([compiler, source, "--emit-native-compiled"], check=True,
                        stdout=subprocess.PIPE, timeout=120)
compiled = json.loads(result.stdout)
if not compiled["ok"]:
    raise RuntimeError(compiled["diagnostics"])
Path(destination).parent.mkdir(parents=True, exist_ok=True)
Path(destination).write_bytes(compiled["canonicalJson"].encode("utf-8"))
