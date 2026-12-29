# SPDX-License-Identifier: MPL-2.0
import subprocess as sp, json, shlex, hashlib, pathlib,sys,os
from pathlib import Path
os.chdir(Path(__file__).resolve().parent)
dst=Path.cwd()
base=dst.parent
b=base/'build'
sim=len(sys.argv)>1 and sys.argv[1]=='sim'
name='simcr86' if sim else 'cr86'
def run(args,cwd=b):
 sp.run(args,cwd=cwd,check=True)
sources = sorted([*Path('src').rglob('*.h'), *Path('src').rglob('*.c')])
digest = sp.check_output(['sha256sum', *sources])
Path(name+'.inputs').write_bytes(digest)
ident = '4355bbdb' if digest == Path('sources.sha256').read_bytes() else hashlib.sha256(digest).hexdigest()[:8]
link=shlex.split((b/'CMakeFiles/Emu68.elf.dir/link.txt').read_text())
commands=json.load(open(b/'compile_commands.json'))
from concurrent.futures import ThreadPoolExecutor
pool=ThreadPoolExecutor(4)
jobs=[]
for src in sorted((dst/'src').glob('*.c')):
 add=src.name=='x39.c'
 key='psmac_usb.c' if add else src.name
 entry,=[a for a in commands if a['file'].endswith('/'+key)]
 args=shlex.split(entry['command'])
 obj=args[args.index('-o')+1]
 out=str(dst/(name+'-'+src.stem+'.o'))
 args[args.index(obj)]=out
 args[args.index(entry['file'])]=str(src)
 if add:
  link.insert(link.index(str(dst/(name+'-psmac_usb.o'))),out)
  args+=['-iquote',str(base/'kernel/emu68/src/alice'),'-iquote',str(base/'kernel/emu68/src/alice/xhci')]
 else:link[link.index(obj)]=out
 args+=['-iquote',str(dst/'src'),'-iquote',str(Path(entry['file']).parent),'-DD23_ID="'+ident+'"']
 if sim:args+=['-DD23_SIM=1']
 jobs.append(pool.submit(run,args))
for job in jobs:job.result()
pool.shutdown()
link[link.index('-o')+1]=str(dst/(name+'.elf'))
link=['-Wl,-Map,'+str(dst/(name+'.map')) if i.startswith('-Wl,-Map,') else i for i in link]
# Match the script's 4 KiB code/data alignment, including the host test build.
link.insert(1,'-Wl,-z,max-page-size=4096')
run(link)
run(['aarch64-linux-gnu-objcopy','-O','binary',name+'.elf',name+'.img'],dst)
run(['python3','isolation.py',name+'.elf'],dst)
image=Path(name+'.img').read_bytes()
assert (b'CR86 '+ident.encode()+b' ') in image
assert (b'D23TEST' in image)==sim
values = Path('src/firmware42.h').read_text().split('{')[1].split('}')[0].strip().rstrip(',')
fw = bytes(map(int, values.split(','))) if values else b''
assert not fw or hashlib.sha256(fw).hexdigest()=='51c45e77ddad91a19e96dc8fb75295b2087c279940df2634b23baf71b6dea42c'
if fw:
    assert image.count(fw) == 1
else:
    # The diagnostic string may remain, so check the actual ELF object size.
    symbols = sp.check_output(['aarch64-linux-gnu-readelf', '-Ws', name+'.elf'], text=True)
    assert all(int(line.split()[2], 0) == 0 for line in symbols.splitlines() if line.endswith(' fw42'))
assert b'[BT43] manual nRTS' in image
assert b'/cr47/mount/' in image and (b'SIM47' in image)==sim
assert b'/cr46/floppy' in image and b'/cr46/scsi' in image and (b'SIM46' in image)==sim
assert b'/cr45/scan' in image and (b'SIM45' in image)==sim
assert (b'SIM44' in image)==sim
assert b'/cr44/floppy/on' in image and b'/cr44/scsi/on' in image
assert (b'SIM RTS43' in image)==(sim and bool(fw))
assert (b'SIM HCI42' in image)==(sim and bool(fw))
assert b'[BUF54]' in image
assert b'[LIVE] fixture' not in image
print(name,ident,hashlib.sha256(image).hexdigest())
