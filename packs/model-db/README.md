# Model DB plugin

Curated per-model settings for shaman, shipped as a plugin instead of being
baked into the binary. Model metadata (new models, context windows, prices,
sensible timeouts) changes far faster than releases, so it lives in
`models.json` here and reaches the provider registry through the
`models.enrich` plugin hook (see [`docs/PLUGINS.md`](../../docs/PLUGINS.md)).

## Install

Copy this directory to `~/.config/shaman/plugins/model-db/` (all projects) or
`<project>/.shaman/plugins/model-db/`, or point config `"plugin"` at
`model_db.py`. Update with `shaman plugin update model-db` (git pull) or by
editing `models.json` directly — no new shaman binary needed.

## What an entry looks like

```json
{"provider": "anthropic", "id": "claude-opus-5-5", "timeout": 600}
```

Any `ModelInfo` field works: `name`, `context` (number or
`{"window": N, ...}`), `output`, `timeout`, `vision`, `free`,
`cost: {"input": USD/1M, "output": USD/1M}`, `api`, `temperature`,
`reasoningEffort`, `body`, `tools`, `limits`, `responseFormat`, `toolChoice`,
`maxTokens`. Entries for an unknown provider are applied only when the entry
also carries `baseURL` (optionally `providerName`, `api`, `env`, `keyless`).

## Precedence

Built-in catalog < this plugin's enrichments < user config `provider`
entries < live `/models` refresh (which preserves known metadata). Your
config always wins; the plugin only fills in what you haven't set.

## Tools

The plugin also exposes `model_db_status` (entry/provider counts) and
`model_db_search {query}` for inspecting the DB from inside a session.
Enrichments apply in runtime sessions (`run`, TUI, `serve`, ACP); inspection
commands such as `shaman models` don't start plugins.
