#!/usr/bin/env python3
"""Install or refresh the local guard. Keep existing hook definitions intact."""
import json
from pathlib import Path
import shlex
import shutil

home = Path.home()
src = Path(__file__).resolve().parent
state = home / ".local/state/nier-devbench"
target = home / ".local/lib/nier-devbench/guard.py"
db = home / "Projects/nier-devbench/bin/devbench"
command = f"/usr/bin/python3 -I -B {shlex.quote(str(target))}"


def update(path, content):
    if path.exists():
        if path.read_text() == content:
            return
        backup = state / "instructions-backup" / path.relative_to(home)
        if not backup.exists():
            backup.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, backup)
            backup.chmod(0o600)
    else:
        path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content)
    print(f"Installed {path}")


if not db.is_file():
    raise SystemExit(f"Build {db} first")
state.mkdir(mode=0o700, parents=True, exist_ok=True)
link = home / ".local/bin/devbench"
if not link.exists() and not link.is_symlink():
    link.parent.mkdir(parents=True, exist_ok=True)
    link.symlink_to(db)
update(target, (src / "guard.py").read_text())
update(state / "agent-policy", str(db) + "\n")
for rel in [".codex/hooks.json", ".claude/settings.json"]:
    path = home / rel
    if not path.parent.is_dir():
        continue
    config = json.loads(path.read_text()) if path.exists() else {}
    hooks = config.setdefault("hooks", {})
    for event in ("PreToolUse", "Stop", "SubagentStop"):
        groups = hooks.setdefault(event, [])
        if any(handler.get("command") == command for group in groups for handler in group.get("hooks", [])):
            continue
        group = {"hooks": [{"type": "command", "command": command, "timeout": 5 if event == "PreToolUse" else 45}]}
        if event == "PreToolUse":
            group["matcher"] = "^Bash$"
        groups.append(group)
    update(path, json.dumps(config, indent=2) + "\n")
for rel, file in [(".config/opencode/plugins/nier-devbench.js", "devbench-opencode.js"),
                  (".pi/agent/extensions/nier-devbench.ts", "devbench-pi.ts")]:
    path = home / rel
    if path.parent.is_dir():
        update(path, (src / file).read_text())
