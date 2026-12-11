---
name: resolved-issues-workflow
description: "When an issues.md item is decided/implemented, move it to resolved_issues.md; issues.md keeps only the other owner's review checks"
metadata:
  node_type: memory
  type: feedback
  originSessionId: 188270e6-3808-41b1-b87e-02f0f0bcb5b9
  modified: 2026-10-29T06:40:15.158Z
---

When an item in discrepancies/issues.md is decided and implemented, move its original text plus the decision into discrepancies/resolved_issues.md (a "## Cn. Decided and implemented (date)" section and a header bullet). Leave in issues.md only the checks the other owner (e.g. Aaron) still has to do; if there are none, remove the item and drop it from the "By owner" list.

**Why:** Hazel rejected an in-place edit that marked C8 resolved inside issues.md — issues.md is meant to list open work only.

**How to apply:** Every time a discrepancy item is closed out (C8, C9, ...).
