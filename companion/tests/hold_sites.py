"""Verify the opt-in enemy branch against the exact supported game build."""
from pathlib import Path
import ast
import hashlib
import re
import sys
from capstone import Cs, CS_ARCH_X86, CS_MODE_64

pe = Path(sys.argv[1]).read_bytes()
if not __debug__ or hashlib.sha256(pe).hexdigest() != '09854c2d45d9a72e66357e72f50cee379bb2eafe35b3d64e5e88f4eddc8613fa':
    sys.exit('Expected unmodified Steam 26534214 with assertions enabled')
source = (Path(__file__).parent.parent / 'core/src/enemy_hold.blood').read_text()
site = int(re.search(r'HOLD_SITE: u64 = (0x[0-9a-f]+)', source)[1], 16)
signature = bytes(ast.literal_eval(re.search(r'HOLD_ORIGINAL: .*? = (\[.*\])', source)[1]))
checks = [(int(addr, 16), ast.literal_eval(value)) for addr, value in
          re.findall(r'matches_code\(image, size, (0x[0-9a-f]+), (b".*?")\)', source)]
assert len(checks) == 6 and site == 0x4a0478
for addr, expected in checks + [(site, signature)]:
    assert pe[addr-0xc00:addr-0xc00+len(expected)] == expected, hex(addr)

md = Cs(CS_ARCH_X86, CS_MODE_64)
md.detail = True
ops = {ins.address: ins for ins in md.disasm(pe[0x4a0310-0xc00:0x4a04cb-0xc00], 0x4a0310)}
assert ops[0x4a03cd].op_str == 'ebx, 0x20000'
assert ops[0x4a03d3].mnemonic == 'je' and ops[0x4a03d3].operands[0].imm == site
for addr, target in [(site, 0x1029b10), (site+12, 0x1029bbc)]:
    ins = ops[addr]
    assert ins.mnemonic == 'test' and ins.size == 10 and ins.operands[1].imm == 1 << 29
    assert ins.address + ins.size + ins.operands[0].mem.disp == target
assert ops[site+10].mnemonic == 'jne' and ops[site+10].operands[0].imm == 0x4a0415
assert ops[0x4a0415].op_str == 'eax, 1' and ops[0x4a041a].op_str == 'dword ptr [rdi + 0x69c], eax'
assert ops[0x4a0422].operands[0].imm == 0x4a0323
print('Seven enemy hold guards, category, two flag sources and native stop branch match')
