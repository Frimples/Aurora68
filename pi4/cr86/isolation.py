import subprocess,sys,re
from pathlib import Path
elf=Path(sys.argv[1])
for symbol in ('psmac_gpio_on_ext_reset','psmac_gpio_init','psmac_gpio_read','psmac_gpio_write','psmac_gpio_pulse_reset','psmac_gpio_ipl','psmac_gpio_ipl_zero','psmac_gpio_jtag'):
 text=subprocess.check_output(['aarch64-linux-gnu-objdump','-d','--disassemble='+symbol,elf],text=True)
 instructions=re.findall(r'^\s*[0-9a-f]+:\s+[0-9a-f]+\s+(\w+)',text,re.M)
 assert instructions and all(op in ('mov','movz','movn','ret','nop','bti') for op in instructions) and 'ret' in instructions, symbol
print('PASS no memory access or outbound calls in linked GPIO control, transfer, IPL and JTAG entry points')
