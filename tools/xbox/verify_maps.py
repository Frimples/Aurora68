from pathlib import Path
import re,tempfile,subprocess as sp,urllib.request
w=Path(__file__).resolve().parent
ref='56b538d951300bf804f6631738603c5eb14c04f0'
with tempfile.TemporaryDirectory() as td:
    out=Path(td); files=[]
    for name in ('xbxs','xbe2_ble','xb1s_linux'):
        doc=urllib.request.urlopen(f'https://raw.githubusercontent.com/atar-axis/xpadneo/{ref}/docs/descriptors/{name}.md',timeout=15).read().decode()
        raw=[]
        for l in doc.split(chr(96)*3)[1].splitlines():
            l=re.sub(r'^[0-9a-fA-F]{8}:\s*','',l).strip()
            if re.fullmatch(r'(?:[0-9a-fA-F]{2}\s*)+',l): raw.extend(bytes.fromhex(l))
        assert len(raw)>=200,(name,len(raw))
        file=out/(name+'.hid');file.write_bytes(bytes(raw));files.append(file)
    sp.run(['cc','-O2','-Wall','-Wextra','-Werror','-I'+str(w.parents[1]/'emu68/src/alice/bt'),w/'check_pad.c','-o',out/'check'],check=True)
    sp.run([out/'check',*files],check=True)
