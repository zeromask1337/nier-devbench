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
assert depth[0x25626a] == ("mov", "rax, qword ptr [rdx + 0x48]")
assert depth[0x25626e] == ("lea", "rdx, [rsp + 0x78]")
assert depth[0x256284] == ("mov", "rcx, qword ptr [rax + 8]")
assert depth[0x25628e] == ("mov", "rcx, qword ptr [rbx + 0x80]")
assert depth[0x256295] == ("lea", "rdx, [rsp + 0x60]")
assert depth[0x2562a7] == ("mov", "rax, qword ptr [rsp + 0x60]")
assert list(depth.items())[-9:] == [
    (0x2562d4, ("lea", "eax, [rdi + 1]")), (0x2562d7, ("mov", "rdi, qword ptr [rsp + 0x68]")),
    (0x2562dc, ("add", "rsp, 0x50")), (0x2562e0, ("pop", "rbx")), (0x2562e1, ("ret", "")),
    (0x2562e2, ("xor", "eax, eax")), (0x2562e4, ("add", "rsp, 0x50")),
    (0x2562e8, ("pop", "rbx")), (0x2562e9, ("ret", ""))]


def rip_target(addr):
    insn = next(md.disasm(code(addr, 15), addr))
    assert insn.mnemonic == "lea" and "[rip " in insn.op_str
    return addr + insn.size + struct.unpack("<i", insn.bytes[-4:])[0]


# Track the actual callback, wrapper, DSV binding, construction and teardown
# separately from the four runtime guards. Other virtual dispatches can use
# the same slot number. Only the direct rel32 scan claims exhaustive coverage.
direct = {0x244140: [], 0x256250: []}
for match in re.finditer(rb"[\xe8\xe9]", text[:-4]):
    i = match.start()
    target = start + i + 5 + struct.unpack_from("<i", text, i + 1)[0]
    if target in direct:
        direct[target].append(start + i)
assert direct == {0x244140: [0x77f40a], 0x256250: []}
registration = disasm(0x786860, 0x786a9e)
assert rip_target(0x7868a7) == 0x77f350 and registration[0x7868a7][1].startswith("r12, ")
for store, site in [(0x786971, 0x786982), (0x786a88, 0x786a99)]:
    assert registration[store] == ("mov", "qword ptr [rsp + 0x28], r12")
    assert registration[site] == ("call", "0x24e950")
caller = disasm(0x77f350, 0x77f4ee)
assert rip_target(0x77f383) == 0x10bfa20 and rip_target(0x77f3d8) == 0x10bf9f0
assert caller[0x77f3df] == ("mov", "qword ptr [rsp + 0xe0], rax")
assert caller[0x77f3ff] == ("call", "0x243c90") and caller[0x77f404] == ("mov", "rdx, rsi")
assert caller[0x77f40a] == ("call", "0x244140") and caller[0x77f40f] == ("mov", "r8d, 1")
wrapper = disasm(0x244140, 0x244182)
assert wrapper[0x24414f] == ("mov", "rdx, qword ptr [rdx]")
assert wrapper[0x244157] == ("mov", "rcx, qword ptr [rcx + 0x20]")
assert [(a, op) for a, (m, op) in wrapper.items() if m in ("call", "jmp")] == [
    (0x244167, "qword ptr [rax + 0x98]")]
assert wrapper[0x24416d] == ("test", "eax, eax") and wrapper[0x244171] == ("mov", "eax, 1")
prepare = disasm(0x243aa0, 0x243c90)
assert prepare[0x243b9f] == ("mov", "rax, qword ptr [r8 + 0x40]")
assert prepare[0x243ba8] == ("mov", "rax, qword ptr [rax]")
assert prepare[0x243bab] == ("mov", "qword ptr [rbx + 0x40], rax")
apply = disasm(0x243c90, 0x243d11)
assert apply[0x243ce2] == ("call", "0x243aa0") and apply[0x243d0b] == ("call", "qword ptr [rax + 0x80]")
for slot, target in [(0xdb1798 + 0x80, 0x255df0), (0xdb1798 + 0x98, 0x256250),
                     (0xdb14a0 + 0x50, 0x25cf80), (0xdb1e68, 0x252190)]:
    assert struct.unpack_from("<Q", literals, slot - ro)[0] == base + target
bind = disasm(0x255df0, 0x256010)
assert bind[0x255f14] == ("mov", "rax, qword ptr [r14 + 0x40]")
assert bind[0x255f33] == ("mov", "rax, qword ptr [rax + 0x48]")
assert bind[0x255f37] == ("mov", "r15, qword ptr [rax + 8]")
assert bind[0x255f3b] == ("mov", "qword ptr [rsi + 0x80], r15")
assert bind[0x255fea] == ("call", "qword ptr [rax + 0x108]")

# The texture and view references in each persistent surface pair predate
# every copy. Teardown performs a single Release of each stored member.
for create, teardown, surface in [(0x772853, 0x7687b2, 0x10bf9f0), (0x7728a3, 0x7687d6, 0x10bfa20)]:
    assert rip_target(create) == rip_target(teardown) == surface
    assert disasm(teardown, teardown + 12)[teardown + 7] == ("call", "0x247c20")
init = disasm(0x772853, 0x7728af)
assert init[0x772862] == init[0x7728aa] == ("call", "0x24c440")
assert disasm(0x24c440, 0x24c51e)[0x24c519] == ("call", "0x24ab90")
assert disasm(0x24ab90, 0x24ac97)[0x24ac3e] == ("call", "0x253510")
assert disasm(0x253510, 0x2535e1)[0x253569] == ("call", "qword ptr [rax + 0x50]")
assert disasm(0x25cf80, 0x25cf8c)[0x25cf87] == ("jmp", "0x2590e0")
factory = disasm(0x2590e0, 0x259279)
assert factory[0x2591d6] == ("mov", "r9, rdi") and factory[0x2591e5] == ("call", "qword ptr [rax + 0x28]")
assert factory[0x259233] == ("lea", "r9, [rdi + 8]") and factory[0x259245] == ("call", "qword ptr [r10 + 0x50]")
assert factory[0x259269] == ("mov", "qword ptr [rsi + 0x48], rdi")
assert disasm(0x247c20, 0x247c5d)[0x247c3f] == ("call", "qword ptr [rax]")
assert disasm(0x252190, 0x25227e)[0x2521c7] == ("call", "0x252280")
destroy = disasm(0x252280, 0x2522cf)
assert destroy[0x252292] == ("mov", "rcx, qword ptr [rcx]")
assert destroy[0x2522a1] == ("mov", "rcx, qword ptr [rbx + 8]")
assert [a for a, pair in destroy.items() if pair == ("call", "qword ptr [rax + 0x10]")] == [0x25229d, 0x2522ad]
color = disasm(0x256010, 0x2561bd)
assert color[0x256186] == color[0x256196] == ("call", "qword ptr [rdx + 0x10]")
print(f"{len(guards)} runtime byte guards and RT/DDS/depth call paths verified on {EXPECTED}")
