# NieR agent integration

The [policy](policy.md) is scoped to NieR renderer work. Build DevBench from the
main local checkout before installing. The installer expects the main executable at
`$HOME/Projects/nier-devbench/bin/devbench`. Run from that checkout and set
`SCRATCH` to the directory containing the nested `nvr23` renderer.

```bash
./agents/install-policy.py --scratch "$SCRATCH" --renderer "$HOME/Projects/nier-vulkan-renderer"
./agents/install-guards.py
python3 -B agents/test_guard.py
```

The first installer updates the marked policy block in the shared Omarchy instructions,
the two project roots and the scratch workspace. Existing harness-specific instructions
stay in place. The second installs the local command guard and enables the renderer
entry checks through `~/.local/state/nier-devbench/agent-policy`.
The first versions of edited personal files are backed up under
`~/.local/state/nier-devbench/instructions-backup/`. Both installers can be rerun.

- Review the new [Codex hooks](https://developers.openai.com/codex/hooks/) with
  `/hooks` in Codex. Codex skips untrusted entries. Reopen existing sessions after
  enabling the hooks. The [Claude Code hooks](https://code.claude.com/docs/en/hooks)
  use the same local handler. Both configurations request a shell check before
  execution and a check for missing or invalid evidence on explicit success claims
  at agent and subagent completion.
- The OpenCode plugin and Pi extension check shell calls. Other harnesses receive
  the instruction file where supported. The renderer checkout independently checks
  common script entry points for an agent process and an approved DevBench ancestor.
  A normal human terminal can still use the standalone renderer workflow.
- On delegation, provide the renderer directory in the child's own checkout. Ask for
  the DevBench command, revision, changes, exit status, candidate or result path and
  evidence link. Verify the child's evidence with the expected command and source
  before merging or accepting results. If the branch changes, repeat validation.
- A missing DevBench operation is a capability gap. Keep direct script execution
  inside DevBench. For an explicit user exception, identify the manual result as
  unverified. A copied candidate must still be rebuilt for a verified session.

These are checks against accidental bypass. Shell parsing and completion checks
are best effort. The handler never executes shell text or reads a transcript.
The content-addressed records detect edits and stale results. They are local files
owned by the same user as the agent. Protection against a malicious process with
unrestricted shell access requires an independently controlled execution service
and trusted storage.
