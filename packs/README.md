# Integration packs

Curated, opt-in bundles that connect shaman to best-in-class open-source
tools and services. A pack is **not** a vendored copy of an upstream server:
shaman stays one native binary, and each pack is either

- a remote MCP preset (`shaman mcp add <preset> [--write]`), configured
  against the vendor's hosted endpoint;
- a local package command (for example `npx ...`), run only after the user
  installs/configures it;
- a native shaman skill under `skills/`; or
- an example hook/plugin under `packs/` or `examples/plugins/`.

## Catalog

| Pack | Install | What it adds | Notes |
|---|---|---|---|
| [Meko](meko/README.md) | `shaman mcp add meko --write` | Shared governed memory across agents | Opt-in `memoryProviders`; local memory stays available offline |
| Context7 | `shaman mcp add context7 --write` | Current, version-specific library docs | Remote MCP; optional API-key env var via `--api-key-env` |
| GitHub | `shaman mcp add github --write` / `--read-only` | Repos, issues, PRs, Actions, security alerts | Prefer scoped/read-only toolsets for review work |
| Browser evidence | See [browser](browser/README.md); presets: `shaman mcp add playwright --write`, `shaman mcp add chrome-devtools --write` | Playwright checks/screenshots + live Chrome debugging | CLI/skill loop first for token efficiency; MCP for stateful sessions/perf |
| Playwright | `shaman mcp add playwright --write` | Browser automation/E2E via accessibility snapshots | Local `npx` package; for high-throughput coding, the Playwright CLI + the built-in `webapp-testing` skill can use fewer tokens |
| Chrome DevTools | `shaman mcp add chrome-devtools --write` | Live Chrome console/network/performance/heap debugging | Local `npx` package; keep signed-in/sensitive profiles out of it |
| Sentry | `shaman mcp add sentry --write` | Production errors, traces, logs | Scope tokens to one org/project; default header is `Bearer {env:SENTRY_AUTH_TOKEN}` |
| DBHub | `shaman mcp add dbhub --write` | Postgres/MySQL/SQLite/etc. via one MCP server | Set `DBHUB_DSN` in the environment and connect with a read-restricted database user |
| Security guidance | See [security-guidance](https://github.com/nikolas-chambers/shaman-cli/blob/main/packs/security-guidance/semgrep_hook.py) | Opt-in Semgrep feedback after edits | Example hook only; install Semgrep yourself, enable per project |
| Context-tree experiment | See [context-tree](context-tree/README.md) | Priority filing for long-context pruning/compaction | Plugin incubator; promote only after evals beat current prune/compact |
| Model DB | Copy [model-db](model-db/README.md) to a plugins dir | Curated per-model settings (context/output/cost incl. cache reads, capability flags, timeouts) for 766 models via `models.enrich` | Data plugin generated from Models.dev by `refresh.py`; `shaman plugin update model-db` pulls the latest list in place; user config still wins |

## Folder policy

- `skills/` — built into the binary; keep small, fast-loading, and dependency-free.
- `packs/` — shaman-side integration bundles (setup docs, examples, demo/eval notes). No upstream server code is copied here.
- `examples/plugins/` — protocol examples for shaman's own plugin SDK.
- `third_party/upstream/` — reserved for optional **evaluation-only** submodules (see below). Nothing here is linked into the shipped binary.
- `third_party/qrcodegen/` — existing vendored library, unchanged.

## Forks/submodules

Do not fork a hosted MCP server just to list it: prefer the vendor endpoint
or package so updates, auth, and security fixes stay upstream. Fork or
submodule only when shaman needs to modify, evaluate, or embed the code.

When that is justified, keep it evaluation-only and out of the runtime:

```sh
mkdir -p third_party/evals
# Example only — add when an eval step actually needs it:
# git submodule add https://github.com/SWE-agent/mini-swe-agent third_party/evals/mini-swe-agent
```

Record the upstream URL, licence, pinned commit, and why it is not runtime
code in `third_party/upstream/README.md` before adding a submodule.
