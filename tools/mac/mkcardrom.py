#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# mkcardrom.py: the expansion ROM of AuroraPPC's display card (docs/ppc/09-display-card.md).
#
# Backstory. The card exists only in software (emu68/src/ppcsys/display_card.cpp). Open Firmware finds it in
# slot 14 of the Power Macintosh G3, enables its expansion ROM and runs the FCode there; the FCode makes the
# card's node in the device tree: its name and type, the ranges of memory it decodes (so that Open Firmware
# gives them addresses) and the Mac OS driver as the property "driver,AAPL,MacOS,PowerPC", which is where the
# Expansion Bus Manager looks for a card's native driver. No FCode tokenizer was at hand, and a few dozen
# tokens are all the card needs, so this writes them itself, from IEEE 1275's token table and the PCI bus
# binding (the "reg" layout).
#
#   mkcardrom.py OUT [--driver NDRV]
#
# The image: the PCI ROM header (55 AA, the FCode's offset at 2, the data structure's at 18h), the PCI data structure
# ("PCIR", the card's vendor and device, the image's length in 512-byte units, code type 1 = Open Firmware,
# the last image), then the FCode program (its header: start1, the format, the checksum and the length).

import struct
import sys

VENDOR = 0xA68D
DEVICE = 0xA68D
CLASS = 0x030000

# FCode tokens (IEEE 1275-1994, annex A)
END0 = 0x00
B_LIT = 0x10
B_QUOTE = 0x12
OR = 0x24
DEVICE_TYPE = 0x11A
PROPERTY = 0x110
ENCODE_INT = 0x111
ENCODE_PLUS = 0x112
ENCODE_PHYS = 0x113
ENCODE_BYTES = 0x115
MY_SPACE = 0x103
DEVICE_NAME = 0x201
START1 = 0xF1

FRAME_SIZE = 16 << 20
REGISTER_SIZE = 4096
ROM_SIZE = 64 << 10


class Fcode:
    def __init__(self):
        self.out = bytearray()

    def token(self, t):
        self.out += bytes([t]) if t < 0x100 else bytes([t >> 8, t & 0xFF])

    def lit(self, value):
        self.token(B_LIT)
        self.out += struct.pack('>I', value & 0xFFFFFFFF)

    def string(self, data):
        if isinstance(data, str):
            data = data.encode('latin-1')
        assert len(data) < 256
        self.token(B_QUOTE)
        self.out += bytes([len(data)]) + data

    def property(self, name):
        self.string(name)
        self.token(PROPERTY)

    # A PCI "reg" entry: phys.lo phys.mid phys.hi (the space's bits or'ed with this card's bus, device and
    # function, which my-space gives), then a size of two cells
    def reg_entry(self, space_bits, size, first):
        self.lit(0)
        self.lit(0)
        self.token(MY_SPACE)
        self.lit(space_bits)
        self.token(OR)
        self.token(ENCODE_PHYS)
        if not first:
            self.token(ENCODE_PLUS)
        self.lit(0)
        self.token(ENCODE_INT)
        self.token(ENCODE_PLUS)
        self.lit(size)
        self.token(ENCODE_INT)
        self.token(ENCODE_PLUS)

    # Bytes of any length as one property value: 255 at a time, joined
    def bytes_value(self, data):
        first = True
        for i in range(0, len(data), 255):
            self.string(data[i:i + 255])
            self.token(ENCODE_BYTES)
            if not first:
                self.token(ENCODE_PLUS)
            first = False


def program(driver):
    f = Fcode()
    f.string('AuroraPPC,display')
    f.token(DEVICE_NAME)
    f.string('display')
    f.token(DEVICE_TYPE)
    f.reg_entry(0x00000000, 0, True)                    # the configuration space
    f.reg_entry(0x02000010, FRAME_SIZE, False)          # BAR 0, 32-bit memory: the frame buffer
    f.reg_entry(0x02000014, REGISTER_SIZE, False)       # BAR 1: the registers
    f.reg_entry(0x02000030, ROM_SIZE, False)            # the expansion ROM
    f.property('reg')
    if driver:
        f.bytes_value(driver)
        f.property('driver,AAPL,MacOS,PowerPC')
    f.token(END0)
    body = bytes(f.out)
    length = 8 + len(body)
    header = bytes([START1, 0x08]) + struct.pack('>HI', sum(body) & 0xFFFF, length)
    return header + body


def rom_image(fcode):
    pcir_at = 0x1C
    code_at = 0x40
    total = (code_at + len(fcode) + 511) & ~511
    rom = bytearray(total)
    rom[0:2] = b'\x55\xAA'
    struct.pack_into('<H', rom, 0x02, code_at)         # Open Firmware's code: where the FCode begins
    struct.pack_into('<H', rom, 0x18, pcir_at)
    pcir = b'PCIR' + struct.pack('<HHHHB', VENDOR, DEVICE, 0, 0x18, 0)
    pcir += bytes([CLASS & 0xFF, (CLASS >> 8) & 0xFF, CLASS >> 16])
    pcir += struct.pack('<HHBBH', total // 512, 1, 1, 0x80, 0)
    rom[pcir_at:pcir_at + len(pcir)] = pcir
    rom[code_at:code_at + len(fcode)] = fcode
    return bytes(rom)


def main():
    args = sys.argv[1:]
    if not args:
        sys.exit('usage: mkcardrom.py OUT [--driver NDRV]')
    out = args[0]
    driver = b''
    if '--driver' in args:
        with open(args[args.index('--driver') + 1], 'rb') as f:
            driver = f.read()
    image = rom_image(program(driver))
    if len(image) > ROM_SIZE:
        sys.exit('the ROM is %d bytes, more than its 64 KB window' % len(image))
    with open(out, 'wb') as f:
        f.write(image)
    print('%s: %d bytes (FCode %d, driver %d)' % (out, len(image), len(image) - 0x40, len(driver)))


if __name__ == '__main__':
    main()
