#!/usr/bin/env python3
"""Context-tree plugin experiment for shaman.

Tracks which files/tools the agent actually accesses, scores them by access
frequency, recency, kind, and size, and injects a compact priority map into
the system prompt. This is an incubation experiment: it does not change the
runner's pruning/compaction yet. It learns the filing order first.

Index: <root>/.shaman/context-tree.json (metadata only; raw tool output is
not stored, only a short redacted first-line hint per entry).
"""
import json
import math
import os
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "sdk", "python"))
from shaman_plugin import Plugin  # noqa: E402

plugin = Plugin("context-tree")
SECRET = re.compile(r"(sk-[A-Za-z0-9_-]{20,}|AKIA[0-9A-Z]{16}|ghp_[A-Za-z0-9]{36})")
TRUNK_NAMES = {"AGENTS.md", "SHAMAN.md", "MEMORY.md", "README.md"}


def index_path(root):
    return os.path.join(root, ".shaman", "context-tree.json") if root else ""


def load_index(root):
    path = index_path(root)
    if not path:
        return {}
    try:
        with open(path) as f:
            data = json.load(f)
        return data if isinstance(data, dict) else {}
    except Exception:
        return {}


def save_index(root, index):
    path = index_path(root)
    if not path:
        return
    try:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        tmp = path + ".tmp"
        with open(tmp, "w") as f:
            json.dump(index, f, indent=2, sort_keys=True)
        os.replace(tmp, path)
    except Exception as exc:  # never break the turn for bookkeeping
        plugin.log(f"context-tree: could not save index: {exc}")


def subject_for(tool, inp):
    for key in ("filePath", "path", "notebookPath", "pattern", "command"):
        v = inp.get(key) if isinstance(inp, dict) else None
        if isinstance(v, str) and v:
            return v
    return tool


def bucket_for(subject):
    name = os.path.basename(subject)
    if name in TRUNK_NAMES or subject.startswith("docs/"):
        return "trunk"
    parts = [p for p in subject.split("/") if p and p != "."]
    return "branch:" + parts[0] if len(parts) > 1 else "leaf"


def score(entry, now):
    age_h = max(0.0, (now - float(entry.get("last", now))) / 3600.0)
    recency = math.exp(-age_h / 24.0)
    access = math.log1p(max(0, int(entry.get("count", 0))))
    size_pen = min(float(entry.get("bytes", 0)) / 200000.0, 1.0) * 0.25
    bucket = entry.get("bucket", "leaf")
    kind = 1.0 if bucket == "trunk" else 0.4 if bucket.startswith("branch:") else 0.0
    error_boost = 0.2 if entry.get("last_error") else 0.0
    return round(2 * access + 2 * recency + kind + error_boost - size_pen, 3)


def seed_trunk(root, index):
    now = time.time()
    for rel in ("AGENTS.md", "SHAMAN.md", ".shaman/MEMORY.md"):
        if os.path.isfile(os.path.join(root, rel)):
            entry = index.setdefault(rel, {"subject": rel, "bucket": "trunk", "count": 0, "bytes": 0})
            entry.setdefault("bucket", "trunk")


def record(root, tool, inp, output, is_error):
    if not root:
        return
    index = load_index(root)
    seed_trunk(root, index)
    subject = subject_for(tool, inp or {})
    now = time.time()
    entry = index.setdefault(subject, {"subject": subject, "count": 0, "bytes": 0})
    entry["count"] = int(entry.get("count", 0)) + 1
    entry["last"] = now
    entry["tool"] = tool
    entry["bucket"] = bucket_for(subject)
    entry["bytes"] = len(output or "")
    entry["last_error"] = bool(is_error)
    hint = SECRET.sub("[REDACTED]", (output or "").strip().splitlines()[0][:160]) if output and output.strip() else ""
    if hint:
        entry["hint"] = hint
    save_index(root, index)


def render(root, limit=12):
    index = load_index(root)
    if root:
        seed_trunk(root, index)
    now = time.time()
    rows = []
    for entry in index.values():
        if not isinstance(entry, dict):
            continue
        rows.append((score(entry, now), entry))
    rows.sort(key=lambda x: x[0], reverse=True)
    lines = []
    for value, entry in rows[:limit]:
        hint = f" — {entry['hint']}" if entry.get("hint") else ""
        lines.append(
            f"- [{entry.get('bucket', 'leaf')}] {entry.get('subject')} "
            f"(score {value}, x{entry.get('count', 0)}{hint})"
        )
    return "\n".join(lines)


@plugin.hook("tool.after")
def after_tool(ev):
    record(plugin.root, ev.get("tool", ""), ev.get("input") or {}, ev.get("output", ""), ev.get("is_error", False))


@plugin.hook("chat.system")
def inject_priority(ev):
    text = render(plugin.root)
    if not text:
        return None
    appendix = (
        "\n\n<context-tree priority=\"experimental\">\n"
        "Priority filing of recently accessed context (trunk > branches > leaves). "
        "Prefer trunk items and high-score branches; treat leaf details as disposable "
        "unless they are the current task. Scores: access frequency + recency + kind - size.\n"
        + text
        + "\n</context-tree>"
    )
    return {"system": (ev.get("system") or "") + appendix}


@plugin.tool("context_tree_status", "Show the context-tree priority index learned from tool use")
def status(_input, _ctx):
    text = render(plugin.root)
    return text or "(context tree is empty; read/edit files first)"


plugin.run()
