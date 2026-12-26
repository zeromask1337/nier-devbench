#!/usr/bin/env python3
"""Install the NieR-only rule without replacing personal instructions."""
import argparse
from pathlib import Path
import shutil
import subprocess

home = Path.home()
project = Path(__file__).resolve().parents[1]
policy = (project / "agents/policy.md").read_text().strip()
start = "<!-- nier-devbench policy -->"
end = "<!-- end nier-devbench policy -->"
block = f"{start}\n{policy}\n{end}\n"


def install(path):
    old = path.read_text() if path.exists() else ""
    if start in old or end in old:
        if old.count(start) != 1 or old.count(end) != 1 or old.index(start) >= old.index(end):
            raise ValueError(f"Check existing policy markers in {path}")
        content = old.split(start)[0] + block.rstrip() + old.split(end)[1]
    else:
        content = old + ("\n\n" if old else "") + block
    if old != content:
        if old:
            backup = home / ".local/state/nier-devbench/instructions-backup" / path.relative_to(home)
            backup.parent.mkdir(parents=True, exist_ok=True)
            if not backup.exists():
                shutil.copyfile(path, backup)
        path.write_text(content)
        print(f"Installed {path}")


parser = argparse.ArgumentParser()
parser.add_argument("--scratch", type=Path, required=True)
parser.add_argument("--renderer", type=Path, required=True)
args = parser.parse_args()
for root in (args.renderer, args.scratch / "nvr23"):
    if not (root / "bridge/build-layer.sh").is_file() or not (root / "tests/run.sh").is_file():
        parser.error(f"Missing renderer checkout in {root}")
shared = home / ".agents/AGENTS.md"
shared.parent.mkdir(exist_ok=True)
install(shared)
for root in (project, args.renderer.resolve(), args.scratch.resolve(), (args.scratch / "nvr23").resolve()):
    install(root / "AGENTS.md")
# Preserve existing dotfile links and harness-specific settings.
for name, rel in {"codex": ".codex/AGENTS.md", "claude": ".claude/CLAUDE.md",
                  "pi": ".pi/agent/AGENTS.md", "copilot": ".copilot/copilot-instructions.md",
                  "agy": ".gemini/config/AGENTS.md", "opencode": ".config/opencode/AGENTS.md",
                  "grok": ".grok/AGENTS.md", "qwen": ".qwen/AGENTS.md", "kilo": ".config/kilo/AGENTS.md",
                  None: ".gemini/GEMINI.md"}.items():
    path = home / rel
    if not path.parent.is_dir():
        continue
    if path.exists():
        if not path.samefile(shared):
            install(path)
    elif path.is_symlink():
        raise ValueError(f"Check dangling link at {path}")
    elif name and shutil.which("omarchy"):
        subprocess.run(["omarchy", "agent", "instructions", name], check=True)
    else:
        path.symlink_to(shared)
    assert block.strip() in path.read_text(), path
