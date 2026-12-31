#!/usr/bin/env python3
"""Read-only x64 call-site check. Requires Python capstone and the stock PE."""
import hashlib
import re
import struct
import sys
from pathlib import Path

from capstone import Cs, CS_ARCH_X86, CS_MODE_64

EXPECTED = "09854c2d45d9a72e66357e72f50cee379bb2eafe35b3d64e5e88f4eddc8613fa"
image = Path(sys.argv[1] if len(sys.argv) > 1 else "/tmp/nier-re/game/NieRAutomata.exe")
data = image.read_bytes()
if not __debug__ or hashlib.sha256(data).hexdigest() != EXPECTED:
    sys.exit("Run without -O and with the exact stock Steam PE " + EXPECTED)

pe, = struct.unpack_from("<I", data, 0x3C)
signature, arch, count, _, _, _, opt, _ = struct.unpack_from("<4sHHIIIHH", data, pe)
assert signature == b"PE\0\0" and arch == 0x8664
base, = struct.unpack_from("<Q", data, pe + 24 + 24)
sections = {}
for i in range(count):
    off = pe + 24 + opt + 40 * i
    name, length, rva, size, pos = struct.unpack_from("<8sIIII", data, off)
    sections[name.rstrip(b"\0")] = (rva, data[pos:pos + min(size, length)])
start, text = sections[b".text"]
ro, literals = sections[b".rdata"]
assert ro == 0xc1b000 and ro + len(literals) == 0xf036ae
md = Cs(CS_ARCH_X86, CS_MODE_64)


def code(addr, length):
    assert start <= addr <= start + len(text) - length
    return text[addr-start:addr-start+length]


def disasm(first, end):
    return {i.address: (i.mnemonic, i.op_str) for i in md.disasm(code(first, end-first), first)}


source = (Path(__file__).parent.parent / "core/src/rt_hooks.blood").read_text()
guards = re.findall(r'matches_code\(image, size, (0x[0-9a-f]+), b"([^"]+)"\)', source)
covered = set()
for offset, literal in guards:
    addr = int(offset, 16)
    expected = bytes.fromhex(literal.replace("\\x", ""))
    assert code(addr, len(expected)) == expected, offset
    covered.update(range(addr, addr + len(expected)))

# Check patched instructions and direct/tail callees independently of the guard table.
expected_sites = {0x7729d4: ("call", "0x774010"), 0x25cfa7: ("jmp", "0x259580"),
                  0x25a2af: ("call", "0x25bd90"), 0x2562cd: ("call", "qword ptr [r10 + 0x170]")}
patches = re.findall(r'RtPatch \{ rva: (0x\w+), len: (\d+), original: \[([^\]]+)\]', source)
assert len(patches) == 4 and [int(r, 16) for r, _, _ in patches] == list(expected_sites)
for offset, size, values in patches:
    addr, length = int(offset, 16), int(size)
    original = bytes(int(x, 0) for x in values.split(","))[:length]
    assert set(range(addr, addr + length)) <= covered and original == code(addr, length)
    insn, = md.disasm(original, addr)
    assert insn.size == length and (insn.mnemonic, insn.op_str) == expected_sites[addr]
    print(f"{addr:06x} {original.hex():14} {insn.mnemonic} {insn.op_str}")

for name, target in [("RT_SETUP", 0x774010), ("RT_FACTORY", 0x259580), ("DDS_FACTORY", 0x25bd90)]:
    assert f"const {name}: u64 = {target:#x}" in source and target in covered
for addr, target in [(0xdb1500, 0x25cfa0), (0xdb1830, 0x256250)]:
    assert struct.unpack_from("<Q", literals, addr - ro)[0] == base + target

setup = disasm(0x774010, 0x7758cd)
assert setup[0x774064] == ("call", "0x248270") and setup[0x77586d] == ("call", "0x248160")
assert disasm(0x248270, 0x248362)[0x248354] == ("call", "0x24ad30")
assert disasm(0x24ad30, 0x24af84)[0x24af23] == ("call", "0x253690")
assert disasm(0x253690, 0x253779)[0x2536e2] == ("call", "qword ptr [r10 + 0x60]")
rt = disasm(0x259580, 0x259a90)
dds = disasm(0x25bd90, 0x25c042)
assert disasm(0x259f53, 0x259f5f)[0x259f53] == ("cmp", "dword ptr [rax], 0x20534444")
for addr in (0x259775, 0x2597a7, 0x25bee1):
    assert addr in covered
    assert (rt if addr < 0x25bd90 else dds)[addr] == ("call", "qword ptr [rax + 0x28]")
assert rt[0x2597c0] == ("call", "qword ptr [rax + 8]")
assert 0x2595b4 in covered and rt[0x2595b4] == ("mov", "r13, rdx")
assert rt[0x25998c] == ("mov", "qword ptr [rbx], rax")
assert rt[0x259993] == ("mov", "qword ptr [rbx + 8], rax")
assert rt[0x25999d] == ("mov", "qword ptr [r13 + 0x60], rbx")
assert dds[0x25bf77] == ("mov", "qword ptr [r14], rax")
assert dds[0x25bfc5] == ("call", "qword ptr [rax + 0x20]")
assert dds[0x25be2a] == ("call", "qword ptr [rax + 0x30]")

# No other calls, tail transfers or releases on the path from GetResource
# to CopySubresourceRegion and return. RDX is dst, [rsp+30h] is src.
depth = disasm(0x256250, 0x2562ea)
assert set(range(0x256250, 0x2562ea)) <= covered
assert [addr for addr, (op, _) in depth.items() if op in ("call", "jmp")] == [0x25628b, 0x25629d, 0x2562cd]
assert depth[0x25628b] == depth[0x25629d] == ("call", "qword ptr [rax + 0x38]")
assert depth[0x2562af] == ("mov", "rdx, qword ptr [rsp + 0x78]")
assert depth[0x2562c0] == ("mov", "qword ptr [rsp + 0x30], rax")
print(f"{len(guards)} runtime byte guards and RT/DDS/depth call paths verified on {EXPECTED}")
