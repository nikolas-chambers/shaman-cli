# Context-tree plugin experiment

An opt-in shaman plugin that learns which files/tools the agent actually
accesses and injects a compact priority map into future system prompts.

This is an incubation experiment, not core runner behaviour. It exists to
test a better long-context filing model before promoting anything into the
runner:

- **Trunk:** project instructions and durable memory (`AGENTS.md`,
  `SHAMAN.md`, `.shaman/MEMORY.md`, top-level docs).
- **Branches:** directories/modules that keep being touched.
- **Leaves:** one-off tool outputs and transient files.

Scores combine access frequency, recency, bucket kind, last-error signal,
and a small size penalty. The plugin stores only metadata (tool, subject,
counts, byte size, timestamp, and a short redacted first-line hint) in
`.shaman/context-tree.json`; raw tool output is not retained by the plugin.

## Enable

```jsonc
{
  "plugin": ["./packs/context-tree/context_tree.py"]
}
```

Or use an absolute path in user config. Then run shaman normally; after
tools run, later turns get a `<context-tree priority="experimental">`
block in the system prompt. Inspect the learned index with the
`context_tree_status` tool.

## Promotion criteria

Promote parts of this into core only after evals show, against the current
prune/compact behaviour:

- fewer lost “trunk” facts on long sessions;
- equal or better task success;
- lower tokens/latency at equal quality;
- no increase in stale or poisoned-memory errors.

Until then, keep it in `packs/` where it can evolve without destabilising
the runner.
