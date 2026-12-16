---
name: plan-and-verify
description: Plan first, reproduce the problem, implement in small verified steps, and finish only with evidence from tests, lint, type checks, or a focused reproduction. Use for multi-step features, risky fixes, migrations, and delegated subagent work.
---
# Plan and verify

Borrow the discipline of test-driven, subagent-reviewed workflows without flooding the main conversation.

## 1. Frame the work

- Restate the observable outcome, constraints, and non-goals.
- Inspect the relevant code path and existing tests before proposing changes.
- If requirements are ambiguous and the wrong guess would be expensive, ask one focused question or use plan mode.

## 2. Make a short execution plan

Write concrete steps with the verification for each step:

1. Reproduce or characterise the current behaviour.
2. Add or update the narrowest test that proves the target behaviour.
3. Implement the smallest change that satisfies it.
4. Run the targeted checks, then the broader suite.
5. Review the diff for unrelated changes.

Keep the plan in the reply or `/goal` objective when the task is long-running.

## 3. Delegate only where it helps

Use subagents for independent exploration, test-gap review, security review, or verification. Give each subagent a bounded question and require file/line evidence. Keep implementation in one owner unless the work is cleanly separable by file; parallel edits to the same files create merge risk.

## 4. Debug systematically

- Reproduce first; do not guess-fix from a symptom alone.
- Reduce to the smallest failing input or test.
- Form one hypothesis at a time and test it.
- After two failed fixes, stop and re-examine assumptions/architecture instead of stacking patches.

## 5. Verify before claiming done

A task is not complete because code was written. Provide evidence:

- exact commands run and results;
- tests added or updated;
- lint/type-check output where relevant;
- remaining risks or unverified areas.

If a check cannot run, say why and what would run it. Never report success from partially read output.
