"""Build both Macintosh code resources and package them as MacBinary II."""
import os,re,sys,struct,subprocess as sp
from pathlib import Path
here=Path(__file__).resolve().parent

repo=Path(sys.argv[1]).resolve()
tool=Path(sys.argv[2]).resolve()/'bin/m68k-apple-macos-gcc'
out=Path(sys.argv[3]).resolve() if len(sys.argv)>3 else repo/'mac/build/xbox'
out.mkdir(parents=True,exist_ok=True)
os.chdir(out)
sys.path.insert(0,str(repo/'tools/mac'))
from rsrc import ResourceFork,macbinary
table=(repo/'mac/piinput.s').read_text().split('usb_to_mac:\n')[1].split('\n\n')[0]
codes=[]
for line in table.splitlines():
    if '.byte' in line: codes+=re.findall('0x[0-9A-Fa-f]+',line.split('|')[0])
assert len(codes)>=224
(out/'keytable.h').write_text('static const unsigned char usb_to_mac[]={'+','.join(codes)+'};\n')
def compile(name,entry,source):
    args=[str(tool),'-m68020','-Os','-mpcrel','-ffunction-sections','-fdata-sections',
          '-Wno-multichar','-Wl,--mac-flat','-Wl,-e'+entry,'-Wl,-gc-sections','-I'+str(out),'-I'+str(repo/'emu68/src/alice/bt'),str(here/source),'-o',name]
    sp.run(args,check=True)
    return Path(name).read_bytes()
init=compile('init.flat','XboxInit','extension.c')
code=compile('panel.flat','XBOXPANEL','panel.c')
def write(name,typ,rf,flags=0):
    Path(name+'.bin').write_bytes(macbinary(name,typ,b'Xpad',b'',rf.build(),finder_flags=flags))
rf=ResourceFork(); rf.add(b'INIT',128,init,attrs=0x58); write('Xbox Input',b'INIT',rf)
rf=ResourceFork(); rid=-4064
def add(k,d): rf.add(k,rid,d)
add(b'cdev',code)
add(b'mach',struct.pack('>HH',0xffff,0))
add(b'nrct',struct.pack('>Hhhhh',1,-1,87,217,416))
items=[
(136,(7,8,25,326),'Controller status'),
(136,(32,8,50,325),'Controller binding'),
(4,(55,8,76,77),'Previous'),(4,(55,83,76,140),'Next'),
(4,(55,147,76,224),'Bind key'),(4,(55,231,76,301),'Clear'),
(5,(85,8,103,285),'Send keyboard input to games'),
(136,(112,8,132,204),'Stick threshold'),
(4,(109,215,131,250),'-'),(4,(109,258,131,294),'+'),
(4,(155,215,178,301),'Save'),
(136,(186,8,207,323),'Select a control and click Bind key.'),
(4,(155,8,178,98),'Defaults'),(4,(155,105,178,202),'MacUAE'),(4,(132,8,152,98),'Rumble')]
packed=bytearray(struct.pack('>H',len(items)-1))
for kind,rect,label in items:
    s=label.encode('mac_roman')
    top,left,bottom,right=rect
    rect=(top-1,left+87,bottom-1,right+87)
    packed+=struct.pack('>IhhhhBB',0,*rect,kind,len(s))+s
    if len(packed)%2: packed+=b'\0'
add(b'DITL',bytes(packed))
# A monochrome gamepad icon and its transparency mask.
pixels=[]; mask=[]
for y in range(32):
    row=alpha=0
    for x in range(32):
        shell=6<=y<=24 and (3<=x<=28) and not (y>=20 and 10<=x<=21)
        ink=shell and (x in (3,28) or y in (6,24) or (y==19 and 10<=x<=21) or
                       (x in (9,10) and 10<=y<=16) or (y in (12,13) and 7<=x<=12) or
                       (x-23)**2+(y-11)**2<=3 or (x-20)**2+(y-15)**2<=3)
        row=(row<<1)|ink; alpha=(alpha<<1)|shell
    pixels.append(row); mask.append(alpha)
add(b'ICN#',struct.pack('>64I',*(pixels+mask)))
add(b'FREF',b'cdev\0\0\0')
add(b'BNDL',b'Xpad'+struct.pack('>HH',0,1)+b'ICN#'+struct.pack('>HHh',0,0,rid)+b'FREF'+struct.pack('>HHh',0,0,rid))
rf.add(b'Xpad',0,b'\x01\x00'); write('Xbox Controller',b'cdev',rf,0x2000)
