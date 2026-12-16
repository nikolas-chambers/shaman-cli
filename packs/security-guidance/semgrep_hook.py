#!/usr/bin/env python3
"""Opt-in Semgrep PostToolUse hook example for shaman.

Reads the hook JSON on stdin (and SHAMAN_FILE from the environment). If the
edited file is a regular file and `semgrep` is installed, scans just that file
with Semgrep's community rules. Findings are printed to stderr and the hook
exits 2, which shaman appends to the tool output as feedback for the model.
Missing Semgrep or non-code files are a no-op (exit 0).

Config example:
  "hooks": {
    "PostToolUse": [{
      "matcher": "edit|write|multiedit|apply_patch",
      "command": "python3 packs/security-guidance/semgrep_hook.py",
      "timeout": 120
    }]
  }
"""
import json
import os
import shutil
import subprocess
import sys

CODE_EXTS = {
    ".c", ".cc", ".cpp", ".cs", ".go", ".java", ".js", ".jsx", ".kt", ".kts",
    ".php", ".py", ".rb", ".rs", ".scala", ".sh", ".swift", ".ts", ".tsx",
}


def main() -> int:
    try:
        json.load(sys.stdin)
    except Exception:
        pass
    path = os.environ.get("SHAMAN_FILE", "")
    if not path or not os.path.isfile(path):
        return 0
    if os.path.splitext(path)[1].lower() not in CODE_EXTS:
        return 0
    semgrep = shutil.which("semgrep")
    if not semgrep:
        return 0
    try:
        proc = subprocess.run(
            [semgrep, "--config", "auto", "--disable-version-check", "--json", "--quiet", "--timeout", "60", path],
            capture_output=True,
            text=True,
            timeout=110,
        )
    except Exception as exc:  # keep the agent moving; surface as a warning only
        print(f"semgrep hook: could not run ({exc})", file=sys.stderr)
        return 0
    try:
        data = json.loads(proc.stdout or "{}")
    except Exception:
        return 0
    results = data.get("results") or []
    if not results:
        return 0
    lines = [f"security guidance ({path}): {len(results)} Semgrep finding(s)"]
    for r in results[:20]:
        loc = r.get("start") or {}
        lines.append(
            "- {check_id} at {path}:{line}: {msg}".format(
                check_id=r.get("check_id", "finding"),
                path=path,
                line=loc.get("line", "?"),
                msg=(r.get("extra") or {}).get("message", "review this pattern"),
            )
        )
    print("\n".join(lines), file=sys.stderr)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
