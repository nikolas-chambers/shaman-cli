# Meko with shaman

Shaman connects to Meko through its generic MCP client and treats Meko as an
optional shared-memory context provider. Meko itself stays hosted (or runs
from your own Meko deployment); this example packages only the shaman-side
setup, guidance, and demo steps.

## Setup

1. Create or choose a datapack in Meko.
2. Create an API key under **Settings > API Keys** and export it for your shell:

   ```sh
   export MEKO_API_KEY='mko_tkn_...'
   ```

3. Print or write the shaman config snippet:

   ```sh
   shaman mcp add meko --write
   ```

   Without `--write`, the command only prints the JSON snippet. With
   `--write`, it first verifies the endpoint, selects the sole visible
   datapack when there is one (or prompts / accepts `--datapack <id-or-name>`
   when there are several), merges `mcp.meko` and a `memoryProviders` entry
   into your user config (`~/.config/shaman/shaman.json`, or
   `config/shaman.json` in portable mode), backs up any existing file to
   `shaman.json.bak`, and reports the tool/datapack counts it can see.
   `shaman mcp remove meko --write` removes that setup again.

   Use `--datapack <id-or-name>` to pin a datapack, `--no-capture` to disable
   automatic conversation capture, and `--no-retrieve` to disable pre-turn
   retrieval.

4. Restart shaman if it was already running.

Equivalent manual config:

```jsonc
{
  "mcp": {
    "meko": {
      "url": "https://mcp.mekodata.ai/mcp",
      "headers": {
        "Authorization": "Bearer {env:MEKO_API_KEY}",
        "User-Agent": "meko-mcp-installer/1.0"
      }
    }
  },
  "memoryProviders": [
    { "server": "meko", "datapackId": "", "agentId": "shaman", "retrieve": true, "capture": true, "tokenBudget": 4000 }
  ]
}
```

## Local Meko

Meko also runs on your own machine (`meko start`; MCP at `http://127.0.0.1:7777/mcp`).
Its token comes from `meko token`:

```sh
export MEKO_API_KEY="$(meko token)"
shaman mcp add meko http://127.0.0.1:7777/mcp --write --datapack <id-or-name>
shaman mcp status
```

Local Meko has no `track_token_usage`, self-learning or sharing tools; shaman skips what a
server lacks.

## What shaman does automatically

- Before each top-level turn, it calls the provider's
  `conversation_create` (deduplicated by shaman session id) and
  `context_search`, then injects bounded results as untrusted
  `<shared-memory>` data. Current repository files and the user's current
  request win on conflicts.
- After a successful top-level turn, it records the user/assistant exchange
  with `conversation_add_message` and best-effort `track_token_usage`; Meko
  extracts durable memories from saved turns. Explicit local `memory add`
  calls also write the same fact to configured providers, and
  `memory action=search` queries them directly.
- Explicit `deny` permission rules for the MCP tools suppress automatic
  calls. Provider failures are logged and never block the turn.
- The bundled `shared-memory` skill teaches the model when to search
  explicitly and what is safe to save.

Local `.shaman/MEMORY.md` remains available offline and is not replaced.

## Two-agent demo (ContextCon coding theme)

1. Use the same datapack in shaman and one official Meko client such as
   OpenCode: `npx @yugabytedb/meko-mcp@latest --client opencode`.
2. Seed one decision in shaman, for example:
   “Deployments must use pnpm and run the ctest suite before release.”
3. Start a fresh session in the other agent and ask it to plan the release
   step without repeating the decision.
4. Show the retrieved Meko context/trace and the second agent applying the
   decision.
5. Compare against a run with Meko disabled or with a fresh datapack:
   repeated prompts, rule violations, tokens, latency, and steps.

Record the datapack id (or “default”), models used, prompts, and token counts
in your project notes so the comparison is reproducible.
