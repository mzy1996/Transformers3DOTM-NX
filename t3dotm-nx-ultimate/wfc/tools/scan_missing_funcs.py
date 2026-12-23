import re
import sys

root = r'J:\XBOX360 port\Transformers Dark of the Moon'
image_path = root + r'\t3dotm-nx\out\renut_image.bin'
init_path = root + r'\t3dotm-wfc\generated\t3dotm_init.cpp'

img = open(image_path, 'rb').read()
text = open(init_path, 'r', encoding='utf-8', errors='ignore').read()
reg = set(int(x, 16) for x in re.findall(r'\{\s*0x([0-9A-Fa-f]{8})\s*,', text))
base = 0x82000000

cands = {}
for i in range(0, len(img) - 4, 4):
    v = int.from_bytes(img[i:i + 4], 'big')
    if 0x82500000 <= v < 0x83823B5C and v not in reg:
        cands[v] = cands.get(v, 0) + 1

print('unique unregistered code pointers in image data:', len(cands))

hc = []
for a in sorted(cands):
    off = a - base
    if off < 0 or off + 16 > len(img):
        continue
    ins = [int.from_bytes(img[off + 4 * k:off + 4 * k + 4], 'big') for k in range(4)]
    if ins[0] == 0x4e800020:
        hc.append((a, 'blr', cands[a]))
        continue
    if (ins[0] >> 16 == 0x8163 and ins[0] & 0xffff == 0 and ins[1] >> 16 == 0x814b
            and ins[2] == 0x7d4903a6 and ins[3] == 0x4e800420):
        hc.append((a, 'vthunk_%x' % (ins[1] & 0xffff), cands[a]))

print('high-confidence missing:', len(hc))
for a, k, n in hc[:200]:
    print('%08X %s refs=%d' % (a, k, n))
