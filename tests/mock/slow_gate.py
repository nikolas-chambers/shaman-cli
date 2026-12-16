#!/usr/bin/env python3
"""Plugin whose tool.before never answers in time; GATE_POLICY sets its failurePolicy."""
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "sdk", "python"))
from shaman_plugin import Plugin

p = Plugin("slowgate", failure_policy=os.environ.get("GATE_POLICY", "fail"), timeout=1)


@p.hook("tool.before")
def before(_ev):
    time.sleep(3)


p.run()
