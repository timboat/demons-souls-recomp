"""Right-to-left layout for the game's menu layout file (MENU/menu.drb), for the Arabic text.

  python drb_rtl.py IN.drb OUT.drb

The text engine aligns each line inside its Text shape's box by the shape's alignment byte (SHPR+0x16:
bit 0 = right, bit 1 = centre-x; found by static study of the EBOOT). Every left-aligned Text shape is aligned right in its
own box, unless it is a stat label (FMG 76), a name / sex / class label of the Status tab, or a value box overlaps it
on the same row (weights...). Those stay left-aligned, as the value is drawn inside the label's box and right-aligning the label would draw it over the value.
(Mirroring such rows was tried: the containers' coordinates do not give a safe mirror axis.)
A shape's box is s16 left, top, right, bottom at SHPR+0. Never write OUT into the game folder.
"""
import struct
import sys

import os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import drbparse  # noqa: E402

WINDOW = 12     # Text shapes this far apart in the file count as neighbours
# FMG 76 (menu common text) holds the stat / defence / resistance labels; their values are placed by other parts of
# the layout that this check cannot pair them with, so those labels stay left-aligned
KEEP_FMG = 76
# HUD names next to their item / magic slot (the box starts at the slot and runs far to the right): left-aligned,
# the text stays beside its slot (right-aligned it ended 200 px away from it)
# told by their box and by reading text set by code (type 2), not by their number in the file: every release has
# its own menu.drb
KEEP_BOXES = {(226, 483, 506, 505), (227, 649, 507, 671)}
# the Status tab's name, sex and class labels: each box is as wide as its whole row (left 12, right 336), and the value
# stands at the right end. The creation and profile screens read the same strings in narrower boxes, which are right
# as right-aligned, so the ids alone do not decide. The same boxes on the USA disc and in the Asia / Japan 1.04 update.
KEEP_ROW_FMG, KEEP_ROW_IDS, KEEP_ROW_SIDES = 77, (32000, 32001, 32002), (12, 336)
# the value-overlap check (off: in game it also kept titles and help lines left that were fine right-aligned)
CHECK_VALUES = False


def rect(d, o):
    return list(struct.unpack_from('>hhhh', d, o))


def vover(a, b):
    return min(a[3], b[3]) - max(a[1], b[1]) > 0.5 * min(a[3] - a[1], b[3] - b[1])


# literal (non-FMG) Text shapes the reviewers asked to translate: the literal -> (FMG id in menu.msgbnd, string id).
# The shape is switched to read that FMG string (apply_ar.py EXTRA adds it). Growing the STR section instead to hold
# the Arabic made the game stall at boot, so the file size stays the same. The European disc's menu.drb already reads
# that string (its text has it), so nothing is changed there.
RETARGET = {'HUD表示': (70, 6104)}    # options menu "HUD" (the font has no 表示)


def retarget(d, table):
    _, shapes, string = drbparse.parse(bytes(d))
    texts = [x for x in shapes if x['type'] == 'Text']
    for literal, (cat, sid) in table.items():
        found = [x for x in texts if d[x['off'] + 0x17] == 0
                 and string(struct.unpack_from('>I', d, x['off'] + 0x1C)[0]) == literal]
        for sh in found:
            d[sh['off'] + 0x17] = 1
            struct.pack_into('>II', d, sh['off'] + 0x1C, cat, sid)
        if not found and not any(d[x['off'] + 0x17] == 1 and struct.unpack_from('>II', d, x['off'] + 0x1C) == (cat, sid)
                                 for x in texts):
            print(f'  note: menu.drb has no text box "{literal}": it stays as it is')


def is_row_label(d, o):
    if d[o + 0x17] != 1:
        return False
    cat, sid = struct.unpack_from('>II', d, o + 0x1C)
    left, _, right, _ = rect(d, o)
    return cat == KEEP_ROW_FMG and sid in KEEP_ROW_IDS and (left, right) == KEEP_ROW_SIDES


def main(src, dst):
    d = bytearray(open(src, 'rb').read())
    _, shapes, _ = drbparse.parse(bytes(d))
    texts = [s for s in shapes if s['type'] == 'Text']
    pos = {s['i']: k for k, s in enumerate(texts)}
    flipped = kept = 0
    for t in texts:
        if d[t['off'] + 0x16] & 3:
            continue
        cat = struct.unpack_from('>I', d, t['off'] + 0x1C)[0] if d[t['off'] + 0x17] == 1 else None
        if cat == KEEP_FMG or is_row_label(d, t['off']) or (
                d[t['off'] + 0x17] == 2 and tuple(rect(d, t['off'])) in KEEP_BOXES):
            kept += 1
            continue
        r = rect(d, t['off'])
        k = pos[t['i']]
        near = texts[max(0, k - WINDOW):k] + texts[k + 1:k + 1 + WINDOW]
        # a value next to the label: text set by code (type 2) or right-aligned, overlapping on the same row
        vals = [s for s in near if d[s['off'] + 0x17] == 2 or d[s['off'] + 0x16] & 1]
        clash = CHECK_VALUES and any(vover(q, r) and q[0] < r[2] and q[2] > r[0] for q in (rect(d, s['off']) for s in vals))
        if clash:
            kept += 1
        else:
            d[t['off'] + 0x16] |= 1
            flipped += 1
    retarget(d, RETARGET)
    open(dst, 'wb').write(bytes(d))
    print(f'menu.drb: {flipped} text boxes right-aligned, {kept} labels with a value on their row kept left')


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
