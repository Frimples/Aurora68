#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""tools/ppc/mkdisk.py - make a startup disk image for the Gossamer machine (docs/ppc/03-disk.md).

  mkdisk.py check FILE                       is a download whole? (looks for repeated 4 KB blocks)
  mkdisk.py volume OUT.hfs MiB NAME TREE LISTING.json [--top FOLDER]
                                             an HFS volume from an archive unpacked with `unar -k visible`
                                             and its `lsar -j` listing; blesses the System Folder and
                                             writes the boot blocks
  mkdisk.py disk OUT.img VOLUME.hfs [--drivers DIR] [--driver FILE[:TYPE[:DDTYPE[:SIGNATURE]]]]... [--cd]
                                             a disk with an Apple partition map around the volume; DIR is
                                             what `lift` wrote; --cd lays it out for 2048-byte blocks
  mkdisk.py lift IMAGE --out DIR             the driver and patch partitions of an Apple-formatted hard
                                             disk image, to put on a new one with `disk --drivers DIR`
  mkdisk.py drivers DRIVE_SETUP --out DIR    the driver resources out of Apple's Drive Setup (the file as
                                             `unar` unpacks it, with DRIVE_SETUP.rsrc beside it)
  mkdisk.py stub OUT                         a driver that does nothing, for watching what the ROM does
  mkdisk.py show IMAGE                       the driver descriptor map and the partition map(s) of an
                                             image, with each driver's checksum checked

Backstory (4 December 2026). The Beige G3's ROM starts Mac OS from an ATA disk, and the machine in
emu68/src/ppcsys had none. The only Mac OS at hand was a StuffIt archive of a "drag install" (a folder to
copy, not a disk image), so the disk has to be made: the folder tree goes into an HFS volume with hfsutils
(hformat, hmkdir, hcopy -m with a MacBinary file made here for every file, hattrib -b to bless), the boot
blocks come out of the System file's 'boot' resource 1, and the volume goes behind a driver descriptor map
and a partition map written here, since a Mac formats its disks that way and the ROM reads block 0 before
anything else. `check` is here because the first copy of the archive turned out to be four-fifths
repetitions of the same few megabytes, and it took a while to see that the archive and not the tool that
unpacked it was at fault. `lift`, `drivers` and `stub` came the same day, when it was clear from the ROM's
.ATALoad that a disk without Apple's driver in a driver partition never starts: the driver has to be
copied from another Apple-formatted disk or taken out of Drive Setup, and the stub shows how far the ROM
gets with a disk that is right in everything but the driver. Apple's files are never put in the
repository: the results belong in inputs/.

Needs python3 (standard library) and, for `volume`, hfsutils on the PATH.
"""
import binascii
import datetime
import hashlib
import json
import os
import struct
import subprocess
import sys
import tempfile

BLOCK = 512
MAP_BLOCKS = 63                 # the partition map's own partition, as Apple's formatters make it
MAC_EPOCH = datetime.datetime(1904, 1, 1)


# ---- check ----

def check(path):
    """A whole compressed archive has no two equal 4 KB blocks; a download that went wrong often has.
    (A disk or CD image may hold the same file twice, so a few per cent there mean nothing; blocks of one
    repeated byte, which is what empty space looks like, are not counted.)"""
    seen = {}
    runs = []
    size = os.path.getsize(path)
    with open(path, 'rb') as f:
        offset = 0
        while True:
            block = f.read(4096)
            if len(block) < 4096:
                break
            digest = hashlib.md5(block).digest()
            if block == block[:1] * 4096:
                pass                    # empty space of a disk image, not a repetition
            elif digest in seen:
                first = seen[digest]
                if runs and runs[-1][0] + runs[-1][2] == offset and runs[-1][1] + runs[-1][2] == first:
                    runs[-1][2] += 4096
                else:
                    runs.append([offset, first, 4096])
            else:
                seen[digest] = offset
            offset += 4096
    repeated = sum(r[2] for r in runs)
    print(f'{path}: {size} bytes, {repeated} of them ({100 * repeated // max(size, 1)}%) repeat earlier blocks')
    for offset, first, length in runs[:8]:
        print(f'  {length:#x} bytes at {offset:#x} are those at {first:#x}')
    if len(runs) > 8:
        print(f'  ... and {len(runs) - 8} more stretches')
    return 1 if repeated > size // 100 else 0


# ---- volume ----

def run(*command):
    return subprocess.run(command, check=True, capture_output=True)


def mac_name(text):
    """A name as HFS has it: MacRoman, at most 31 bytes, no colon."""
    import unicodedata
    raw = unicodedata.normalize('NFC', text).encode('mac_roman', 'replace').replace(b':', b'-')
    return raw[:31]


def mac_date(text):
    """lsar's '2001-09-23 18:00:00 +0000' as seconds since 1904."""
    try:
        when = datetime.datetime.strptime(text[:19], '%Y-%m-%d %H:%M:%S')
    except (TypeError, ValueError):
        return 0
    return int((when - MAC_EPOCH).total_seconds()) & 0xFFFFFFFF


def resource_fork_of(path):
    """The resource fork out of the AppleDouble file unar writes beside a file (entry 2)."""
    data = open(path, 'rb').read()
    if data[:4] != b'\x00\x05\x16\x07':
        return data                     # not AppleDouble: taken as the bare fork
    count = struct.unpack('>H', data[24:26])[0]
    for i in range(count):
        kind, offset, length = struct.unpack('>III', data[26 + i * 12:38 + i * 12])
        if kind == 2:
            return data[offset:offset + length]
    return b''


def macbinary(name, file_type, creator, flags, created, modified, data, resources):
    """MacBinary II: a 128-byte header, then each fork padded to a multiple of 128 bytes."""
    header = bytearray(128)
    header[1] = len(name)
    header[2:2 + len(name)] = name
    struct.pack_into('>II', header, 65, file_type, creator)
    header[73] = (flags >> 8) & 0xFF
    struct.pack_into('>IIII', header, 83, len(data), len(resources), created, modified)
    header[101] = flags & 0xFF
    header[122] = 129
    header[123] = 129
    struct.pack_into('>H', header, 124, binascii.crc_hqx(bytes(header[:124]), 0))
    pad = lambda fork: fork + b'\0' * (-len(fork) % 128)
    return bytes(header) + pad(data) + pad(resources)


def find_resource(fork, wanted_type, wanted_id):
    """One resource out of a resource fork: the map's type list, then the reference list, then the data."""
    if len(fork) < 16:
        return None
    data_offset, map_offset = struct.unpack('>II', fork[:8])
    type_list = map_offset + struct.unpack('>H', fork[map_offset + 24:map_offset + 26])[0]
    count = struct.unpack('>H', fork[type_list:type_list + 2])[0] + 1
    for i in range(count):
        entry = type_list + 2 + i * 8
        kind, last, references = struct.unpack('>4sHH', fork[entry:entry + 8])
        if kind != wanted_type:
            continue
        for j in range(last + 1):
            ref = type_list + references + j * 12
            ident = struct.unpack('>h', fork[ref:ref + 2])[0]
            if ident == wanted_id:
                at = data_offset + (struct.unpack('>I', fork[ref + 4:ref + 8])[0] & 0xFFFFFF)
                length = struct.unpack('>I', fork[at:at + 4])[0]
                return fork[at + 4:at + 4 + length]
    return None


def volume(out, megabytes, name, tree, listing, top=None):
    entries = json.load(open(listing))['lsarContents']
    with open(out, 'wb') as f:
        f.truncate(megabytes * 1024 * 1024)
    run('hformat', '-l', name, out)     # hformat leaves the volume mounted (hfsutils' "current volume")
    files = {}                          # Mac path (tuple of names) -> the two forks' entries
    folders = []
    for entry in entries:
        parts = entry['XADFileName'].split('/')
        if top is not None:
            if parts[:len(top)] != top:
                continue
            parts = parts[len(top):]
        if not parts:
            continue
        if entry.get('XADIsDirectory'):
            folders.append(tuple(parts))
        else:
            files.setdefault(tuple(parts), {})['rsrc' if entry.get('XADIsResourceFork') else 'data'] = entry
    hfs_path = lambda parts: b':' + b':'.join(mac_name(p) for p in parts)
    system_fork = None
    blessed = None
    missing = 0
    try:
        for parts in sorted(folders):
            run('hmkdir', hfs_path(parts))
            if parts[-1] == 'System Folder' and blessed is None:
                blessed = parts
        with tempfile.TemporaryDirectory() as scratch:
            staged = os.path.join(scratch, 'file.bin')
            for number, (parts, forks) in enumerate(sorted(files.items())):
                host = os.path.join(tree, *(top or []), *parts)
                data = b''
                resources = b''
                if 'data' in forks:
                    if os.path.exists(host):
                        data = open(host, 'rb').read()
                    else:
                        missing += 1
                if 'rsrc' in forks:
                    if os.path.exists(host + '.rsrc'):
                        resources = resource_fork_of(host + '.rsrc')
                    else:
                        missing += 1
                entry = forks.get('data') or forks['rsrc']
                with open(staged, 'wb') as f:
                    f.write(macbinary(mac_name(parts[-1]), entry.get('XADFileType', 0), entry.get('XADFileCreator', 0),
                                      entry.get('XADFinderFlags', 0) & ~0x0100,     # not "inited": the Finder's to set
                                      mac_date(entry.get('XADCreationDate')),
                                      mac_date(entry.get('XADLastModificationDate')), data, resources))
                run('hcopy', '-m', staged, hfs_path(parts[:-1]) + b':')
                if blessed is not None and parts == blessed + ('System',):
                    system_fork = resources
                if number % 500 == 499:
                    print(f'  {number + 1} files')
        if blessed is not None:
            run('hattrib', '-b', hfs_path(blessed))
    finally:
        run('humount')
    print(f'{out}: {len(folders)} folders, {len(files)} files, {missing} forks missing from {tree}')
    if blessed is None:
        print('  no System Folder: nothing blessed, the volume will not start a Mac')
        return 1
    boot = find_resource(system_fork or b'', b'boot', 1)
    if boot is None:
        print("  the System file has no 'boot' resource 1: no boot blocks written")
        return 1
    with open(out, 'r+b') as f:
        f.write(boot[:1024].ljust(1024, b'\0'))
    print(f'  blessed {"/".join(blessed)}, boot blocks from its System file ({len(boot)} bytes)')
    return 1 if missing else 0


# ---- disk ----
#
# What the ROM (79D68D63) does with these structures was read out of its .ATALoad driver and is in
# docs/ppc/03-disk.md, section 9. In short, for a hard disk: block 0 must start with 'ER' and name at
# least one driver; the first descriptor of type 0701 is taken; the partition map (512-byte entries from
# block 1) is searched for an entry whose type begins "Apple_Driver_ATA" and whose start is the
# descriptor's block; the low byte of the descriptor's size times the block size is read; the first
# pmBootSize (modulo 65536) bytes must add up to pmBootCksum; and the code is called 8 bytes in, once for
# each "Apple_HFS" entry until it returns 0. For a CD the same, with everything counted in 2048-byte
# blocks, the map's entries 2048 bytes apart, and the type "Apple_Driver_ATAPI".

DD_ATA = 0x0701                 # ddType: the first ATA or ATAPI driver (kDriverTypeMacATA, Technote 1189)
DD_ATA_CHAINED = 0xF8FF         # the drivers after it in a chain
STATUS_DRIVER = 0x4000037F      # what this tool gives a driver partition: valid, allocated, in use, bootable,
                                # readable, writable, position independent, a real driver, mounted at startup
STATUS_HFS = 0x40000033
# The partitions `lift` takes from an Apple-formatted disk: everything a formatter puts there for the
# machine and not for the user
SYSTEM_TYPES = ('Apple_Driver', 'Apple_Patches', 'Apple_FWDriver')
MANIFEST = 'manifest.json'
# pmPad's first four bytes, as Technote 1189 lists them: Apple's ATA disk driver, its ATAPI CD-ROM driver
DEFAULT_SIGNATURES = {'Apple_Driver_ATA': 'wiki', 'Apple_Driver_ATAPI': 'ATPI'}
# A driver that does nothing, for looking at what the ROM does with one: at 0 the entry a Device Manager
# open would use, at 8 the one the ROM calls, which leaves D5 and A0 where they can be seen (the twelve
# bytes of ApplScratch at 0A78) and says "not this partition":
#   moveq #-1,d0 / rts / (pad) / move.l d5,$0A78 / move.l a0,$0A7C / moveq #-1,d0 / rts
STUB = bytes.fromhex('70ff4e7500000000' '21c50a78' '21c80a7c' '70ff' '4e75')


def driver_checksum(data):
    """The checksum a partition map entry carries for its driver: add and rotate left, 16 bits; 0 is FFFF."""
    total = 0
    for byte in data:
        total = (total + byte) & 0xFFFF
        total = ((total << 1) | (total >> 15)) & 0xFFFF
    return total or 0xFFFF


def boot_checksum(data, boot_bytes):
    """As the ROM counts: a 16-bit counter, so only pmBootSize modulo 65536 bytes are added up."""
    return driver_checksum(data[:boot_bytes & 0xFFFF])


def cstring(raw):
    return raw.split(b'\0')[0].decode('mac_roman')


class Entry:
    """One partition map entry (Inside Macintosh: Devices, the Partition record)."""

    def __init__(self, raw=None, **fields):
        self.count = self.start = self.blocks = 0
        self.name = self.kind = self.processor = ''
        self.data_start = self.data_blocks = self.status = 0
        self.boot_start = self.boot_bytes = self.boot_address = self.boot_entry = self.checksum = 0
        self.pad = b''
        if raw is not None:
            (_, _, self.count, self.start, self.blocks) = struct.unpack('>HHIII', raw[:16])
            self.name = cstring(raw[16:48])
            self.kind = cstring(raw[48:80])
            (self.data_start, self.data_blocks, self.status, self.boot_start, self.boot_bytes,
             self.boot_address, _, self.boot_entry, _, self.checksum) = struct.unpack('>10I', raw[80:120])
            self.processor = cstring(raw[120:136])
            self.pad = raw[136:140]
        for key, value in fields.items():
            setattr(self, key, value)

    def pack(self):
        entry = bytearray(BLOCK)
        struct.pack_into('>HHIII', entry, 0, 0x504D, 0, self.count, self.start, self.blocks)
        name = self.name.encode('mac_roman')
        kind = self.kind.encode('mac_roman')
        processor = self.processor.encode('mac_roman')
        entry[16:16 + len(name)] = name
        entry[48:48 + len(kind)] = kind
        struct.pack_into('>10I', entry, 80, self.data_start, self.data_blocks or self.blocks, self.status,
                         self.boot_start, self.boot_bytes, self.boot_address, 0, self.boot_entry, 0, self.checksum)
        entry[120:120 + len(processor)] = processor
        entry[136:136 + len(self.pad)] = self.pad
        return bytes(entry)


def read_map(f, spacing):
    """The entries of the map whose entries are `spacing` bytes apart (512, or 2048 on a CD); [] for none."""
    entries = []
    count = 1
    while len(entries) < count:
        f.seek(spacing * (len(entries) + 1))
        raw = f.read(BLOCK)
        if raw[:2] != b'PM':
            break
        entries.append(Entry(raw))
        count = min(entries[0].count, 256)
    return entries


def read_descriptors(block0):
    count = struct.unpack('>H', block0[16:18])[0]
    return [struct.unpack('>IHH', block0[18 + i * 8:26 + i * 8]) for i in range(min(count, 61))]


def signature_text(pad):
    if pad == b'\0\0\0\0' or not pad:
        return ''
    return repr(pad.decode('mac_roman')) if all(32 <= c < 127 for c in pad) else pad.hex()


def lift(image, out):
    """Copies the driver and patch partitions of an Apple-formatted hard disk image into a directory, each
    with the fields of its map entry and its driver descriptor, for `disk --drivers`."""
    os.makedirs(out, exist_ok=True)
    with open(image, 'rb') as f:
        block0 = f.read(BLOCK)
        if block0[:2] != b'ER':
            print(f'{image}: block 0 does not start with "ER": not an Apple-formatted disk')
            return 1
        unit = struct.unpack('>H', block0[2:4])[0]
        if unit != BLOCK:
            print(f'{image}: blocks of {unit} bytes (a CD?): only hard disk images with 512-byte blocks are lifted')
            return 1
        descriptors = read_descriptors(block0)
        parts = []
        for entry in read_map(f, BLOCK):
            if not entry.kind.startswith(SYSTEM_TYPES):
                continue
            f.seek(entry.start * BLOCK)
            data = f.read(entry.blocks * BLOCK)
            name = f'{len(parts) + 1:02d}-{entry.kind}.bin'
            with open(os.path.join(out, name), 'wb') as g:
                g.write(data)
            described = [(index, size, kind) for index, (first, size, kind) in enumerate(descriptors)
                         if first == entry.start]
            part = {'file': name, 'type': entry.kind, 'name': entry.name, 'status': entry.status,
                    'boot_bytes': entry.boot_bytes, 'boot_address': entry.boot_address,
                    'boot_entry': entry.boot_entry, 'checksum': entry.checksum, 'processor': entry.processor,
                    'pad': entry.pad.hex()}
            if described:
                part['dd_order'], part['dd_size'], part['dd_type'] = described[0]
            parts.append(part)
            good = entry.boot_bytes == 0 or boot_checksum(data, entry.boot_bytes) == entry.checksum
            print(f'  {name}: {entry.blocks} blocks, {signature_text(entry.pad) or "no signature"}'
                  + (f', descriptor type {described[0][2]:#06x}' if described else '')
                  + ('' if good else ', CHECKSUM DOES NOT MATCH'))
    with open(os.path.join(out, MANIFEST), 'w') as g:
        json.dump({'source': os.path.basename(image), 'partitions': parts}, g, indent=1)
    print(f'{out}: {len(parts)} partition(s) from {image}')
    if not any(part.get('dd_type') == DD_ATA for part in parts):
        print('  none of them is named in block 0 with type 0701: this set does not start an ATA disk')
        return 1
    return 0


def load_parts(drivers_dir, specs):
    """The system partitions to write, in order, as dicts: from a directory `lift` or `drivers` made, and
    from --driver FILE[:TYPE[:DDTYPE[:SIGNATURE]]] (a bare driver image: its whole length is checksummed)."""
    parts = []
    if drivers_dir is not None:
        with open(os.path.join(drivers_dir, MANIFEST)) as f:
            for part in json.load(f)['partitions']:
                part = dict(part)
                part['data'] = open(os.path.join(drivers_dir, part['file']), 'rb').read()
                part['pad'] = bytes.fromhex(part.get('pad', ''))
                parts.append(part)
    for spec in specs:
        fields = spec.split(':')
        data = open(fields[0], 'rb').read()
        if len(data) > 0xFFFF:
            print(f'  {fields[0]}: {len(data)} bytes; the ROM adds up only the first {len(data) & 0xFFFF} of them')
        parts.append({'file': fields[0], 'data': data, 'name': 'Macintosh',
                      'type': fields[1] if len(fields) > 1 and fields[1] else 'Apple_Driver_ATA',
                      'dd_type': int(fields[2], 0) if len(fields) > 2 and fields[2] else DD_ATA,
                      'dd_order': 100 + len(parts),
                      'pad': (fields[3] if len(fields) > 3 else DEFAULT_SIGNATURES.get(
                          fields[1] if len(fields) > 1 else '', 'wiki')).encode('mac_roman')[:4],
                      'status': STATUS_DRIVER, 'processor': '68000', 'boot_bytes': len(data),
                      'checksum': boot_checksum(data, len(data)), 'boot_address': 0, 'boot_entry': 0})
    return parts


def disk(out, volume_path, drivers_dir=None, specs=(), cd=False):
    """Block 0, the map, the system partitions one after the other, then the volume. With `cd` the image is
    laid out for a drive with 2048-byte blocks, which is the only thing the ROM's CD loader reads: block
    counts in 2048-byte blocks and the map's entries 2048 bytes apart. (Apple's CDs carry a second map for
    512-byte blocks beside it, which their driver uses afterwards; this tool's CD is for watching the ROM.)"""
    unit = 2048 if cd else BLOCK
    volume_bytes = os.path.getsize(volume_path)
    volume_blocks = (volume_bytes + unit - 1) // unit
    parts = load_parts(drivers_dir, specs)
    count = 1 + len(parts) + 1
    start = 1 + MAP_BLOCKS
    entries = [Entry(count=count, start=1, blocks=MAP_BLOCKS, name='Apple', kind='Apple_partition_map', status=0x37)]
    descriptors = []
    body = bytearray()
    for part in parts:
        data = part['data'] + b'\0' * (-len(part['data']) % unit)
        blocks = len(data) // unit
        entries.append(Entry(count=count, start=start, blocks=blocks, name=part['name'], kind=part['type'],
                             status=part['status'], boot_bytes=part['boot_bytes'],
                             boot_address=part['boot_address'], boot_entry=part['boot_entry'],
                             checksum=part['checksum'], processor=part['processor'], pad=part['pad']))
        if 'dd_type' in part:
            # The descriptor's size: as the source disk had it, or the blocks the code fills
            size = part.get('dd_size') or (part['boot_bytes'] + unit - 1) // unit
            if size > 255 and not cd:
                print(f'  {part["file"]}: {size} blocks; the ROM reads at most 255 of a hard disk driver')
            descriptors.append((part.get('dd_order', 0), start, size, part['dd_type']))
        body += data
        start += blocks
    entries.append(Entry(count=count, start=start, blocks=volume_blocks, name='MacOS', kind='Apple_HFS',
                         status=STATUS_HFS))
    total = start + volume_blocks
    descriptors.sort()
    block0 = bytearray(BLOCK)
    struct.pack_into('>HHIHHIH', block0, 0, 0x4552, unit, total, 1, 1, 0, len(descriptors))
    for i, (_, first, blocks, dd_type) in enumerate(descriptors):
        struct.pack_into('>IHH', block0, 18 + i * 8, first, blocks, dd_type)
    with open(out, 'wb') as f, open(volume_path, 'rb') as source:
        f.write(block0.ljust(unit, b'\0'))
        for entry in entries:
            f.write(entry.pack().ljust(unit, b'\0'))
        f.write(b'\0' * ((MAP_BLOCKS - len(entries)) * unit))
        f.write(body)
        while True:
            chunk = source.read(1 << 20)
            if not chunk:
                break
            f.write(chunk)
        f.write(b'\0' * (volume_blocks * unit - volume_bytes))
    print(f'{out}: {total} blocks of {unit}, {len(descriptors)} driver(s) named in block 0, '
          f'{len(parts)} system partition(s), the volume at block {start}')
    if not cd and not any(kind == DD_ATA for _, _, _, kind in descriptors):
        print('  no driver of type 0701: the Beige G3 will not start from this disk')
    return 0


def show_map(f, spacing, unit, descriptors):
    entries = read_map(f, spacing)
    for index, entry in enumerate(entries):
        line = (f'  {index + 1}: {entry.kind:22} {entry.name:16} blocks {entry.start} +{entry.blocks}, '
                f'status {entry.status:08x}')
        if entry.boot_bytes or entry.checksum or entry.processor:
            line += (f', boot {entry.boot_bytes} bytes at {entry.boot_address:#x} entry {entry.boot_entry:#x}, '
                     f'processor "{entry.processor}"')
        if signature_text(entry.pad):
            line += f', signature {signature_text(entry.pad)}'
        if entry.boot_bytes and entry.kind.startswith('Apple_Driver'):
            f.seek(entry.start * unit)
            data = f.read(min(entry.blocks * unit, 0x10000))
            found = boot_checksum(data, entry.boot_bytes)
            line += (f', checksum {entry.checksum:04x} ' + ('ok' if found == entry.checksum
                                                             else f'BUT THE CODE ADDS UP TO {found:04x}'))
        print(line)
    for number, (first, _, kind) in enumerate(descriptors):
        if not any(entry.start == first and entry.kind.startswith('Apple_Driver') for entry in entries):
            print(f'  driver {number + 1} (type {kind:#06x}, block {first}) has no driver partition starting there')
    return len(entries)


def show(path):
    with open(path, 'rb') as f:
        block0 = f.read(BLOCK)
        signature, unit, blocks, dev_type, dev_id, data = struct.unpack('>HHIHHI', block0[:16])
        descriptors = read_descriptors(block0)
        print(f'block 0: signature {signature:04x}, {blocks} blocks of {unit}, device type {dev_type} id {dev_id}, '
              f'{len(descriptors)} driver(s)')
        for first, length, kind in descriptors:
            print(f'  driver at block {first}, {length} blocks, type {kind:#06x}')
        if signature != 0x4552:
            print('  not an Apple driver descriptor map')
        found = 0
        # A hard disk has one map, entries 512 bytes apart; a CD has that and one with entries 2048 bytes
        # apart for drives that read 2048-byte blocks, which is the one the ROM's CD loader follows
        for spacing in (BLOCK, 2048):
            f.seek(spacing)
            if f.read(2) == b'PM':
                print(f'partition map with entries {spacing} bytes apart:')
                found += show_map(f, spacing, unit if unit in (BLOCK, 2048) else spacing, descriptors)
        if not found:
            print('no partition map')
    return 0


# ---- drivers ----

def read_forks(path):
    """The resource fork of a Macintosh file as it may arrive: an AppleDouble file (unar's NAME.rsrc), a
    MacBinary file, the file's own fork on macOS (NAME/..namedfork/rsrc), or the bare fork."""
    candidates = [path]
    if not path.endswith('.rsrc'):
        candidates = [path + '.rsrc', os.path.join(path, '..namedfork', 'rsrc'), path]
    for candidate in candidates:
        try:
            data = open(candidate, 'rb').read()
        except OSError:
            continue
        if not data:
            continue
        if data[:4] == b'\x00\x05\x16\x07':
            return resource_fork_of(candidate), candidate
        if len(data) > 128 and data[0] == 0 and 0 < data[1] < 64 and data[74] == 0 and data[82] == 0:
            data_length, resource_length = struct.unpack('>II', data[83:91])
            start = 128 + data_length + (-data_length % 128)
            if resource_length and start + resource_length <= len(data):
                return data[start:start + resource_length], candidate
        if len(data) >= 16:
            data_offset, map_offset, data_length, map_length = struct.unpack('>IIII', data[:16])
            if data_offset + data_length <= len(data) and map_offset + map_length <= len(data) and map_length >= 28:
                return data, candidate
    return None, None


def all_resources(fork):
    """Every resource of a fork as (type, id, name, data)."""
    found = []
    data_offset, map_offset = struct.unpack('>II', fork[:8])
    type_list = map_offset + struct.unpack('>H', fork[map_offset + 24:map_offset + 26])[0]
    name_list = map_offset + struct.unpack('>H', fork[map_offset + 26:map_offset + 28])[0]
    count = (struct.unpack('>H', fork[type_list:type_list + 2])[0] + 1) & 0xFFFF
    for i in range(count):
        entry = type_list + 2 + i * 8
        kind, last, references = struct.unpack('>4sHH', fork[entry:entry + 8])
        for j in range(last + 1):
            ref = type_list + references + j * 12
            ident, name_offset = struct.unpack('>hH', fork[ref:ref + 4])
            at = data_offset + (struct.unpack('>I', fork[ref + 4:ref + 8])[0] & 0xFFFFFF)
            length = struct.unpack('>I', fork[at:at + 4])[0]
            name = ''
            if name_offset != 0xFFFF:
                at_name = name_list + name_offset
                name = fork[at_name + 1:at_name + 1 + fork[at_name]].decode('mac_roman')
            found.append((kind, ident, name, fork[at + 4:at + 4 + length]))
    return found


# Resource types every application has, which are not driver code
ORDINARY_TYPES = {b'CODE', b'PICT', b'ICON', b'ICN#', b'icl4', b'icl8', b'ics#', b'ics4', b'ics8', b'DLOG', b'DITL',
                  b'ALRT', b'MENU', b'MBAR', b'STR ', b'STR#', b'WIND', b'CNTL', b'BNDL', b'FREF', b'vers', b'SIZE',
                  b'cfrg', b'ppat', b'clut', b'cicn', b'snd ', b'TEXT', b'styl', b'hmnu', b'hdlg', b'dlgx', b'dctb',
                  b'actb', b'wctb', b'CURS', b'crsr', b'kind', b'open', b'aete', b'DATA', b'DREL', b'ZERO', b'CREL'}
# The patch pieces Technote 1189 names: patch drivers, patch descriptors, patch code
PATCH_TYPES = {b'ptDR', b'pDES', b'ptch'}
DRIVER_HINTS = (b'ATADisk', b'.ATA', b'ATA ', b'wiki', b'ATAPI', b'ATPI', b'.AppleCD', b'SCSI', b'CDvr')


def drivers(source, out):
    """Takes the disk driver pieces out of Apple's Drive Setup: every resource that is not an ordinary
    application resource goes to a file TYPE_ID.bin, and resources.txt says which is which. Which resource
    is the ATA disk driver is not documented anywhere that was found (Technote 1189 names only the patch
    types), so the choice is offered, not made: see docs/ppc/03-disk.md, section 10."""
    fork, origin = read_forks(source)
    if fork is None:
        print(f'{source}: no resource fork found (looked for {source}.rsrc as unar writes it, the file\'s own '
              f'fork, MacBinary and a bare fork)')
        return 1
    os.makedirs(out, exist_ok=True)
    lines = [f'Resources of {origin} that are not ordinary application resources.',
             'kind: "patch" is a type Technote 1189 names; "candidate" is large enough to be a driver;',
             '"hint" lists the tell-tale strings found in it.', '']
    candidates = []
    count = 0
    for kind, ident, name, data in sorted(all_resources(fork)):
        if kind in ORDINARY_TYPES:
            continue
        type_text = ''.join(chr(c) if 48 <= c < 127 and chr(c) not in '/\\:' else f'%{c:02x}' for c in kind)
        file_name = f'{type_text}_{ident}.bin'
        with open(os.path.join(out, file_name), 'wb') as f:
            f.write(data)
        count += 1
        hints = [hint.decode() for hint in DRIVER_HINTS if hint in data]
        what = 'patch' if kind in PATCH_TYPES else ('candidate' if len(data) >= 2048 else 'small')
        lines.append(f'{file_name:24} {len(data):7} bytes  {what:9}  name "{name}"  checksum '
                     f'{boot_checksum(data, len(data)):04x}  hint {", ".join(hints) or "-"}')
        if what == 'candidate' and any(hint in data for hint in (b'ATADisk', b'wiki', b'.ATA')):
            candidates.append(file_name)
    with open(os.path.join(out, 'resources.txt'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    print('\n'.join(lines[4:]))
    print(f'{out}: {count} resource(s) written, the list in resources.txt')
    if candidates:
        print('  likely the ATA disk driver: ' + ', '.join(candidates))
        print(f'  to try one: mkdisk.py disk OUT.img VOLUME.hfs --driver {os.path.join(out, candidates[0])}'
              f':Apple_Driver_ATA:0x0701:wiki')
    else:
        print('  nothing in it looks like an ATA disk driver; is this Drive Setup, with its resource fork?')
    return 0 if candidates else 1


def main(argv):
    if len(argv) >= 3 and argv[1] == 'check':
        return check(argv[2])
    if len(argv) >= 7 and argv[1] == 'volume':
        top = None
        if '--top' in argv:
            top = argv[argv.index('--top') + 1].split('/')
        return volume(argv[2], int(argv[3]), argv[4], argv[5], argv[6], top)
    options = {}
    words = []
    position = 2
    while position < len(argv):
        word = argv[position]
        if word in ('--driver', '--drivers', '--out') and position + 1 < len(argv):
            options.setdefault(word, []).append(argv[position + 1])
            position += 2
        elif word == '--cd':
            options[word] = True
            position += 1
        else:
            words.append(word)
            position += 1
    if len(words) == 2 and argv[1] == 'disk':
        return disk(words[0], words[1], (options.get('--drivers') or [None])[-1], options.get('--driver', []),
                    '--cd' in options)
    if len(words) == 1 and argv[1] == 'show':
        return show(words[0])
    if len(words) == 1 and argv[1] == 'lift' and '--out' in options:
        return lift(words[0], options['--out'][-1])
    if len(words) == 1 and argv[1] == 'drivers' and '--out' in options:
        return drivers(words[0], options['--out'][-1])
    if len(words) == 1 and argv[1] == 'stub':
        with open(words[0], 'wb') as f:
            f.write(STUB)
        print(f'{words[0]}: a driver of {len(STUB)} bytes that does nothing')
        return 0
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv))
