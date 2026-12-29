# Pi 4B Bluetooth input test

The main `cr86.img` (4355bbdb) contains the verified BCM4345C0 controller firmware. The target is a Bluetooth keyboard or mouse. Keep a wired USB or ADB input device connected until you have confirmed pairing and reconnect. This test does not enable Bluetooth audio.

## Start with the right setup

* **HDMI-only Solo**. Complete [the Finder boot test](https://github.com/Frimples/Aurora68/blob/cr86/pi4/cr86/SOLO.md) first. That command line enables Bluetooth by default. If you need the Mac app, copy `Bluetooth/BT86.DSK` to the FAT root beside the System image after shutting down. With automatic discovery, open **BT Tools** in Finder. If using `mac.image=` explicitly, include `BT86.DSK` after the System filename separated by a comma. Keep the System image first.
* **Physical SE**. Keep the SE declaration ROM, original boot container and existing disk settings. Open **Aurora68 Bluetooth** in the Aurora68 applications volume under **Aurora68 > Network** when installed. Direct-mapped drives skip discovery of extra SD disk images. If needed, open the supplied BT Tools image through an already working USB image drive or transfer `Bluetooth/Aurora68-Bluetooth.bin` and decode it as MacBinary on the Mac.
* **Existing custom command lines**. Check the active file specified by `cmdline=` in `config.txt`, otherwise `cmdline.txt`. Remove `bt=off`. The default scan policy is `bt.scan=auto`. Keep Bluetooth on its usual UART. Remove any `dtoverlay=disable-bt` override on a test copy. Leave your other settings alone.

Optional offline helper for a custom setup. Work in a private folder with a copy of the active command file. Run `python3 btsetup.py q61.txt` from the extracted Bluetooth directory, substituting your file path. On Windows use `py -3`. The helper creates a new `q86bt.txt` with automatic scanning and leaves its input alone. Keep it private because it inherits your original settings. Copy the result to the root and select `cmdline=q86bt.txt` in the active Pi 4 section. Restore the previous command file selection to roll back.

## Pair and reconnect

1. Open Aurora68 Bluetooth. Check for **READY** before starting a scan.
2. Put just the intended device into pairing mode. Press **S** and allow about ten seconds. Press **R** to refresh if needed.
3. Press **P**, then select the number of the device you recognize. Follow any passkey prompt on the intended keyboard. Use **C** with the paired device number to reconnect. Test typing or pointer motion. **F** forgets a device and **Q** quits.
4. For a private reconnect test, CR86 on the Pi 4 does not persist `pairings.txt` automatically. If the private local log shows a paired device and a `bt.dev=` word for it, keep that word private. To retain that pairing on the same Pi, append its complete word once to the active single-line command file and remove any automatic pairing option. Reboot and verify reconnect. Remove the word to undo this. Keep this card private.

**Privacy**. Boot arguments, pairing keys, passkeys, network information and remote access credentials can appear in logs or photos. Never upload a whole log or command file. Share only redacted status lines. Stop periodic log writes after diagnosis with `mac.logsave=0`. Keep previous logs private too.

## If READY never appears

If the log shows reset succeeded but `no valid version reply (1001)`, the controller failed before patch loading. This happened on an earlier physical SE test. Record the build ID, Bluetooth state and error only. USB or ADB remains the fallback. Controller initialization, real pairing and reconnect need testing on hardware. A simulated Bluetooth response is not evidence of a physical connection.
