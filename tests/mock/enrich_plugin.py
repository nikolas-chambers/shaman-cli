#!/usr/bin/env python3
"""Test plugin: enriches a built-in model (cost) and adds a new free model."""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "sdk", "python"))
from shaman_plugin import Plugin  # noqa: E402

plugin = Plugin("enrich-test")


@plugin.hook("models.enrich")
def enrich(_params):
    return [
        {"provider": "anthropic", "id": "claude-sonnet-5", "cost": {"input": 3.25, "output": 10}},
        {"provider": "anthropic", "id": "claude-enriched-1", "name": "Claude Enriched 1",
         "context": 64000, "output": 8192, "free": True},
    ]


plugin.run()
