# Feature comparison: shaman vs Claude Code, Codex CLI, OpenCode

Sources: [Claude Code overview](https://code.claude.com/docs/en/overview), [Claude fullscreen/scrolling](https://code.claude.com/docs/en/fullscreen), [Codex CLI features](https://developers.openai.com/codex/cli/features), [Codex config](https://developers.openai.com/codex/configuration), [OpenCode TUI](https://opencode.ai/docs/cli/tui/), [OpenCode settings](https://opencode.ai/docs/cli/config/), [OpenCode agents](https://opencode.ai/docs/agents/), [OpenCode commands](https://opencode.ai/docs/commands/), [OpenCode API](https://opencode.ai/docs/server/).

| Area | shaman | Claude Code | Codex CLI | OpenCode | Gap |
|---|---|---|---|---|---|
| Surfaces | CLI, web, desktop, ACP, VS Code, Python/TS SDK | CLI, VS Code, JetBrains, desktop, web, mobile, remote control, teleport, cloud, Agent SDK, Slack/CI | CLI, desktop, mobile, web, IDE, cloud, SDK/app-server | CLI, desktop, web/pair, API | No JetBrains plugin, native mobile, cloud/teleport/remote control, channels, Agent SDK equivalent |
| Providers/models | Strongest: 20+ providers, custom OpenAI/Responses/Anthropic endpoints, free fallback, per-model config, credit preflight, model variants (`model#variant`) | Mostly Anthropic, third-party via base URL | OpenAI/ChatGPT centric | Many providers + Zen | Missing routing preferences, batch/flex, embeddings, audio/video |
| Prompt economics | Stable prefix, `deferTools` + `tool_search`, Anthropic cache blocks, Responses `prompt_cache_key`, short-prompt cap | Mature prefix caching, diagnostics, flat-memory fullscreen renderer | Prompt caching, fast mode, token counting | Caching on allowlisted routes only | No exact tokenizer, cache diagnostics, predicted outputs, programmatic tool calling |
| TUI scrolling | Wheel + finger drag, PgUp/PgDn, Ctrl+Home/End, scroll speed/accel/invert config, scrollbar, `scroll:*` keybind actions, status `↑N` | Wheel, PgUp/PgDn, Ctrl+Home/End, scroll-speed setting/dialog, acceleration, scrollbar, jump-to-bottom button, rebindable scroll actions, terminal-bug detection | Wheel/trackpad split settings, invert, alternate-screen modes, scroll-speed panel, Ctrl+T transcript overlay | `mouse`, `scroll.speed`, `scroll.acceleration`, session scrollbar, submit-scroll behavior | No transcript overlay, terminal-bug detection, jump-to-bottom button |
| Mouse/touch | Drag-to-scroll added; click/hover not handled | Click-to-position, click-to-expand, URL click, copy via Shift+drag, separate click-disable flag | Mouse-capture handling maturing | Wheel routing by pointer position; known issues with MobaXterm/iTerm | No click-to-expand/URL click, no click-vs-scroll granular toggle |
| Tools | 28 builtins incl. LSP, symbols index, web, batch, background bash/subagents | Apply patch, Bash, web, Agent SDK, Chrome browser, computer use, workflows | Apply patch, shell, browser, web search, image gen, computer use | File/shell/web/LSP-like tooling + plugin tools | No browser/computer use, code interpreter, image generation, true async/programmatic tool calling |
| Agents | build/plan/explore/general + custom MD, `all` mode, hidden/color/disabled, step caps | Subagents, parallel agents, background agent view, Agent SDK | Subagents, AGENTS.md, rules | primary/subagent/all modes, hidden/color/disabled agents, `steps`, model variants, ordered permissions | Missing model variants UI parity, background result streaming, depth budgets |
| Skills/commands | 35 built-in skills, custom commands with `$ARGUMENTS`/`$1..$9`, shell blocks, `agent/model/subagent` frontmatter | Skills, CLAUDE.md + auto memory, hooks | Skills + plugin marketplace | Markdown/JSON commands with `$ARGUMENTS`, shell blocks, agent/model/subagent frontmatter | Missing richer command args/GUI discovery |
| Hooks | 9 events after this work | Broader hook surface, plugin marketplace | Hooks + plugins + security scanner | Plugin HTTP surface | No marketplace, no plugin GUI, no dedicated security scanner |
| Sessions | JSONL, export/import/share/fork/revert/redo/search/stats, archive/unarchive, sanitized export | Cross-surface teleport, auto memory, remote control | Resume/search chats, git checkpoints, cloud handoff | Tabs, redo, session move, archive, sanitized export, cursor pagination, synthetic messages | No cross-project move, synthetic messages, cursor pagination, cross-device resume |
| Security/sandbox | Modes, rules, Linux/macOS sandbox, secret redaction, symlink hardening | Sandboxing, approvals, plugin vetting | Sandboxing profiles, Windows sandbox, auto-review, security CLI/plugin | Ordered permission rules, external-directory approvals | No Windows/Android OS sandbox, auto-review, security scanning |
| Server/API | HTTP server + web UI, SSE, ACP, MCP serve | Agent SDK, app-server | App server, SDK | 195 API operations, RPC, persistent PTY, voice, plugin GUI | Much smaller API surface; no persistent PTY/voice/RPC/plugin GUI |
| Quality | Unit tests + local e2e checks; no live contract CI | Large docs/test surface, feature maturity labels | Feature maturity docs, extensive CI | Rapid v2 with documented migrations | No CI provider contract tests, sanitizers, fuzzers, or conformance suite |

## Highest-impact gaps

1. Scrolling UX parity: scrollbar, speed/acceleration/invert, Ctrl+Home/End, scroll-action keybinds, transcript overlay.
2. Session state: redo, archive/move, sanitized export, cross-device resume.
3. Agent config: variants (`#high`), modes (`all`), hidden/color/disabled, step caps, ordered permission rules.
4. Command templates: `$ARGUMENTS`, `$1`, shell blocks, agent/model/subagent frontmatter.
5. Surfaces: JetBrains, mobile/remote control/cloud handoff.
6. Tooling: browser/computer use, image generation, programmatic/async tool calling.
7. Quality: provider contract tests in CI and sanitizer/fuzz coverage.

Net: shaman is strongest on provider portability, cost/credit control, and one-binary distribution, but behind on TUI ergonomics, session lifecycle, extensibility ecosystem, and managed/cloud surfaces.
