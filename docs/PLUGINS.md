# Plugins

A plugin is any executable that speaks newline-delimited JSON-RPC 2.0 on stdin/stdout. Load it from config
(`"plugin": ["./guard.py"]`) or put an executable in `.shaman/plugins/` or `~/.config/shaman/plugins/`.
`stderr` is free for logging.

SDKs handle the protocol: [Python](../sdk/python/shaman_plugin.py) · [TypeScript](../sdk/typescript/plugin.ts).
Complete example: [examples/plugins/guard.py](../examples/plugins/guard.py).

## Bundles and management

A plugin can also be a directory bundle containing `plugin.json` plus its
executable. Put bundles in `~/.config/shaman/plugins/<name>/` or
`<project>/.shaman/plugins/<name>/`, or reference a directory/path from config
`plugin` entries. Manifest fields used by shaman: `name`, `version`,
`description`, `main` (or `command`/`server`), and optional `update`
(a shell string or argv run inside the bundle by `shaman plugin update`).

```json
{
  "name": "context-tree",
  "version": "0.1.0",
  "description": "Priority filing for long-context pruning and compaction",
  "main": "context_tree.py"
}
```

Bundled tools are namespaced as `<plugin>_<tool>` (unless already prefixed),
so a plugin cannot accidentally shadow a built-in tool name; the plugin still
receives its original tool name in `tool.call`. Manage bundles with
`shaman plugins`, `shaman plugin update <name>` (manifest update command, or
`git pull --ff-only` for a git checkout — plugins only change when their own
update succeeds), and `shaman plugin remove <name> --write` (moves the bundle
aside to `<name>.removed`). Core binary updates remain separate and
release-tag based (`shaman upgrade`).

## Protocol

shaman sends `initialize` `{version, protocol: 1, root}`; the plugin answers
`{name, hooks: [...], tools: [{name, description, parameters, permission?}], failurePolicy?, timeout?}`.

| Hook (request) | Params | Result (all optional) |
|---|---|---|
| `tool.before` | `session, tool, input` | `{"input": {...}}` rewrite, or `{"block": "reason"}` |
| `tool.after` | `session, tool, input, output, is_error` | `{"output": "..."}` |
| `permission.ask` | `permission, subject, title` | `{"action": "allow" \| "deny"}` (omit to defer to rules) |
| `chat.system` | `agent, system` | `{"system": "..."}` |
| `chat.message` | `session, text` | `{"text": "..."}` |
| `tool.call` | `name, input, session, root` | `{"output", "is_error"?, "title"?}` (for tools you declared) |
| `models.enrich` | `{}` (once, at startup) | `[{provider, id, ...}]` curated model entries — see below |

`models.enrich` lets a plugin ship curated per-model metadata (context/output
limits, cost, timeout, vision, reasoning effort, body extras — the same fields
config `provider.<id>.models.<model>` accepts). Core merges the returned array
over its built-in catalog and **under** user config, so config always wins.
Unknown models on a known provider are added; an unknown provider is created
only when the entry carries `baseURL`. Enrichments apply in runtime sessions
(`run`, TUI, `serve`, ACP) and in `models`/`debug` inspection (which loads
plugins only, without connecting MCP servers; `--no-mcp` skips that too). The
bundled [`packs/model-db`](../packs/model-db/README.md) is the reference
implementation — a JSON DB plus a tiny hook.

`event` notifications (list `"event"` in hooks): `prompt`, `tool.end`, `idle`, `error`, with a `data` object.

Hooks run in load order with a 10 s timeout. `tool.before` is a gate, so it fails closed: if it errors, times
out or the plugin has died, the call is blocked with the reason. A plugin that only advises can answer
`"failurePolicy": "ignore"` to let calls through instead, and `"timeout"` (1–30 s) sets the gate's wait
(SDKs: `Plugin(name, failure_policy=..., timeout=...)`, `new Plugin(name, {failurePolicy, timeout})`). Every
other hook is logged and skipped on failure, never fatal; a failed `permission.ask` defers to the rules. Plugin tools
use the `plugin` permission (default `ask`) unless they declare their own.

C++ embedders can implement `shaman::plugin::Hooks` and add it to the `plugin::Host` directly.

Plugins/packs are the incubation layer for new ideas: prototype there first, document permissions and context
cost, cover it with tests/evals, and promote only proven mechanisms into built-in tools/skills. Curated bundles
live in [`packs/`](../packs/README.md); upstream servers are configured by preset (`shaman mcp add <preset>`),
not vendored into the binary.
