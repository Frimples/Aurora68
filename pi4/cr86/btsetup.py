#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Make a separate Bluetooth command line for a Pi 4B. No in-place edits."""
import argparse
import os
from pathlib import Path

def prepare(original):
    lines = [line for line in original.splitlines() if line.strip()]
    if len(lines) != 1 or b'\0' in original or lines[0].startswith(b'\xef\xbb\xbf'):
        raise ValueError("Expected one nonempty command line without a BOM")
    words = lines[0].split()
    if any(w.startswith((b'bt.pair=',b'mac.btsim=')) for w in words):
        raise ValueError("Review and remove existing auto-pair or simulated Bluetooth options first")
    result = [w for w in words if not w.startswith((b'bt=',b'bt.scan='))]
    result.append(b'bt.scan=auto')
    return b' '.join(result) + b'\n'

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('command_file',type=Path,help='Private copy of active cmdline.txt or custom command file')
    ap.add_argument('--out',type=Path,default=Path('q86bt.txt'))
    args=ap.parse_args()
    try:
        data=prepare(args.command_file.read_bytes())
        fd=os.open(args.out,os.O_CREAT|os.O_WRONLY|os.O_EXCL,0o600)
        with os.fdopen(fd,'wb') as f:
            f.write(data)
        if args.out.read_bytes()!=data:
            raise ValueError('Read-back failed')
    except (ValueError,OSError) as err:
        ap.exit(1,str(err)+'\n')
    print('Created',args.out.name,'- keep this file private. Select it with cmdline= in config.txt.')

if __name__=='__main__':
    main()
