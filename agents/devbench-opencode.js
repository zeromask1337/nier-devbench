import { execFileSync } from "node:child_process"
import { homedir } from "node:os"
import { join } from "node:path"

export const DevBench = async ({ directory }) => ({
  "tool.execute.before": async (event, output) => {
    if (event.tool !== "bash" && event.tool !== "shell") return
    const input = JSON.stringify({ cwd: directory, tool_input: output.args })
    const script = join(homedir(), ".local/lib/nier-devbench/guard.py")
    const result = execFileSync("/usr/bin/python3", ["-I", "-B", script], { input, encoding: "utf8", timeout: 5000 })
    if (result.trim()) throw new Error(JSON.parse(result).hookSpecificOutput.permissionDecisionReason)
  },
})
