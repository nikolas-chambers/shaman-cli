#!/usr/bin/env python3
"""Curated model-DB plugin for shaman.

Ships `models.json` (provider/model -> curated settings: timeout, context,
output, cost, vision, reasoning effort, body extras, ...) through the
`models.enrich` plugin hook. Core applies enrichments over its built-in
catalog and under user config `provider` entries, so the DB can be updated
(`shaman plugin update model-db`, or just edit the JSON) without a release.

Install: copy this directory to ~/.config/shaman/plugins/model-db/ or
<project>/.shaman/plugins/model-db/, or add its path to config "plugin".
"""
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "sdk", "python"))
from shaman_plugin import Plugin  # noqa: E402

plugin = Plugin("model-db")
HERE = os.path.dirname(os.path.abspath(__file__))


def load_db():
    try:
        with open(os.path.join(HERE, "models.json")) as f:
            data = json.load(f)
        return data if isinstance(data, list) else []
    except Exception as exc:
        plugin.log(f"model-db: could not load models.json: {exc}")
        return []


DB = load_db()


@plugin.hook("models.enrich")
def enrich(_params):
    return DB


@plugin.tool("status", "Report how many curated model entries this plugin provides")
def status(_input, _ctx):
    providers = sorted({e.get("provider", "?") for e in DB if isinstance(e, dict)})
    return f"model-db: {len(DB)} curated models across {len(providers)} providers ({', '.join(providers)})"


@plugin.tool("search", "Search the curated model DB by substring",
            {"type": "object", "properties": {"query": {"type": "string"}}, "required": ["query"]})
def search(inp, _ctx):
    q = str(inp.get("query", "")).lower()
    hits = [f"{e.get('provider')}/{e.get('id')}" for e in DB
            if isinstance(e, dict) and q in f"{e.get('provider')}/{e.get('id')}".lower()]
    return "\n".join(hits) if hits else "no matches"


plugin.run()
