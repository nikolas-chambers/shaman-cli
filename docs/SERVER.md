# HTTP API

`shaman serve [--port 4096] [--host 127.0.0.1] [--token T] [--yolo]` serves the web UI at `/` and this API.

`shaman serve --pair` (or `shaman web --pair`) listens on your local network with a random token and prints a QR code:
scan it with a phone on the same Wi-Fi to open the full web UI there. `--pair=app` encodes a `shaman://connect` link
for the Shaman Android app instead. Anyone with the link can use shaman on that machine, so keep it private and stop
the server when you are done.
With `--token`, API calls need `Authorization: Bearer T`. For non-loopback hosts shaman generates a run token
when none is given (pass `--no-token` only for trusted/private networks). Without a token, only loopback `Host`
headers are served, which blocks DNS rebinding. Traffic is plain HTTP: on untrusted networks, reach the server over
a VPN such as Tailscale or an SSH tunnel. `shaman web` does the same on a free port and opens a
browser; `shaman-desktop` embeds it in a native window.

| Method | Path | |
|---|---|---|
| GET | `/health` | `{"version"}` |
| GET | `/info` | `{"version", "project", "default_model"}` |
| GET | `/models`, `/agents`, `/commands`, `/config` | models include `context`, `free`, `vision`; `/config` is secret-redacted |
| GET / POST | `/session` | list / create (`{"agent"?, "model"?}`) |
| GET / DELETE | `/session/:id` | GET includes `busy` (a turn is running); delete returns `409` while busy |
| GET | `/session/:id/message` | full message log |
| POST | `/session/:id/message` | `{"text", "model"?, "agent"?, "files"?, "goal"?, "mode"?, "effort"?}` → SSE stream; `{"command", "arguments"}` runs a custom command or MCP prompt. `mode`: default, acceptEdits, yolo; `effort`: low, medium, high, off, or "" for the model's default |
| POST | `/session/:id/abort`, `/undo`, `/compact` | |
| POST | `/session/:id/title` | `{"title"}` rename |
| GET | `/session/:id/turns` | user messages you can go back to: `[{"turn", "text"}]` |
| POST | `/session/:id/revert` | `{"turn"}` drop that message and everything after it, restore files; returns its `text` |
| POST | `/session/:id/fork` | `{"turn"?}` copy the session up to that message (all of it by default) into a new one |
| GET | `/session/:id/share` | self-contained HTML page of the conversation |
| POST | `/upload?name=f.png` | raw body; saved under the data dir, returns `{"path", "name", "bytes"}` to pass in `files` |
| POST | `/permission/:id` | `{"reply": "once" \| "always" \| "reject"}` |
| POST | `/question/:id` | `{"answer": "..."}` (empty = skip) |
| GET | `/event` | SSE stream of every session's events |

A turn keeps running if its client disconnects: to resume, subscribe to `/event`, then check `busy` on
`/session/:id` (if false, the turn ended; reload `/session/:id/message`). Streams send a `: ping` comment every 15 s while a turn runs. Idle connections close after 60 s, and
at most 256 connections are served at once (the rest get `503`). Stream events (each `data:` is JSON with a `session` field): `text`, `reasoning`, `tool_start`, `tool_end` (with a
unified `diff` for file edits and `images` the tool produced or read), `step`,
`notice`, `permission` (answer via `/permission/:id`), `question` (`{id, question, options, multiple}`, answer via
`/question/:id`), `done` (with the session's `agent` and `mode`, which plan approval can change), `error`.

```sh
id=$(curl -s -X POST localhost:4096/session -d '{}' | jq -r .id)
curl -N -X POST localhost:4096/session/$id/message -d '{"text":"list the TODOs"}'
shaman run --attach http://localhost:4096 "same thing from another terminal"
```

Clients: [sdk/python/shaman_client.py](../sdk/python/shaman_client.py), [sdk/typescript/client.ts](../sdk/typescript/client.ts).
