import re

root = r'J:\XBOX360 port\Transformers Dark of the Moon'
img = open(root + r'\t3dotm-nx\out\renut_image.bin', 'rb').read()
text = open(root + r'\t3dotm-wfc\generated\t3dotm_init.cpp', 'r', encoding='utf-8', errors='ignore').read()
reg = sorted(int(x, 16) for x in re.findall(r'\{\s*0x([0-9A-Fa-f]{8})\s*,', text))
base = 0x82000000

def dec(a):
    off = a - base
    ins = [int.from_bytes(img[off + 4 * k:off + 4 * k + 4], 'big') for k in range(4)]
    if (ins[0] >> 16 == 0x8163 and ins[0] & 0xffff == 0 and ins[1] >> 16 == 0x814b
            and ins[2] == 0x7d4903a6 and ins[3] == 0x4e800420):
        return 'vthunk_%x' % (ins[1] & 0xffff)
    if ins[0] == 0x4e800020:
        return 'blr'
    return 'other %08X %08X %08X %08X' % tuple(ins)

lo, hi = 0x82E85800, 0x82E86000
rlo = [a for a in reg if a >= lo][0]
# walk registered functions in range; scan each gap to the next registered for thunk patterns
for i, a in enumerate(reg):
    if not (lo <= a <= hi):
        continue
    nxt = reg[i + 1] if i + 1 < len(reg) else a
    matches = []
    for b in range(a + 4, min(nxt, hi), 4):
        d = dec(b)
        if not d.startswith('other'):
            matches.append((b, d))
    print('%08X %-12s next=%08X' % (a, dec(a)[:24], nxt))
    for b, d in matches:
        print('    missing? %08X %s' % (b, d))
