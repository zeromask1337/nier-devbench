#!/usr/bin/env python3
"""Check shell calls and final NieR validation claims. Never run shell input."""
from pathlib import Path
import json
import os
import re
import shlex
import subprocess
import sys

HOME = Path.home()
DB = HOME / "Projects/nier-devbench/bin/devbench"
EVIDENCE = HOME / ".local/state/nier-devbench/evidence"
HINT = (f"Use {DB} for NieR renderer work. Run test-nvr --src <renderer> or "
        "build-nvr --src <renderer> --name <fresh-name> [--dxvk]. Use session, sweep, "
        "abba, discover, vvl, analyze, compare, diff or report for measurements. "
        "Report a missing DevBench capability instead of bypassing it.")
INTERPRETER = re.compile(r"(?:ba|da|z|k)?sh|python(?:[23](?:\.\d+)?)?|pypy3?")
WRAPPERS = {"command", "exec", "time", "env", "nohup", "nice", "ionice", "stdbuf", "xargs",
            "source", ".", "timeout", "setsid", "sudo", "builtin"}
BINDING = re.compile(r"([a-zA-Z_]\w*)=(.*)", re.S)
RUNTIME = re.compile(r"(?i)(?:^|/)NieRAutomata\.exe$|^steam://(?:run|rungameid)/524220(?:/|$)")


def renderer(path):
    return (path / "bridge/build-layer.sh").is_file() and (path / "tests/run.sh").is_file()


def scope(path):
    return any(renderer(p) or renderer(p / "nvr23") or (p / "src/nvr_ops.blood").is_file()
               for p in (path, *path.parents) if p != HOME and p != Path("/"))


def script(path):
    if path.suffix not in (".sh", ".py"):
        return False
    if path.name in {"run.sh", "setup-highfps.sh"} and (
            path.is_relative_to(HOME / ".local/share/nier-vulkan-2.1")
            or path.is_relative_to(EVIDENCE.parent / "builds")
            or path.is_relative_to(EVIDENCE.parent / "sessions")):
        return True
    for root in list(path.parents)[:4]:
        if renderer(root):
            rel = path.relative_to(root)
            return str(rel) in {"build.sh", "run.sh"} or rel.parts[0] in {"bridge", "tests", "tools", "lab"}
    return False


def split_commands(command):
    # Parse shell words, never expand a substitution or execute any of the input.
    lex = shlex.shlex(command, posix=True, punctuation_chars=";&|()\n")
    lex.whitespace = " \t\r"
    lex.whitespace_split = True
    args = []
    for token in lex:
        if token and all(c in ";&|()\n" for c in token):
            if args:
                yield args
            args = []
        else:
            args.append(token)
    if args:
        yield args


def blocked(command, cwd, depth=0):
    if depth > 4:
        return False
    variables = {"HOME": str(HOME), "PWD": str(cwd)}

    def expand(word):
        return os.path.expanduser(re.sub(r"\$\{?(\w+)\}?", lambda m: variables.get(m[1], m[0]), word))

    try:
        for words in split_commands(command):
            while words:
                word = words.pop(0)
                if match := BINDING.fullmatch(word):
                    variables[match[1]] = expand(match[2])
                    continue
                exe = expand(word)
                name = Path(exe).name
                if name in WRAPPERS or name in {"if", "then", "do", "else", "!", "{", "while"}:
                    if name in {"timeout", "nice", "ionice", "xargs", "env", "stdbuf"}:
                        while words and (words[0].startswith("-") or re.fullmatch(r"\d+[smh]?", words[0])):
                            words.pop(0)
                    continue
                if name in {"cd", "pushd"} and words:
                    cwd = (cwd / expand(words[-1])).resolve()
                    variables["PWD"] = str(cwd)
                    break
                if INTERPRETER.fullmatch(name):
                    while words and words[0].startswith("-"):
                        flag = words.pop(0)
                        if flag.endswith("c") and words:
                            if "sh" in name and blocked(words[0], cwd, depth + 1):
                                return True
                            words = []
                            break
                    if not words:
                        break
                    exe = expand(words.pop(0))
                if name == "steam" and "-applaunch" in words and "524220" in words:
                    return True
                if name in {"steam", "xdg-open", "wine", "wine64", "proton", "gamescope"}:
                    if any(RUNTIME.search(expand(x)) for x in words):
                        return True
                if RUNTIME.search(exe) or script((cwd / exe).resolve()):
                    return True
                if name in {"g++", "gcc", "clang", "clang++", "c++", "glslc", "glslangValidator"}:
                    for arg in words:
                        src = cwd / expand(arg)
                        if src.suffix in {".cpp", ".c", ".frag", ".comp", ".vert"} and any(
                                renderer(parent) for parent in list(src.resolve().parents)[:5]):
                            return True
                break
    except (ValueError, RuntimeError, OSError):
        # Unsupported shell syntax is also covered by the renderer entry points.
        return False
    return False


def check_claim(text, cwd):
    # Only inspect explicit validation claims in NieR work. Never read a transcript.
    if not (scope(cwd) or re.search(r"(?i)\b(devbench|nier|nvr)\b", text)):
        return None
    ids = set(re.findall(r"(?i)(?:evidence[\s:/`*\[]+|/evidence/)([a-f0-9]{64})\b", text))
    claims = set()
    for line in text.lower().splitlines():
        if re.search(r"\b(pass(?:ed|es)?|succeeded|successful(?:ly)?|exit(?:ed)?(?: code| status)?\s+0|verified)\b", line):
            if not re.search(r"\b(?:unverified|failed|didn't|not|never|no)\b", line):
                claims.update(re.findall(r"\b(build-nvr|test-nvr|sweep|abba|vvl)\b", line))
                claims.update(re.findall(r"\bdevbench\s+(analyze|report|diff|compare|session)\b", line))
                if re.search(r"\b(?:renderer|nvr) (?:test suite|tests) (?:passed|succeeded)", line):
                    claims.add("test-nvr")
    verified = set()
    for receipt in ids:
        try:
            proof = json.loads((EVIDENCE / (receipt + ".json")).read_text())
            command = proof["argv"][0]
            args = [str(DB), "verify", receipt, "--command", command]
            if proof.get("source"):
                args.extend(["--src", proof["source"]["root"]])
            if proof.get("stage_path"):
                args.extend(["--build", Path(proof["stage_path"]).name])
            result = subprocess.run(args, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=15)
            if result.returncode:
                raise ValueError
            verified.add(command)
        except (OSError, KeyError, TypeError, IndexError, ValueError, subprocess.TimeoutExpired):
            return f"DevBench could not verify {receipt}. Recheck that result or identify it as unverified."
    if claims - verified:
        return ("Include the verified DevBench evidence ID for " + ", ".join(sorted(claims - verified)) +
                " as 'DevBench evidence <64 hex digits>' or a link to its evidence JSON. "
                "Report any unverified result explicitly instead of claiming success.")
    return None


def main():
    request = json.load(sys.stdin)
    event = request.get("hook_event_name", "PreToolUse")
    args = request.get("tool_input") or {}
    cwd = Path(args.get("workdir") or args.get("cwd") or request.get("cwd") or os.getcwd())
    if event in {"Stop", "SubagentStop"}:
        if request.get("stop_hook_active"):
            return
        reason = check_claim(request.get("last_assistant_message") or "", cwd)
        if reason:
            print(json.dumps({"decision": "block", "reason": reason}))
    elif event == "PreToolUse" and blocked(args.get("command", ""), cwd):
        print(json.dumps({"hookSpecificOutput": {"hookEventName": "PreToolUse",
                         "permissionDecision": "deny", "permissionDecisionReason": HINT}}))


if __name__ == "__main__":
    main()
