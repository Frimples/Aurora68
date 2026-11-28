# Bluetooth Xbox controllers on System 7

Pair a Bluetooth-capable Xbox controller from Aurora's Bluetooth menu. The Xbox Input extension loads the saved mapping. The Xbox Controller control panel shows connection status, lets you change key bindings and stick thresholds, and offers a keypad preset for MacUAE. Compatible software can also read analog controls through the interface in XboxInput.h.

## Build and install

1. Build the Aurora kernel using the repository's usual build procedure. Build the Bluetooth menu utility with `make -C mac build/Aurora68-Bluetooth.bin`.
2. From the repository root, run `python3 mac/xbox/build_mac.py . /path/to/Retro68/toolchain`. It writes MacBinary files to mac/build/xbox. An optional third argument selects another output directory.
3. Import Xbox Input.bin into System Folder:Extensions and Xbox Controller.bin into System Folder:Control Panels with a MacBinary-aware tool. Install the rebuilt Bluetooth utility and kernel for the same revision.
4. The kernel reads a 16-byte host identity from bt-host.id in the FAT boot partition root. For a new installation, create it once on a trusted computer using the command below with the boot partition as the working directory. The exclusive create preserves any existing identity. Retain this private file across updates.

```sh
python3 -c 'import secrets; from pathlib import Path; f=Path("bt-host.id").open("xb"); f.write(secrets.token_bytes(16)); f.close()'
```

After restart, put the controller into pairing mode and select it in the Bluetooth menu. Open Xbox Controller, choose a profile and press Save. The extension restores the profile on subsequent starts.

## Verification

Run `tools/xbox/test.sh` for transport, negotiated pairing, report subscription and stick/button replay. Run `python3 tools/xbox/verify_maps.py` for One S, Elite Series 2 and Series X|S descriptors. The latter fetches pinned descriptor descriptions from xpadneo. The 283-byte fixture is a HID descriptor and contains no bonding material.

The v0.17-based build paired and produced working input on one physical Macintosh SE. One S, Elite and Series descriptor coverage is from replay. Physical rumble, reconnect across power cycles, and compatibility with every controller firmware still need hardware confirmation. Games that accept keyboard input can use the mapping directly.
