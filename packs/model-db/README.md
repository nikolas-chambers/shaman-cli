# Model DB plugin

Curated per-model settings for shaman, shipped as a plugin instead of being
baked into the binary. Model metadata (new models, context windows, prices,
sensible timeouts) changes far faster than releases, so it lives in
`models.json` here and reaches the provider registry through the
`models.enrich` plugin hook (see [`docs/PLUGINS.md`](../../docs/PLUGINS.md)).

## Install

Copy this directory to `~/.config/shaman/plugins/model-db/` (all projects) or
`<project>/.shaman/plugins/model-db/`, or point config `"plugin"` at
`model_db.py`. Update with `shaman plugin update model-db` (runs
`refresh.py`, pulling the latest Models.dev list) or by editing
`models.json` directly — no new shaman binary needed. The snapshot is
embedded rather than a git submodule of the catalog: copying the pack
directory works standalone, and `refresh.py` is the update path.

## Data source

`models.json` (766 entries) is generated from the [Models.dev](https://models.dev)
catalog — the de-facto standard registry with the same shape as LiteLLM's
model-prices file (context/output limits, cost per 1M tokens including
cache-read pricing, modalities, tool-calling) — by
[`refresh.py`](refresh.py) (2026-12-16). Generation keeps non-deprecated
text, tool-calling models on providers shaman knows (anthropic, openai,
google, xai, deepseek, mistral, groq, perplexity, moonshot, opencode,
openrouter, together, fireworks, cerebras, deepinfra, zai, nvidia,
huggingface, sambanova), maps vision capability and unsupported-ability flags
(`supportsTemperature`/`supportsReasoning`/`supportsStructuredOutput: false`
where the catalog says so), and assigns a per-class request timeout
(opus/fable/pro: 600s; haiku/flash/mini/nano/free: 120s; otherwise 180–300s
by context). `free` follows explicit free tiers only and is never set for
`opencode` (rotating Zen promos must not become free-first defaults).
Bedrock/Vertex timeouts are appended manually — their id formats differ
from Models.dev. Long-context price tiers (some providers double prices
past a token threshold) are not modeled; flat per-1M rates are used.

## What an entry looks like

```json
{"provider": "anthropic", "id": "claude-opus-5-5", "timeout": 600}
```

Any `ModelInfo` field works: `name`, `context` (number or
`{"window": N, ...}`), `output`, `timeout`, `vision`, `free`,
`cost: {"input": USD/1M, "output": USD/1M, "cacheRead": USD/1M}`,
`api`, `temperature`, `reasoningEffort`, `body`, `tools`, `limits`,
`responseFormat`, `toolChoice`, `maxTokens`, and capability flags
`supportsTemperature` / `supportsReasoning` / `supportsStructuredOutput`
(set `false` to stop shaman sending knobs the model rejects). Entries for an unknown provider are applied only when the entry
also carries `baseURL` (optionally `providerName`, `api`, `env`, `keyless`).

## Precedence

Built-in catalog < this plugin's enrichments < user config `provider`
entries < live `/models` refresh (which preserves known metadata). Your
config always wins; the plugin only fills in what you haven't set.

## Tools

The plugin also exposes `model_db_status` (entry/provider counts) and
`model_db_search {query}` for inspecting the DB from inside a session.
Enrichments apply in runtime sessions (`run`, TUI, `serve`, ACP) and in
`shaman models` / `shaman debug` output (plugins load without MCP there).
