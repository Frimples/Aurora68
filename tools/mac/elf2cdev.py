#!/usr/bin/env python3
"""Pack a C control panel for the classic Mac OS (linked at 0 with --emit-relocs, its entry first) as a 'cdev'
file, a MacBinary II file (1 December 2026, the Aurora68 Mouse control panel, mac/mousecp):

    elf2cdev.py mousecp.elf --name "Aurora68 Mouse" --creator A68M --icons mouse -o Aurora68-Mouse.bin

The resources a control panel needs (Inside Macintosh V, "The Control Panel"; System 7 runs the same ones):
  'cdev' -4064  the code and its relocation table (tools/mac/macelf.py); mac/mousecp/entry.s copies and relocates it
  'DITL' -4064  the panel's items, appended to the Control Panel's own (the code adds numItems to its item numbers)
  'nrct' -4064  the panel's rectangle, in the same coordinates as the items (the area starts 87 pixels in, the old
                Control Panel's icon list being on its left)
  'mach' -4064  softMask $FFFF, hardMask $0000: shown on every Macintosh, no macDev call
  'ICN#' -4064  the icon the System 6 Control Panel lists; 'STR ' -4064 the name beside it
and the Finder's bundle (mkicons.add_bundle) with the file type 'cdev'. MPL-2.0.
"""
import argparse, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rsrc import ResourceFork, macbinary
from macelf import build_image

X0 = 87
USER, BUTTON, RADIO, DISABLED = 0, 4, 6, 128
# the Aurora68 Mouse panel: (kind, top, left, bottom, right, text); the numbers mac/mousecp/mousecp.c's I_* follow
MOUSE_ITEMS = [
    (RADIO, 46, 80, 62, 150, 'Modern'),                 # 1 I_MODERN
    (RADIO, 46, 160, 62, 292, 'Classic'),               # 2 I_CLASSIC
    (USER, 70, 90, 94, 200, ''),                        # 3 I_SPEED
    (USER, 98, 90, 122, 200, ''),                       # 4 I_ACCEL
    (USER, 126, 90, 150, 200, ''),                      # 5 I_STEADY
    (BUTTON, 194, 212, 214, 290, 'Defaults'),           # 6 I_DEFAULTS
    (USER | DISABLED, 68, 206, 150, 294, ''),           # 7 I_GRAPH
    (RADIO, 162, 90, 178, 160, 'Arrows'),               # 8 I_WARROWS: the scroll wheel (1 December 2026): arrow keys
    (RADIO, 162, 168, 178, 232, 'Pages'),               # 9 I_WPAGES: Page Up and Page Down
    (RADIO, 162, 240, 178, 292, 'Off'),                 # 10 I_WOFF
]
PANEL = (-1, 0, 222, 300)                               # top, left, bottom, right (left and right from X0)
# the Aurora68 Keyboard panel (mac/kbdcp/kbdcp.c draws and hit-tests everything in these two)
KEYBOARD_ITEMS = [
    (USER, 46, 10, 64, 290, ''),                        # 1 I_TABS: Key Tester, Key Map, Mac Keys
    (USER, 68, 4, 252, 296, ''),                        # 2 I_BODY: the page
]
KEYBOARD_PANEL = (-1, 0, 258, 300)
PANELS = {'mouse': (MOUSE_ITEMS, PANEL), 'keyboard': (KEYBOARD_ITEMS, KEYBOARD_PANEL)}


def ditl(items):
    out = struct.pack('>h', len(items) - 1)
    for kind, t, l, b, r, text in items:
        data = text.encode('mac_roman')
        out += struct.pack('>I4hBB', 0, t, X0 + l, b, X0 + r, kind, len(data)) + data
        if len(data) & 1:
            out += b'\0'
    return out


ap = argparse.ArgumentParser()
ap.add_argument('elf'); ap.add_argument('--name', required=True); ap.add_argument('--creator', required=True)
ap.add_argument('-o', required=True)
ap.add_argument('--icons', help="the panel's key in mkicons.py")
ap.add_argument('--version', default='1.0')
ap.add_argument('--panel', default='mouse', choices=sorted(PANELS), help="whose items and size: mouse (the default) or keyboard")
a = ap.parse_args()
img, nrel = build_image(a.elf)
rf = ResourceFork()
rf.add(b'cdev', -4064, img, attrs=0x20)                # purgeable is not wanted while open: the Control Panel locks it
items, panel = PANELS[a.panel]
rf.add(b'DITL', -4064, ditl(items))
t, l, b, r = panel
rf.add(b'nrct', -4064, struct.pack('>h4h', 1, t, X0 + l, b, X0 + r))
rf.add(b'mach', -4064, struct.pack('>HH', 0xFFFF, 0x0000))
nm = a.name.encode('mac_roman')
rf.add(b'STR ', -4064, bytes([len(nm)]) + nm)
maj, _, mnr = a.version.partition('.')
vtxt = a.version.encode('mac_roman'); vlong = f"{a.version}, Aurora68".encode('mac_roman')
rf.add(b'vers', 1, struct.pack('>BBBBH', int(maj), int(mnr or 0) << 4, 0x80, 0, 0) + bytes([len(vtxt)]) + vtxt +
       bytes([len(vlong)]) + vlong)
creator = a.creator.encode('mac_roman')[:4].ljust(4, b' ')
flags = 0
if a.icons:
    from mkicons import add_bundle, family
    flags = add_bundle(rf, a.icons, creator, f"{a.name} {a.version}", ftype=b'cdev')
    rf.add(b'ICN#', -4064, family(a.icons)[b'ICN#'])
open(a.o, 'wb').write(macbinary(a.name, b'cdev', creator, b'', rf.build(), finder_flags=flags))
print(f"{a.o}: cdev {len(img)} bytes, {nrel} relocations")
