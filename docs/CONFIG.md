# Configuration

Layers, lowest priority first; objects merge key by key:

1. `~/.config/shaman/shaman.json(c)` (Windows: `%APPDATA%\shaman`)
2. `shaman.json(c)` or `.shaman/shaman.json(c)`, from the project root down to the current directory
3. `$SHAMAN_CONFIG` (a path), then `$SHAMAN_CONFIG_CONTENT` (inline JSON)

JSONC is accepted (comments, trailing commas). Any string may use `{env:NAME}` or `{file:path}`.
`shaman debug config` prints the sources and the merged result.

```jsonc
{
  "model": "opencode/big-pickle",           // provider/model; default: the best tuned model you have a key for ($SHAMAN_MODEL also works)
  "default_agent": "build",
  "free_fallback": false,                   // opt-in: rate-limited or too-large no-cost model -> the next one (unlisted ids ending ":free" count as no-cost)
  "tunedOnly": true,                        // list and pick only models tuned for shaman (any model works by name)
  "autoContinue": true,                     // nudge a model that stops mid-task: "Let me..." with no action, or an empty reply after a tool (twice per turn at most). A reply cut off at the output limit always goes on, and fails after 3 in a row
  "deferTools": false,                      // true: send a stub for every tool + tool_search (replaces toolRouting)
  "toolRouting": "soft",                    // default: core tools plus what the request needs, the rest via tool_search; "off" sends all
  "snapshot": true,                         // git-backed /undo of file changes
  "instructions": ["docs/CONVENTIONS.md"],  // SHAMAN.md or AGENTS.md load automatically

  // allow | ask | deny, per permission, optionally per subject pattern (most specific wins)
  "permission": {
    "edit": "ask",
    "bash": { "*": "ask", "npm test*": "allow", "rm -rf *": "deny" },
    "webfetch": "allow", "websearch": "allow", "mcp": "ask", "plugin": "ask", "external_directory": "ask"
  },

  "agent": {
    "plan": { "model": "anthropic/claude-sonnet-5" },
    "review": { "description": "Reviews diffs", "prompt": "Report bugs only.", "tools": { "write": false, "edit": false },
                "color": "#ff6b6b", "hidden": false, "disabled": false, "max_steps": 40 }
  },

  "command": { "test": { "template": "Run the tests and fix failures. $ARGUMENTS", "description": "Fix tests" } },

  // Extra or overridden providers (OpenAI-compatible or Anthropic protocol)
  "provider": {
    "mylab": { "api": "openai", "baseURL": "http://gpu-box:8000/v1", "apiKey": "{env:LAB_KEY}",
               "models": { "qwen-coder": { "name": "Qwen Coder", "context": 128000 } } }
  },

  "mcp": {
    "fs":   { "command": ["npx", "-y", "@modelcontextprotocol/server-filesystem", "."], "environment": {} },
    "docs": { "url": "https://example.com/mcp", "headers": { "X-Team": "core" } },   // OAuth when the server asks
    "meko": { "url": "https://mcp.mekodata.ai/mcp", "headers": { "Authorization": "Bearer {env:MEKO_API_KEY}", "User-Agent": "meko-mcp-installer/1.0" } },
    "old":  { "command": ["legacy-server"], "enabled": false }
  },

  // Optional shared-memory providers consulted automatically before each turn.
  // Any MCP context server can be used by renaming the server/tools below.
  "memoryProviders": [
    { "server": "meko", "datapackId": "", "agentId": "shaman", "retrieve": true, "capture": true, "tokenBudget": 4000 }
  ],

  "lsp": { "timeout": 3000, "servers": { "zls": { "command": ["zls"], "extensions": [".zig"] }, "pyright": { "disabled": true } } },
  "formatter": { "ruff": false, "mine": { "command": ["my-fmt", "$FILE"], "extensions": [".foo"] } },   // or false
  "plugin": ["./tools/guard.py", { "command": ["node", "plugin.js"] }],
  "notify": { "desktop": true, "sound": true, "min_seconds": 20 },   // or false; turn done / permission / question
  "redact_secrets": true,          // mask API keys, tokens and private keys in tool output before the model sees it
  "goal_max_rounds": 5,            // /goal: how many self-checks before stopping
  "update_check": true,            // daily release check: the TUI offers update now / skip this version / later, the web UI shows a notice (SHAMAN_NO_UPDATE_CHECK=1 also stops it)
  "share": { "url": "https://paste.example.com/api", "token": "{env:PASTE_TOKEN}" }   // optional upload for `shaman share`
}
```

Markdown agents (`.shaman/agents/<name>.md`) and commands (`.shaman/commands/<name>.md`) take front matter:

```markdown
---
description: Reviews diffs for bugs
mode: primary            # primary | subagent | all
model: opencode/big-pickle
tools: read, grep, glob, bash
---
You are a strict reviewer. Report bugs only, with path:line.
```

Command templates support `$ARGUMENTS`, `$1`..`$9`, `` !`shell` ``, `@file`, and front matter `agent`, `model` and `subagent`. Model refs support variants like `provider/model#high`.

Sessions: `shaman session archive|unarchive|list [--archived]` manages archived sessions; `shaman export ... --sanitize` redacts secrets.

Permission modes sit on top of the rules: `default` asks as configured, `acceptEdits` allows file edits inside the
project without asking, `plan` switches to the read-only plan agent (which ends with `plan_exit`, asking you to
approve the plan before it switches to `build`), and `yolo` allows every "ask". Explicit `deny` rules hold in every
mode. Set it with `--mode` (`default`/`acceptEdits`/`yolo`), `/mode`, `Shift-Tab` in the terminal UI, the mode menu
in the web UI, or `"mode"` in an API message (`plan` is chosen in the UIs, or just select the `plan` agent).

Environment variables that change behaviour: `TAVILY_API_KEY`, `EXA_API_KEY` or `BRAVE_SEARCH_API_KEY` switch
`websearch` to that service (default DuckDuckGo). Shell commands always run with `CI=true`, `GIT_TERMINAL_PROMPT=0`,
`PAGER=cat` and similar set (unless you set them yourself), so tools fail fast instead of waiting for input.

Project memory: the `memory` tool writes `.shaman/MEMORY.md`, which is added to every session's system prompt. Edit
or delete it by hand any time.

Shared memory providers (`memoryProviders`) are opt-in. Run `shaman mcp add meko` to print the Meko config
snippet, or `shaman mcp add meko --write` to merge it into your user config, back up any existing file, verify the
endpoint, and pin the sole visible datapack (or use `--datapack <id-or-name>`; with several visible datapacks it
prompts on a TTY or lists them for selection). `shaman mcp remove meko --write` removes that server/provider entry,
and `shaman mcp status` lists configured shared-memory providers. See [examples/meko](../packs/meko/README.md).
Each entry names an MCP server already configured under `mcp` and defaults to Meko's `context_search` /
`memory_add` / `conversation_create` / `conversation_add_message` / `track_token_usage` tools, with
`datapackId` empty meaning the provider's default datapack. Before a top-level turn, shaman searches the provider
and injects bounded, cited results as untrusted external context; after a successful turn it captures the exchange
and token usage (Meko extracts durable memories server-side), explicit local `memory add` calls also write to
configured providers, and `memory action=search` queries them directly. Explicit `deny` permission rules for the
MCP tools still suppress automatic calls; provider failures never block the turn. Local memory and repository
instructions remain available offline. The bundled `shared-memory` skill teaches the model when to search/save
explicitly. For Meko, create an API key in the portal and set `MEKO_API_KEY`, or use `shaman mcp auth meko` when
the endpoint offers OAuth.

Tool schemas are re-sent on every step, so, as in Claude Code, shaman sends the core tools and lists the rest by
name in `tool_search`, which loads them when needed (`"toolRouting": "soft"`, the default). Always sent: `read`,
`write`, `edit`, `bash`, `glob`, `grep`, `list`, `task` and `skill` (every skill, one line each), plus `question`
when someone can answer. A pack's tools are also sent when the request is about its subject (browser, database,
...), and MCP servers no pack describes are sent in full up to 8 tools in total. A tool loaded or used once stays
loaded for the turn; starting a background command loads the job tools. To always send a tool to a model, set
`"tools": {"name": true}` on that model. `"toolRouting": "off"` sends everything.

### Tuned models

Shaman ships settings tuned for its own agent ([`src/shaman/provider/tuned.json`](../src/shaman/provider/tuned.json),
built into the binary), best first. Each model passed a real coding job with them: rate limits, output cap,
context size and reasoning effort. With `"tunedOnly": true` (the default) `shaman models` and the pickers list only
tuned models, and the default model is the best tuned one you have a key for. Any other model still works by name,
with a notice that it is not tuned. `"tunedOnly": false` lists everything. Your own `provider` settings override
the tuned ones.

## Shell permissions

Each part of a `bash` command (split on `;`, `&&`, `|` and newlines) is checked on its own, and the strictest
answer wins. Read-only commands (`ls`, `cat`, `grep`, `rg`, `find`, `git status/diff/log/show`) run without asking.
They ask again when the command redirects output to a file, uses `$(...)` or backticks, or carries a flag that writes
or runs something: `find -delete/-exec/-ok/-fprint`, `rg --pre`, `git diff/log/show --output/--ext-diff`.

## MCP permissions

MCP tools ask first (permission `mcp`, subject `<server>_<tool>`). Allow a trusted server, or tune single tools, right
where the server is configured; general `permission` rules still win, and `deny` holds even with `--yolo`:

```jsonc
"mcp": {
  "docs":   { "url": "https://example.com/mcp", "permission": "allow" },
  "github": { "command": ["github-mcp"], "permission": { "*": "allow", "delete_repository": "deny", "merge_pull_request": "ask" } }
},
"permission": { "mcp": { "fs_write_*": "ask" } }
```

## Recommended MCP servers

`shaman mcp add <preset> [--write]` prints or installs curated presets; without `--write` it only prints the
snippet. Presets: `meko`, `context7`, `github [--read-only]`, `sentry`, `playwright`, `chrome-devtools`, and
`dbhub` (the last needs `DBHUB_DSN` in the environment — connect with a read-restricted database user). See
[packs](../packs/README.md) for the catalog and folder policy, and [examples/meko](../packs/meko/README.md) for
the shared-memory demo. Local-package presets run through `npx` only after you write the config and start shaman.

## Keys

Where a provider's key comes from, first match wins: `apiKey` in config (or `[keys]` in `shaman.ini`), a key saved
with `shaman auth login`, the provider's environment variable, then `apiKeyCommand`. Saved keys live in the OS
keychain when there is one: macOS Keychain, Windows Credential Manager, or the Secret Service on Linux (GNOME Keyring,
KWallet; needs `secret-tool` and a desktop session). `auth.json` then only notes that a key exists. Without a
keychain, in portable mode, or with `SHAMAN_NO_KEYCHAIN=1`, the key is stored in `auth.json` (readable only by you).
`shaman auth secure` moves keys from `auth.json` into the keychain; `shaman auth list` shows where each key comes from;
`shaman doctor` shows the storage in use.

## Terminal UI

```jsonc
"tui": {
  "theme": "halloween",      // shaman (homepage blue-green), dark, light, pink, halloween, dracula, nord, gruvbox, solarized, monokai, sunset, ocean, forest, mono
  "accent": "#ff8c1a",       // optional colour overrides: accent, code, heading, add, del, warn, info
  "mouse": true,             // wheel and finger-drag scrolling (hold Shift to select text); or /mouse
  "scroll": { "speed": 3, "acceleration": false, "invert": false },
  "statusline": "~/.config/shaman/status.sh",   // gets the session as JSON on stdin; its first line shows bottom right
  "keybinds": { "ctrl+g": "/sessions", "ctrl+t": "/theme", "ctrl+y": "copy" }  // a slash command or palette, editor,
                             // details, paste, copy, mode, clear, new, scroll:bottom, scroll:top,
                             // scroll:halfup, scroll:halfdown
}
```

In the input: `!command` runs a shell command in the project (without asking, since you typed it) and sends its
output with your next message; `# note` appends to `.shaman/MEMORY.md`; Ctrl-V (or `/paste`) attaches an image from
the clipboard; `/copy` copies the last reply (`/copy code` its last code block); `/context` shows what the context
window is spent on; `/theme` switches theme; `/effort` sets reasoning effort; Shift-Tab cycles permission modes.

## Providers and models

Any provider, built in or your own, takes these options; a model entry for a known model changes only the fields
you give. The bundled [model DB plugin](../packs/model-db/README.md) supplies researched defaults for these same
fields (766 models from Models.dev) under your config entries — install it under `plugin` and update in place with
`shaman plugin update model-db`:

```jsonc
"provider": {
  "openai": {
    "models": {
      "gpt-5.5": { "reasoningEffort": "high", "context": { "limit": 64000, "compactAt": 0.8 } }
    }
  },
  "google": {
    "models": { "gemini-2.5-flash": { "temperature": 0.2, "tools": { "websearch": false, "webfetch": false } } }
  },
  "mylab": {
    "api": "openai",                 // openai (chat completions) | responses (OpenAI Responses) | anthropic
    "baseURL": "http://gpu-box:8000/v1",
    "apiKeyCommand": "pass show lab/key",   // or "apiKey"; the command's output is reused for 45 minutes
    "authHeader": "api-key",         // send the key in this header instead of Authorization: Bearer
    "creditURL": "https://openrouter.ai/api/v1/key",  // optional GET for the remaining USD budget
    "headers": { "X-Team": "core" },
    "body": { "top_p": 0.9 },        // extra request fields for every model here
    "limits": { "rpm": 30, "tpm": 8000 },  // optional default budget for every model here
    "models": {
      "qwen-coder": { "name": "Qwen Coder", "output": 8192, "vision": false,
                      "cost": { "input": 0, "output": 0 }, "body": { "repetition_penalty": 1.05 },
                      "context": { "window": 32768, "maxToolOutput": 12000, "keepToolOutputs": 3 },
                      "limits": { "rpm": 30, "rpd": 1000, "tpm": 8000, "tpd": 200000 } }
    }
  }
}
```

| Model option | |
|---|---|
| `name` | display name |
| `context` | a number (window size in tokens) or an object: `window`, `limit` (use at most this many tokens), `pruneAt` (default 0.6: stub out old tool outputs above this share), `compactAt` (0.85: summarise), `keepToolOutputs` (6), `maxToolOutput` (characters per tool result) |
| `output` | maximum output tokens the model accepts |
| `timeout` | per-request timeout in seconds (0 = provider default of 600) |
| `vision` | whether the model accepts image inputs (a warning is shown when attached images go to a model without it) |
| `free` | mark the model as no-cost: eligible for the free-first default pick and the rate-limit fallback chain |
| `cost` | `{"input": USD/1M, "output": USD/1M, "cacheRead": USD/1M}` — used for cost display, session totals (cached reads at `cacheRead`, or a 10%-of-input heuristic when unset) and the credit preflight below |
| `reasoningEffort` | `low`, `medium` or `high` for models that think (OpenAI `reasoning_effort` or Responses `reasoning`, Anthropic extended thinking, Gemini). Change it live with `/effort` or `--effort` (`off` disables thinking) |
| `temperature` | default temperature (an agent's own setting wins) |
| `supportsTemperature` / `supportsReasoning` / `supportsStructuredOutput` | set `false` for models that reject temperature / reasoning effort / structured-output requests; shaman then never sends those knobs (from agent, config or `/effort`) |
| `body` | extra JSON merged into each request, for provider-specific knobs |
| `tools` | turn tools off for this model, e.g. `{"*": false, "read": true, "edit": true, "bash": true}` for a small model |
| `responseFormat` | structured output request for OpenAI-compatible endpoints, e.g. `{"type":"json_object"}` or a JSON-schema `{"type":"json_schema","json_schema":{...}}` |
| `toolChoice` | `auto`, `none`, `required` or `tool:<name>`; Anthropic accepts `auto`, `none`, `any`, `tool:<name>` |
| `maxTokens` | cap sent as `max_tokens` / `max_output_tokens`. Default is 8192 for short prompts and `min(output, 16384)` otherwise |
| `limits` | `rpm`, `rpd`, `tpm`, `tpd` rate/token budgets (0 disables a check). Also accepted on the provider as a default. Counters are kept in `data/usage.json` and shared by all shaman processes; when a budget is full, shaman reports how long to wait and switches to a fallback model instead of sending a call that will fail. `retry-after` / `x-ratelimit-reset-after` from a 429 is honoured, up to 30s |

When a provider has a `creditURL` (built in for OpenRouter), shaman reads the remaining budget before each request and
lowers `max_tokens` to what the prompt and output can actually afford. A 402 refreshes that budget once and retries with
the smaller cap; it never parses provider error prose.

A top-level `"context": {...}` sets the same knobs for every model, and `"reasoning_effort"` a default effort.
Thinking is kept across tool calls where the API needs it: signed Anthropic thinking blocks and encrypted
Responses reasoning items are sent back as they came.

Cloud platforms appear once their environment is set: Azure OpenAI (`AZURE_OPENAI_ENDPOINT`,
`AZURE_OPENAI_API_KEY`; model ids are deployment names), Google Vertex AI (`GOOGLE_CLOUD_PROJECT`, optional
`GOOGLE_CLOUD_LOCATION`, token from `gcloud auth print-access-token`) and Amazon Bedrock (`AWS_BEARER_TOKEN_BEDROCK`,
`AWS_REGION`). OpenAI itself uses the Responses API.

## Sandbox

`"sandbox": true` runs every `bash` command in an OS sandbox: it can read anything but write only inside the project
and the temp directory. `{"network": false}` also cuts network access; `{"writable": ["~/.cache"]}` adds paths.
Linux uses [bubblewrap](https://github.com/containers/bubblewrap) (`bwrap`), macOS `sandbox-exec`; Windows has no
sandbox yet. If it is on but unavailable, commands are refused, never run unsandboxed. Permission rules still apply
on top. `shaman doctor` shows the status.

## Hooks

Shell commands that run at points in the agent loop, for rules you want enforced every time rather than hoped for:

```jsonc
"hooks": {
  "PreToolUse":       [{ "matcher": "bash", "command": "./scripts/guard.sh" }],
  "PostToolUse":      [{ "matcher": "edit|write|multiedit", "command": "npx eslint --fix \"$SHAMAN_FILE\"", "timeout": 60 }],
  "UserPromptSubmit": [{ "command": "git status --short" }],
  "SessionStart":     [{ "command": "cat docs/STATUS.md" }],
  "Stop":             [{ "command": "make -s test >/dev/null 2>&1 || { echo 'tests are failing' >&2; exit 2; }" }],
  "Notification":     [{ "command": "notify-send shaman \"$(jq -r .message)\"" }],
  "PreCompact":       [{ "command": "echo 'keep the api version in the summary'" }],
  "SubagentStop":     [{ "command": "cat >> .shaman/subagents.jsonl" }],
  "SessionEnd":       [{ "command": "echo session finished >> .shaman/log" }]
}
```

| Event | When | Exit 2 (or `{"decision":"block","reason":...}` on stdout) |
|---|---|---|
| `PreToolUse` | before a tool runs | the call is refused; the reason goes to the model. On exit 0, JSON `additionalContext` is added to the tool's result |
| `PostToolUse` | after a tool runs | the reason is appended to the tool output for the model |
| `UserPromptSubmit` | before your message is sent | the message is rejected. On exit 0, stdout is added as context |
| `SessionStart` | first message of a session | stdout is added as context |
| `Stop` | when the agent is about to finish | it keeps working with the reason as feedback (at most 3 times per turn) |
| `Notification` | when shaman needs your permission | (ignored) |
| `PreCompact` | before the conversation is summarised | compaction is cancelled; stdout is added to the summary request |
| `SubagentStop` | when a synchronous or background subagent finishes | (ignored) |
| `SessionEnd` | when a runner finishes (includes usage totals) | (ignored) |

`matcher` is a case-insensitive regex over the tool name (empty or `*` matches all). Each command runs through the
shell in the project root with the event as JSON on stdin (`hook_event_name`, `session_id`, `cwd`, `tool_name`,
`tool_input`, `tool_response`, `prompt`, `last_assistant_message`) and `SHAMAN_PROJECT_DIR`, `SHAMAN_SESSION_ID`,
`SHAMAN_HOOK_EVENT`, `SHAMAN_TOOL` and `SHAMAN_FILE` set. Other exit codes are reported and ignored. The nested
`{"matcher", "hooks": [{"type": "command", "command"}]}` form is accepted too. A `UserPromptSubmit`, `SessionStart` or `PreToolUse` hook may print JSON instead of plain
text, as in Claude Code: `{"systemMessage": "shown to you", "hookSpecificOutput": {"additionalContext": "sent to the
model"}}`. `shaman --debug=tool` logs every hook
run; traces record stdin, stdout, stderr and exit codes.
