# Security guidance pack

Opt-in Semgrep feedback after edits. Install Semgrep yourself, then add the
hook to your project/user config:

```jsonc
{
  "hooks": {
    "PostToolUse": [{
      "matcher": "edit|write|multiedit|apply_patch",
      "command": "python3 /absolute/path/to/shaman-cli/packs/security-guidance/semgrep_hook.py",
      "timeout": 120
    }]
  }
}
```

The script is a no-op when Semgrep is not installed or the edited file is
not a recognised code file. Findings are fed back to the model as tool
output for the next step. Treat this as guidance, not a security boundary:
run your normal SAST/CI gates before merging.
