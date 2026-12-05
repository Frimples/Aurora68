#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# elf2pef.py: a PEF container (Mac OS's code fragment format) from a linked big-endian PowerPC ELF.
#
# Backstory. AuroraPPC's display card carries a Mac OS native driver (mac/display_card/), and no PEF linker
# was at hand: Apple's and Metrowerks' tools are not available, so the driver is compiled by
# powerpc-linux-gnu-gcc, linked by GNU ld at fixed addresses (mac/display_card/link.ld: code from 0, data from
# 100000h, --emit-relocs) and turned into PEF here. Written from Apple's "Mac OS Runtime Architectures"
# (chapter 8, the PEF format: the container header, the section headers, the loader section, its relocation
# instructions and the export hash). What the ELF must be (glue.S says why):
#   - .text with no absolute address in it: only R_PPC_REL24/REL14 and R_PPC_SDAREL16 relocations;
#   - one data section, .sdata, whose R_PPC_ADDR32 words point into .text or .sdata (made section-relative
#     here and relocated by PEF), and whose imp_NAME words are the imports' slots;
#   - the exports named on the command line, each "NAME=data" or "NAME=tvector" (a transition vector in the
#     data section, as Mac OS calls functions).
#
#   elf2pef.py IN.elf OUT.pef --export TheDriverDescription=data --export DoDriverIO=tvector \
#              --import DriverServicesLib:IOCommandIsComplete --import NameRegistryLib:RegistryPropertyGet ...

import struct
import sys

# ---- The ELF ----

SHT_SYMTAB, SHT_RELA, SHT_NOBITS = 2, 4, 8
R_PPC_ADDR32, R_PPC_REL24, R_PPC_REL14, R_PPC_SDAREL16 = 1, 10, 11, 32


class Elf:
    def __init__(self, data):
        self.data = data
        if data[:4] != b'\x7fELF' or data[4] != 1 or data[5] != 2:
            sys.exit('not a 32-bit big-endian ELF')
        shoff, = struct.unpack_from('>I', data, 0x20)
        shentsize, shnum, shstrndx = struct.unpack_from('>HHH', data, 0x2E)
        self.sections = []
        for i in range(shnum):
            name, kind, flags, addr, offset, size, link, info, align, entsize = \
                struct.unpack_from('>IIIIIIIIII', data, shoff + i * shentsize)
            self.sections.append(dict(name=name, kind=kind, addr=addr, offset=offset, size=size, link=link,
                                      info=info, entsize=entsize))
        strtab = self.sections[shstrndx]
        for s in self.sections:
            s['name'] = self.cstring(strtab['offset'] + s['name'])
        self.symbols = []
        for s in self.sections:
            if s['kind'] == SHT_SYMTAB:
                names = self.sections[s['link']]
                for j in range(s['size'] // 16):
                    name, value, size, info, other, shndx = struct.unpack_from('>IIIBBH', data, s['offset'] + j * 16)
                    self.symbols.append(dict(name=self.cstring(names['offset'] + name), value=value, shndx=shndx))

    def cstring(self, at):
        end = self.data.index(b'\0', at)
        return self.data[at:end].decode('latin-1')

    def section(self, name):
        for s in self.sections:
            if s['name'] == name:
                return s
        sys.exit('no section %s' % name)

    def contents(self, s):
        if s['kind'] == SHT_NOBITS:
            return bytearray(s['size'])
        return bytearray(self.data[s['offset']:s['offset'] + s['size']])

    def relocations(self, target):
        out = []
        for s in self.sections:
            if s['kind'] == SHT_RELA and self.sections[s['info']] is target:
                for j in range(s['size'] // 12):
                    offset, info, addend = struct.unpack_from('>IIi', self.data, s['offset'] + j * 12)
                    out.append((offset, info & 0xFF, info >> 8, addend))
        return out

    def symbol(self, name):
        for sym in self.symbols:
            if sym['name'] == name:
                return sym
        sys.exit('no symbol %s' % name)


# ---- PEF ----

def pef_hash(name):
    """PEF's hash word of an exported name: (length << 16) | 16 bits of a rotating hash (Runtime Architectures)"""
    value = 0
    for c in name.encode('latin-1'):
        value = ((value << 1) - (value >> 16)) & 0xFFFFFFFF          # PseudoRotate, on a signed 32-bit value
        if value & 0x80000000:
            value -= 1 << 32
        value ^= c
    value &= 0xFFFFFFFF
    signed = value - (1 << 32) if value & 0x80000000 else value
    return (len(name) << 16) | ((signed ^ (signed >> 16)) & 0xFFFF)


def hash_index(word, power):
    return (word ^ (word >> power)) & ((1 << power) - 1)


class Relocations:
    """The loader's relocation instructions for one section, one word at a time (enough for a driver)"""
    def __init__(self):
        self.ops = []
        self.position = 0

    def go(self, offset):
        if offset != self.position:
            if offset > self.position and offset - self.position <= 4096:
                self.ops.append(0x8000 | (offset - self.position - 1))           # RelocIncrPosition
            else:
                self.ops += [0xA000 | ((offset >> 16) & 0x3FF), offset & 0xFFFF]   # RelocSetPosition
        self.position = offset + 4

    def by_section(self, offset, code):
        self.go(offset)
        self.ops.append(0x4000 | ((0 if code else 1) << 9))                     # RelocBySectC / RelocBySectD, 1 word

    def by_import(self, offset, index):
        self.go(offset)
        self.ops.append(0x6000 | (0 << 9) | index)                              # RelocSmByImport

    def bytes(self):
        return b''.join(struct.pack('>H', op) for op in self.ops)


def build(elf, exports, imports):
    text = elf.section('.text')
    sdata = elf.section('.sdata')
    code = elf.contents(text)
    data = elf.contents(sdata)
    data_base = sdata['addr']

    for offset, kind, sym, addend in elf.relocations(text):
        if kind not in (R_PPC_REL24, R_PPC_REL14, R_PPC_SDAREL16):
            sys.exit('an absolute reference in the code at %x (relocation type %d): PEF cannot relocate code'
                     % (offset, kind))

    relocs = Relocations()
    import_names = [name for lib, name in imports]
    slots = {}
    for i, name in enumerate(import_names):
        slots[elf.symbol('imp_' + name)['value'] - data_base] = i
    items = []
    for offset, kind, sym, addend in elf.relocations(sdata):
        if kind != R_PPC_ADDR32:
            sys.exit('data relocation type %d at %x not handled' % (kind, offset))
        at = offset - data_base
        value, = struct.unpack_from('>I', data, at)
        in_code = value < data_base
        struct.pack_into('>I', data, at, value if in_code else value - data_base)
        items.append((at, 'section', in_code))
    for at, index in slots.items():
        items.append((at, 'import', index))
    for at, what, arg in sorted(items):
        if what == 'section':
            relocs.by_section(at, arg)
        else:
            relocs.by_import(at, arg)

    # The loader's strings, imported libraries and symbols, exports
    strings = bytearray()

    def string(s):
        at = len(strings)
        strings.extend(s.encode('latin-1') + b'\0')
        return at

    libraries = []
    for lib in dict.fromkeys(lib for lib, name in imports):
        names = [name for l, name in imports if l == lib]
        libraries.append((lib, names))
    imports_in_order = [(lib, name) for lib, names in libraries for name in names]
    if [n for l, n in imports_in_order] != import_names:
        sys.exit('give the --import options grouped by library')
    library_table = bytearray()
    symbol_table = bytearray()
    first = 0
    for lib, names in libraries:
        library_table += struct.pack('>IIIIIBBH', string(lib), 0, 0, len(names), first, 0, 0, 0)
        for name in names:
            symbol_table += struct.pack('>I', (2 << 24) | string(name))          # kPEFTVectorSymbol
        first += len(names)

    export_list = []
    for name, kind in exports:
        sym = elf.symbol(name)
        export_list.append((name, 2 if kind == 'tvector' else 1, sym['value'] - data_base, 1))
    power = 0
    while (1 << power) < len(export_list):
        power += 1
    hashed = sorted(((hash_index(pef_hash(n), power), pef_hash(n), n, c, v, s) for n, c, v, s in export_list))
    hash_table = bytearray()
    for slot in range(1 << power):
        members = [i for i, h in enumerate(hashed) if h[0] == slot]
        hash_table += struct.pack('>I', ((len(members) << 18) | (members[0] if members else 0)))
    key_table = b''.join(struct.pack('>I', h[1]) for h in hashed)
    export_table = bytearray()
    for slot, word, name, cls, value, section in hashed:
        export_table += struct.pack('>IIh', (cls << 24) | string(name), value, section)

    reloc_bytes = relocs.bytes()
    header_size = 56
    at = header_size + len(library_table) + len(symbol_table)
    reloc_headers_at = at
    reloc_header = struct.pack('>HHII', 1, 0, len(reloc_bytes) // 2, 0)
    at += len(reloc_header)
    reloc_instr_at = at
    at += len(reloc_bytes)
    strings_at = at
    at += len(strings)
    at = (at + 3) & ~3
    hash_at = at
    loader = bytearray(struct.pack('>iIiIiIIIIIIIII', -1, 0, -1, 0, -1, 0, len(libraries), len(import_names), 1,
                                   reloc_instr_at, strings_at, hash_at, power, len(export_list)))
    loader += library_table + symbol_table + reloc_header + reloc_bytes + strings
    loader += bytes(hash_at - len(loader))
    loader += hash_table + key_table + export_table
    assert reloc_headers_at == header_size + len(library_table) + len(symbol_table)

    # The container: its header, three section headers, the sections 16-byte aligned
    sections = [(bytes(code), 0, 4), (bytes(data), 1, 1), (bytes(loader), 4, 0)]
    out = bytearray(40 + 28 * len(sections))
    offset = len(out)
    headers = bytearray()
    blobs = bytearray()
    for blob, kind, share in sections:
        offset = (offset + 15) & ~15
        headers += struct.pack('>iIIIIIBBBB', -1, 0, len(blob), len(blob), len(blob), offset, kind, share, 4, 0)
        blobs += bytes(offset - len(out) - len(blobs)) + blob
        offset += len(blob)
    struct.pack_into('>4s4s4sIIIIIHHI', out, 0, b'Joy!', b'peff', b'pwpc', 1, 0, 0, 0, 0, len(sections), 2, 0)
    out[40:40 + len(headers)] = headers
    return bytes(out + blobs)


def main():
    args = sys.argv[1:]
    if len(args) < 2:
        sys.exit(__doc__ or 'usage: elf2pef.py IN.elf OUT.pef --export NAME=data|tvector --import LIB:NAME ...')
    exports, imports = [], []
    i = 2
    while i < len(args):
        if args[i] == '--export':
            name, kind = args[i + 1].split('=')
            exports.append((name, kind))
        elif args[i] == '--import':
            lib, name = args[i + 1].split(':')
            imports.append((lib, name))
        i += 2
    with open(args[0], 'rb') as f:
        elf = Elf(f.read())
    pef = build(elf, exports, imports)
    with open(args[1], 'wb') as f:
        f.write(pef)
    print('%s: %d bytes, %d exports, %d imports' % (args[1], len(pef), len(exports), len(imports)))


if __name__ == '__main__':
    main()
