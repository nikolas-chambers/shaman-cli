# Upstream / eval-only submodules

This directory is reserved for optional, evaluation-only upstream checkouts.
Nothing here is compiled into or shipped with the shaman binary.

Before adding a submodule, record here:

- upstream URL and licence;
- pinned commit;
- why shaman needs the code locally (benchmark, trajectory replay, adapter);
- how it will be updated or removed.

Suggested layout when needed:

```text
third_party/
  upstream/README.md      this file
  evals/
    mini-swe-agent/       optional eval harness submodule
  qrcodegen/              existing vendored runtime library
```

Runtime integrations should prefer vendor-hosted MCP endpoints or packages
managed by the user (see `packs/README.md`) over vendoring server code.
