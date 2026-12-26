import { execFileSync } from "node:child_process"
import { homedir } from "node:os"
import { join } from "node:path"
import type { ExtensionAPI } from "@earendil-works/pi-coding-agent"

export default function devbench(pi: ExtensionAPI) {
  pi.on("tool_call", async (event, ctx) => {
    if (event.toolName !== "bash") return
    const input = JSON.stringify({ cwd: ctx.cwd, tool_input: event.input })
    const script = join(homedir(), ".local/lib/nier-devbench/guard.py")
    const result = execFileSync("/usr/bin/python3", ["-I", "-B", script], { input, encoding: "utf8", timeout: 5000 })
    if (result.trim()) return { block: true, reason: JSON.parse(result).hookSpecificOutput.permissionDecisionReason }
  })
}
