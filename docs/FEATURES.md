# Features

Everything shaman does, in one place. "Comparable to" names other agents with a similar feature, so you know what to
expect; **extra** marks what shaman adds. Details live in the [README](../README.md) and [CONFIG](CONFIG.md).

## Models and providers

| Feature | Comparable to |
|---|---|
| 20+ providers with a key, any OpenAI-compatible, OpenAI Responses or Anthropic-style endpoint, Ollama and LM Studio | opencode |
| Tuned models: settings tested on a real coding job for each model, built into the binary, best first | Aider (per-model settings) |
| Only tuned models listed by default (`tunedOnly`); any model still works by name | **extra** |
| Per-model reasoning effort, temperature, output cap, context size and tool choice | Claude Code, Codex, opencode |
| Per-model rate limits (`rpm`/`rpd`/`tpm`/`tpd`), shared across shaman processes | **extra** |
| Waits out per-minute limits; backs off and retries on 429, honouring `retry-after` | Claude Code |
| Output cap shrinks to fit a nearly empty prepaid balance | **extra** |
| Opt-in fallback to another no-cost model when one is rate limited | **extra** |
| Curated model database plugin (766 models from Models.dev) | opencode (Models.dev) |

## Agent loop

| Feature | Comparable to |
|---|---|
| Core tools sent every step, the rest loaded on demand through `tool_search` | Claude Code |
| A pack's tools sent when the request is about its subject (browser, database, ...) | **extra** |
| Skills: every skill listed in one line, its instructions loaded when used; `.agents`, `.claude` and built-in skills | Claude Code, Codex |
| Read, write, edit, multi-edit, `apply_patch`, notebooks, list, glob, grep, bash | Claude Code, Codex, opencode |
| Background shell jobs with output, input and kill | Claude Code |
| Subagents (`task`), also in the background | Claude Code, opencode |
| Todo list | Claude Code, opencode |
| Plan mode that ends by asking you to approve the plan | Claude Code, opencode, Cline |
| `question`: the agent asks you, and is not offered when nobody can answer | Claude Code |
| `/goal`: keeps working until the goal is verified | Codex |
| Read-only tools run in parallel | Claude Code, Codex |
| Loop guard against runaway repeats | |
| Formatter and language-server errors reported after each edit | opencode |
| `symbols`: definitions, outlines and a repository map across 25 languages | Aider (repo map) |
| Web fetch, web search and HTTP | Claude Code, Codex |

## Context and memory

| Feature | Comparable to |
|---|---|
| Automatic compaction, with old tool outputs pruned first | Claude Code, Codex, opencode |
| `/context` shows where the context window goes | Claude Code |
| `AGENTS.md` / `CLAUDE.md` instructions, nested by folder | Claude Code, Codex |
| `# note` saves to project memory | Claude Code |
| Shared memory providers (local, or Meko over MCP), searched before a turn and fed after it | **extra** |

## Safety

| Feature | Comparable to |
|---|---|
| Edits and commands ask first; accept-edits and plan modes (`Shift-Tab`) | Claude Code |
| Permission rules per tool and command pattern | Claude Code, opencode |
| OS sandbox for shell commands (bubblewrap, sandbox-exec) | Claude Code, Codex |
| Hooks before and after tools, on each prompt and when the agent stops | Claude Code |
| `/revert`, `/fork` and `/undo` from snapshots outside your git history | Claude Code, opencode, Cline |
| Secrets redacted from tool output; read-before-edit | |
| Keys in the OS keychain | |

## Surfaces

| Feature | Comparable to |
|---|---|
| Full-screen terminal UI with themes, keybinds and a statusline | Claude Code, opencode |
| One-shot runs with JSON events (`shaman run --format json`) | Claude Code, Codex |
| Web UI and desktop window, several sessions at once, phone pairing by QR code | opencode |
| HTTP API with Python and TypeScript clients | opencode |
| VS Code extension; Agent Client Protocol for Zed | |
| MCP client (stdio, HTTP, OAuth, resources, prompts) and MCP server | Claude Code, Codex, opencode |
| `/shaman` on GitHub issues and PRs | Claude Code, Codex, Copilot |
| Plugins in any language; curated packs | Claude Code, opencode |
| Sessions: export, import, share, search, stats, fork, archive | opencode |
| New release offered at start: update now (verified download), skip this version, or later; `update_check: false` turns it off | Codex |
| Git worktrees, cron schedules, `doctor`, shell completions | |
| One native binary with millisecond startup; portable mode; Linux, macOS, Windows, Termux | **extra** |
