# Mac-side pieces for Aurora68: 68k assembly (GNU binutils for m68k) packaged with tools/mac/*.py.
#   make            builds the drivers, the declaration ROMs, the extensions and the applications (build/Aurora68-*.bin:
#                   the programs are "Aurora68 Play", "Aurora68 Display"... since 21 November 2026, PiPlay, PiDisplay... before;
#                   their icons come from tools/mac/mkicons.py)
#   The declaration ROM (build/psmac.declrom) carries the .PiDisk, .Network_EtherNet_PiStorm and .PiInput drivers,
#   and PiDisk's boot record (pidisk_boot.s), which lets an image on the card be the startup disk.
#   make check     compares the struct offsets in enet.s with emu68/src/alice/alice_net.h; host tests (USB frames, the USB host channel's halt bits and keyboard watch, EDID, Aurora68 Play's
#                  shared core in play/core: its radio parser, station list, devices and every other part, on the host, on the real
#                  music server's answers and, where qemu-m68k is installed, as a 68020 big-endian program; the card's codecs;
#                  the kernel's FAT/exFAT reader and its HFS view: tools/fatfs_test.sh, tools/hfsview_test.sh;
#                  Aurora68 Recovery's cmdline.txt word editor: tools/cmdline_test.sh; its options table, one-shot
#                  debug start and report bundle's scrubbing, and the page's header: tools/diag_test.sh; its access point's DHCP server, DNS
#                  answerer and the firmware's SoftAP sequence: tools/apnet_test.sh; the remote control's IPv4 on the shared
#                  WiFi address (ARP answers and probes, the card's remembered address, pings): tools/ip_test.sh; the bus check's verdicts
#                  against a simulated board with faults: tools/buscheck_test.c; MPEG-1 in QuickTime, the import's indexer
#                  and the card's MPEG-1 and MP2 decoders against FFmpeg: tools/mpg1_test.sh; the HDMI splash drawn at every
#                  screen size, and its logo's header against docs/img/aurora68-logo.svg: tools/splash_test.sh; Aurora68 Status's
#                  numbers and its status-page offsets against alice_status.h, on the host and as a 68020 program:
#                  tools/pistatus_test.c, tools/pistatus_m68k.sh; the PC card and the Apple II card with their libraries where
#                  AURORA86_DIR / AURORA65_DIR say where: tools/pccard_test.sh, tools/a2card_test.sh; the guest scheduler's
#                  rule: tools/guest_test.c; the virtual SCSI devices' 5380 and commands: tools/scsidev_test.c; the SE board's
#                  virtual ADB keyboard and mouse against a model of the transceiver and of the ROM's ADB Manager: tools/adb_test.sh;
#                  the A/UX network card's DP8390 driven as A/UX's ae6 driver drives it: tools/aux/etalk_test.sh)
#   make install IMG=path/to/volume.img [PART=n]   the extensions into the System Folder of an HFS image, the programs into its Aurora68 folder
AS      = m68k-linux-gnu-as -m68020
OBJCOPY = m68k-linux-gnu-objcopy
PY      = python3
B       = build
ICONS   = ../tools/mac/mkicons.py
# Aurora68 Play's core, shared with the macOS Play (play/core/README.md, 22 November 2026): portable C both Plays compile
CORE     = ../play/core
CORE_SRC = $(wildcard $(CORE)/*.c)
CORE_H   = $(wildcard $(CORE)/include/*.h)
SANITIZE ?= -fsanitize=address,undefined

all: $(B)/psmac-se.declrom $(B)/Aurora68-Machine.bin $(B)/Aurora68-Disk.bin $(B)/Aurora68-Network.bin $(B)/Aurora68-WiFi.bin $(B)/Aurora68-Bluetooth.bin $(B)/Aurora68-Status.bin $(B)/Aurora68-Ping.bin $(B)/Aurora68-Screens.bin $(B)/Aurora68-Colour.bin $(B)/Aurora68-Log.bin $(B)/Aurora68-Depth.bin $(B)/Aurora68-MenuExtras.bin $(B)/Aurora68-Mouse.bin $(B)/Aurora68-Keyboard.bin $(B)/Aurora68-ScreenSetup.bin $(B)/Aurora68-Display.bin $(B)/Aurora68-Sound.bin $(B)/Aurora68-Slots.bin $(B)/Aurora68-Play.bin $(B)/Aurora68-Agent.bin $(B)/Aurora68-VideoDecoder.bin $(B)/Aurora68-Video.bin $(B)/Aurora68-PC.bin $(B)/Aurora68-AppleII.bin $(B)/psmac.declrom $(B)/psmac_wifi.declrom $(B)/psmac_wifi_video.declrom declrom-sizes declrom-wifi-sizes declrom-se-sizes

$(B)/%.o: %.s
	@mkdir -p $(B)
	$(AS) -o $@ $<

$(B)/%.bin.raw: $(B)/%.o
	$(OBJCOPY) -O binary -j .text $< $@

$(B)/Aurora68-Disk.bin: $(B)/pidisk.bin.raw $(B)/pidisk_init.bin.raw ../tools/mac/mkinit.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/mkinit.py --drvr $(B)/pidisk.bin.raw --init $(B)/pidisk_init.bin.raw --name "Aurora68 Disk" --icons disk -o $@

$(B)/Aurora68-Machine.bin: $(B)/pimach.bin.raw ../tools/mac/mkinit.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/mkinit.py --init $(B)/pimach.bin.raw --name "Aurora68 Machine" --icons machine -o $@

# the sound card as the Sound Manager 3 output device (docs/09, "Sound through HDMI"). Its Mac name was
# "Sound PiStorm", which sorts after "Sound Manager"; "Aurora68 Sound" (21 November 2026) sorts before it,
# so the extension waits for the Sound Manager 3.0 by itself (mac/pisound.s, "Waiting for the Sound Manager")
# the sound card's icon for the Sound control panel's Sound Out list (pisound.s .incbin: the 'sound' ICN#'s picture)
$(B)/sound_icon.bin: $(ICONS)
	@mkdir -p $(B)
	$(PY) -c "import sys; sys.path.insert(0, '../tools/mac'); from mkicons import family; open('$@', 'wb').write(family('sound')[b'ICN#'][:128])"
$(B)/pisound.o: $(B)/sound_icon.bin
$(B)/Aurora68-Sound.bin: $(B)/pisound.bin.raw ../tools/mac/mkinit.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/mkinit.py --init $(B)/pisound.bin.raw --name "Aurora68 Sound" --icons sound -o $@

# the exact FPU's check from the 68k's side, for the testbed (issue #27; not in the release): make fputest
.PHONY: fputest fputest-speed
fputest: $(B)/Aurora68-FPUTest.bin
$(B)/fputest.o: fputest.s
	@mkdir -p $(B)
	$(AS) -m68881 -o $@ $<
fputest-speed:
	@mkdir -p $(B)
	$(AS) -m68881 --defsym SPEEDONLY=1 -o $(B)/fputest-speed.o fputest.s
	$(OBJCOPY) -O binary -j .text $(B)/fputest-speed.o $(B)/fputest-speed.bin.raw
	$(PY) ../tools/mac/mkinit.py --init $(B)/fputest-speed.bin.raw --name "Aurora68 FPU Test" --icons machine -o $(B)/Aurora68-FPUTest-speed.bin
$(B)/Aurora68-FPUTest.bin: $(B)/fputest.bin.raw ../tools/mac/mkinit.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/mkinit.py --init $(B)/fputest.bin.raw --name "Aurora68 FPU Test" --icons machine -o $@

# the 68030 MMU under mac.mmu=full (docs/23-mmu.md; not in the release): make mmutest, then
#   ROM=mac/build/mmutest.rom tools/run-solo.sh 60 mac.mmu=full     -> "[MAC] MMU test: N passed, 0 failed, ..."
# (the count grows with the cases; section 12 of docs/23 gives the current one). mmutest-halt.rom adds T25 at the
# end, an exception whose frame cannot be pushed: the log must show the double bus fault and the 68030 halted.
# Bare test ROMs: no Apple software involved
.PHONY: mmutest
mmutest: $(B)/mmutest.rom $(B)/mmutest-halt.rom
$(B)/mmutest.rom: mmutest.s
	@mkdir -p $(B)
	m68k-linux-gnu-as -m68030 -m68881 -o $(B)/mmutest.o $<
	$(OBJCOPY) -O binary -j .text $(B)/mmutest.o $@
$(B)/mmutest-halt.rom: mmutest.s
	@mkdir -p $(B)
	m68k-linux-gnu-as -m68030 -m68881 --defsym HALTTEST=1 -o $(B)/mmutest-halt.o $<
	$(OBJCOPY) -O binary -j .text $(B)/mmutest-halt.o $@

# System 7's Virtual Memory from an application under mac.mmu=full (docs/23-mmu.md, phase 2; not in the release):
# make vmtest, then put build/Aurora68-VMTest.bin on a test image with VM on; it allocates 24 MB in a 26 MB partition
.PHONY: vmtest
vmtest: $(B)/Aurora68-VMTest.bin
$(B)/Aurora68-VMTest.bin: $(B)/vmtest.bin.raw ../tools/mac/mkapp.py ../tools/mac/rsrc.py
	$(PY) ../tools/mac/mkapp.py --code $(B)/vmtest.bin.raw --name "Aurora68 VM Test" --creator A68V --size 26624 -o $@

# the same extension answering another machine type (for experiments): make pimach-variant MACH=11
pimach-variant: pimach.s
	@mkdir -p $(B)
	$(AS) --defsym MACH=$(MACH) -o $(B)/pimach$(MACH).o pimach.s
	m68k-linux-gnu-objcopy -O binary -j .text $(B)/pimach$(MACH).o $(B)/pimach$(MACH).bin.raw
	$(PY) ../tools/mac/mkinit.py --init $(B)/pimach$(MACH).bin.raw --name "Aurora68 Machine" --icons machine -o $(B)/Aurora68-Machine$(MACH).bin

$(B)/Aurora68-Network.bin: $(B)/pinet.bin.raw ../tools/mac/mkapp.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/mkapp.py --code $(B)/pinet.bin.raw --name "Aurora68 Network" --creator PINT --icons network -o $@

$(B)/Aurora68-WiFi.bin: $(B)/piwifi.bin.raw ../tools/mac/mkapp.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/mkapp.py --code $(B)/piwifi.bin.raw --name "Aurora68 Wi-Fi" --creator PIWF --icons wifi -o $@

$(B)/Aurora68-Bluetooth.bin: $(B)/piblue.bin.raw ../tools/mac/mkapp.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/mkapp.py --code $(B)/piblue.bin.raw --name "Aurora68 Bluetooth" --creator PIBL --icons bluetooth -o $@

$(B)/Aurora68-Screens.bin: $(B)/piscreens.bin.raw ../tools/mac/mkapp.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/mkapp.py --code $(B)/piscreens.bin.raw --name "Aurora68 Screens" --creator PISC --icons screens -o $@

$(B)/Aurora68-Colour.bin: $(B)/picolor.bin.raw ../tools/mac/mkapp.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/mkapp.py --code $(B)/picolor.bin.raw --name "Aurora68 Colour" --creator PICO --icons colour -o $@

# DisposeTest: a pointer and a handle disposed of once too often above 16 MB (docs/08 item 78). A test,
# not part of `all`: it fills a few bytes of memory that are not its own for the length of one call
.PHONY: DisposeTest
DisposeTest: $(B)/DisposeTest.bin
$(B)/DisposeTest.bin: $(B)/disptest.bin.raw ../tools/mac/mkapp.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/mkapp.py --code $(B)/disptest.bin.raw --name DisposeTest --creator PIDT -o $@

# Mach Test: what Gestalt 'mach' and SysEnvirons answer a program, under the three names Aurora68 Machine tells apart
# (mac/machtest.s, docs/08 item 150). A test, not part of `all`: make machtest
.PHONY: machtest
machtest: $(B)/MachTest.bin $(B)/MachTest-AUX.bin $(B)/MachTest-SASH.bin
$(B)/MachTest.bin: $(B)/machtest.bin.raw ../tools/mac/mkapp.py ../tools/mac/rsrc.py
	$(PY) ../tools/mac/mkapp.py --code $(B)/machtest.bin.raw --name "Mach Test" --creator PIMT --owner -o $@
$(B)/MachTest-AUX.bin: $(B)/machtest.bin.raw ../tools/mac/mkapp.py ../tools/mac/rsrc.py
	$(PY) ../tools/mac/mkapp.py --code $(B)/machtest.bin.raw --name "A/UX Startup" --creator SASH -o $@
$(B)/MachTest-SASH.bin: $(B)/machtest.bin.raw ../tools/mac/mkapp.py ../tools/mac/rsrc.py
	$(PY) ../tools/mac/mkapp.py --code $(B)/machtest.bin.raw --name "Renamed Startup" --creator SASH --owner -o $@

# FontWidth: Times 11 (TrueType) and 12 (bitmap) measured and drawn, logged for comparing launches
# (docs/08 item 170). A test, not part of `all`
.PHONY: FontWidth
FontWidth: $(B)/FontWidth.bin
$(B)/FontWidth.bin: $(B)/fontwidth.bin.raw ../tools/mac/mkapp.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/mkapp.py --code $(B)/fontwidth.bin.raw --name FontWidth --creator PIFW -o $@

# PiPing's peer: the address it pings (the testbed's host peer by default; make PEER=192.168.0.1 for a real gateway)
PEER ?= 192.168.68.1
PEER_HEX = $(shell printf '0x%02x%02x%02x%02x' $(subst ., ,$(PEER)))
.PHONY: peer-inc
$(B)/piping_peer.inc: peer-inc | $(B)
	@printf '\t.byte %d\n\t.ascii "Ping %s ... "\n' $(shell printf 'Ping %s ... ' "$(PEER)" | wc -c) "$(PEER)" > $@
$(B)/piping.o: piping.s $(B)/piping_peer.inc
	$(AS) --defsym PEER_IP=$(PEER_HEX) -I$(B) -o $@ $<
$(B)/Aurora68-Ping.bin: $(B)/piping.bin.raw ../tools/mac/mkapp.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/mkapp.py --code $(B)/piping.bin.raw --name "Aurora68 Ping" --creator PIPG --icons ping -o $@

# the WiFi driver: the Ethernet source assembled for unit 0
$(B)/enet_wifi.o: enet.s
	@mkdir -p $(B)
	$(AS) --defsym WIFI=1 -o $@ $<

$(B)/psmac.declrom: $(B)/pidisk.bin.raw $(B)/pidisk_boot.bin.raw $(B)/enet.bin.raw $(B)/enet_wifi.bin.raw $(B)/piinput.bin.raw $(B)/pivideo.bin.raw ../tools/mac/mkdeclrom.py ../tools/mac/declrom.py
	$(PY) ../tools/mac/mkdeclrom.py --pidisk $(B)/pidisk.bin.raw --boot $(B)/pidisk_boot.bin.raw --enet $(B)/enet.bin.raw --wifi $(B)/enet_wifi.bin.raw --input $(B)/piinput.bin.raw --video $(B)/pivideo.bin.raw -o $@

# the same card for other screen sizes: the kernel takes psmac-WxH.declrom from the container when the
# second display has that size (mac.screen=WxH, or the VideoCore's own size)
# 2560x1440 (20 November 2026): on a Pi 3 at 30 Hz only (CVT reduced blanking, hdmi_cvt in config.txt;
# 60 Hz needs a 241 MHz pixel clock, docs/10 "2560 by 1440"); its big frame buffer region is 15 MiB
RESES = 512x342 800x600 1024x768 1280x720 1280x1024 1920x1080 1920x1200 2560x1440
declrom-sizes: $(B)/pidisk.bin.raw $(B)/pidisk_boot.bin.raw $(B)/enet.bin.raw $(B)/enet_wifi.bin.raw $(B)/piinput.bin.raw $(B)/pivideo.bin.raw
	for r in $(RESES); do $(PY) ../tools/mac/mkdeclrom.py --pidisk $(B)/pidisk.bin.raw --boot $(B)/pidisk_boot.bin.raw --enet $(B)/enet.bin.raw --wifi $(B)/enet_wifi.bin.raw --input $(B)/piinput.bin.raw --video $(B)/pivideo.bin.raw --res $$r -o $(B)/psmac-$$r.declrom; done
# and each size once more with the WiFi as the only network card, like psmac_wifi_video.declrom below: a
# Pi 3 has no driven wired Ethernet, and MacTCP and Riptide take the first Ethernet-type sResource they
# find. The size stays at the end of the name (psmac-wifi-1920x1080.declrom), where the kernel reads it
declrom-wifi-sizes: $(B)/pidisk.bin.raw $(B)/pidisk_boot.bin.raw $(B)/enet_wifi.bin.raw $(B)/piinput.bin.raw $(B)/pivideo.bin.raw
	for r in $(RESES); do $(PY) ../tools/mac/mkdeclrom.py --pidisk $(B)/pidisk.bin.raw --boot $(B)/pidisk_boot.bin.raw --wifi $(B)/enet_wifi.bin.raw --input $(B)/piinput.bin.raw --video $(B)/pivideo.bin.raw --res $$r -o $(B)/psmac-wifi-$$r.declrom; done

# The SE board's card with two screens (docs/10, "Two screens on the SE"): the SE's own 512x342 one-bit
# screen and an HDMI screen of each size, named psmac-se-WxH.declrom (the kernel takes the one for the
# HDMI size on mac.board=se). The HDMI screen's driver is pivideo.s assembled once more with SCREEN2.
# No WiFi-only variants: the kernel leaves the wired card out by itself where there is no wired port.
SE_RESES = 640x480 800x600 1024x768 1280x720 1280x1024 1600x1200 1920x1080 1920x1200 2560x1440
$(B)/pivideo2.o: pivideo.s
	@mkdir -p $(B)
	$(AS) --defsym SCREEN2=1 -o $@ $<
declrom-se-sizes: $(B)/pidisk.bin.raw $(B)/pidisk_boot.bin.raw $(B)/enet.bin.raw $(B)/enet_wifi.bin.raw $(B)/piinput.bin.raw $(B)/pivideo.bin.raw $(B)/pivideo2.bin.raw
	for r in $(SE_RESES); do $(PY) ../tools/mac/mkdeclrom.py --pidisk $(B)/pidisk.bin.raw --boot $(B)/pidisk_boot.bin.raw --enet $(B)/enet.bin.raw --wifi $(B)/enet_wifi.bin.raw --input $(B)/piinput.bin.raw --se --video $(B)/pivideo.bin.raw --video2 $(B)/pivideo2.bin.raw --res $$r -o $(B)/psmac-se-$$r.declrom; done

# One two-screen file for every HDMI size (20 November 2026): the kernel rewrites its HDMI screen for the size
# config.txt's HDMI mode gives (or mac.screen=), so psmac-se.declrom (aurora68-se.declrom in the release) is all
# a container needs; the sized ones above stay for containers that name a size. Its own size, 1024x768, is
# only what it says before the kernel rewrites it.
$(B)/psmac-se.declrom: $(B)/pidisk.bin.raw $(B)/pidisk_boot.bin.raw $(B)/enet.bin.raw $(B)/enet_wifi.bin.raw $(B)/piinput.bin.raw $(B)/pivideo.bin.raw $(B)/pivideo2.bin.raw ../tools/mac/mkdeclrom.py ../tools/mac/declrom.py
	$(PY) ../tools/mac/mkdeclrom.py --pidisk $(B)/pidisk.bin.raw --boot $(B)/pidisk_boot.bin.raw --enet $(B)/enet.bin.raw --wifi $(B)/enet_wifi.bin.raw --input $(B)/piinput.bin.raw --se --video $(B)/pivideo.bin.raw --video2 $(B)/pivideo2.bin.raw --res 1024x768 -o $@

# the same card with the WiFi as its only network sResource: MacTCP and EtherTalk take the first
# Ethernet-type sResource they find, so this is how the WiFi path is tested in the testbed
# the network is the WiFi only (a Pi with no wired Ethernet, the bench): MacTCP's Ethernet link layer takes
# the first network card it finds, so the wired sResource must be absent for it to take the WiFi (docs/09)
$(B)/psmac_wifi_video.declrom: $(B)/pidisk.bin.raw $(B)/pidisk_boot.bin.raw $(B)/enet_wifi.bin.raw $(B)/piinput.bin.raw $(B)/pivideo.bin.raw ../tools/mac/mkdeclrom.py ../tools/mac/declrom.py
	$(PY) ../tools/mac/mkdeclrom.py --pidisk $(B)/pidisk.bin.raw --boot $(B)/pidisk_boot.bin.raw --wifi $(B)/enet_wifi.bin.raw --input $(B)/piinput.bin.raw --video $(B)/pivideo.bin.raw -o $@
$(B)/psmac_wifi.declrom: $(B)/pidisk.bin.raw $(B)/pidisk_boot.bin.raw $(B)/enet_wifi.bin.raw $(B)/piinput.bin.raw ../tools/mac/mkdeclrom.py ../tools/mac/declrom.py
	$(PY) ../tools/mac/mkdeclrom.py --pidisk $(B)/pidisk.bin.raw --boot $(B)/pidisk_boot.bin.raw --wifi $(B)/enet_wifi.bin.raw --input $(B)/piinput.bin.raw -o $@

# compare the struct offsets in enet.s with the header the kernel compiles (tools/mac/an_offsets.c)
# the video card's declaration ROM (docs/16-video-card.md) is compiled into the kernel rather than served
# from a file: this regenerates its header after a change to tools/mac/mkvideodeclrom.py
# (22 November 2026, docs/08 item 110: it carries the card's driver, .A68Video, mac/a68video.s)
video-declrom: $(B)/a68video.bin.raw ../tools/mac/mkvideodeclrom.py ../tools/mac/declrom.py
	$(PY) ../tools/mac/mkvideodeclrom.py --drvr $(B)/a68video.bin.raw -o ../emu68/src/psmac/psmac_video_declrom.h
.PHONY: video-declrom
# the PC card's (docs/19-pc-card.md), likewise compiled into a kernel built with -DPSMAC_PC=ON: its driver .A68PC (mac/a68pc.s)
pc-declrom: $(B)/a68pc.bin.raw ../tools/mac/mkpcdeclrom.py ../tools/mac/declrom.py
	$(PY) ../tools/mac/mkpcdeclrom.py --drvr $(B)/a68pc.bin.raw -o ../emu68/src/psmac/psmac_pc_declrom.h
.PHONY: pc-declrom
# the Apple II card's (docs/20-apple-ii-card.md), compiled into a kernel built with -DPSMAC_A2=ON: its driver .A68A2 (mac/a68apple.s)
a2-declrom: $(B)/a68apple.bin.raw ../tools/mac/mka2declrom.py ../tools/mac/declrom.py
	$(PY) ../tools/mac/mka2declrom.py --drvr $(B)/a68apple.bin.raw -o ../emu68/src/psmac/psmac_a2_declrom.h
.PHONY: a2-declrom

check: ../tools/mac/an_offsets.c ../tools/mac/check_offsets.py ../emu68/src/alice/alice_net.h
	@mkdir -p $(B)
	cc -I ../emu68/src/alice -o $(B)/an_offsets ../tools/mac/an_offsets.c
	$(PY) ../tools/mac/check_offsets.py enet.s $(B)/an_offsets
	cc -std=c99 -Wall -I ../emu68/src/psmac -o $(B)/usbnet_frame_test ../tools/usbnet_frame_test.c ../emu68/src/psmac/usbnet_frame.c
	$(B)/usbnet_frame_test
	cc -std=c99 -Wall -Wextra -Werror -I ../emu68/src/alice -o $(B)/pistatus_test ../tools/pistatus_test.c pistatus/model.c
	$(B)/pistatus_test
	sh ../tools/pistatus_m68k.sh $(abspath $(B))
	sh ../tools/piinput_m68k.sh $(abspath $(B))
	cc -std=c99 -Wall -Wextra -Werror -I ../emu68/src/psmac -o $(B)/usb_hcint_test ../tools/usb_hcint_test.c ../emu68/src/psmac/usb_hcint.c
	$(B)/usb_hcint_test
	cc -std=c99 -Wall -Wextra -Werror -I ../emu68/src/psmac -o $(B)/edid_test ../tools/edid_test.c ../emu68/src/psmac/psmac_edid.c
	$(B)/edid_test > $(B)/edid_test.log && tail -1 $(B)/edid_test.log
	cc -std=c99 -O1 -Wall -Wextra -Werror -DPSMAC_SCSIDEV_HOST -I ../emu68/src/psmac -o $(B)/scsidev_test ../tools/scsidev_test.c ../emu68/src/psmac/psmac_scsidev.c
	for m in solo se empty; do $(B)/scsidev_test $$m q > $(B)/scsidev_test.log || { cat $(B)/scsidev_test.log; exit 1; }; tail -1 $(B)/scsidev_test.log; done
	cc -std=c99 -O1 -Wall -Wextra -Werror -I ../emu68/src/psmac -o $(B)/buscheck_test ../tools/buscheck_test.c ../emu68/src/psmac/psmac_buscheck_core.c
	$(B)/buscheck_test > $(B)/buscheck_test.log && tail -1 $(B)/buscheck_test.log
	cc -std=c99 -Wall -Wextra -Werror -I $(CORE)/include -o $(B)/icy_test ../tools/icy_test.c $(CORE)/icy.c
	$(B)/icy_test
	cc -std=c99 -Wall -Wextra -Werror -I $(CORE)/include -o $(B)/stations_test ../tools/stations_test.c $(CORE)/stations.c
	$(B)/stations_test
	cc -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror -I $(CORE)/include -o $(B)/devices_test ../tools/devices_test.c $(CORE_SRC)
	$(B)/devices_test
	cc -std=c99 -Wall -Wextra -Werror -g $(SANITIZE) -I $(CORE)/include -o $(B)/play_core_test ../tools/play_core_test.c $(CORE_SRC)
	$(PY) ../tools/play_core_fixtures.py $(abspath $(B))/play_core $(abspath $(B))/play_core_test
	sh ../tools/play_core_m68k.sh $(abspath $(B))
	sh ../tools/codec_test.sh $(abspath $(B))
	sh ../tools/fatfs_test.sh
	sh ../tools/hfsview_test.sh
	sh ../tools/cmdline_test.sh $(abspath $(B))
	sh ../tools/diag_test.sh $(abspath $(B))
	sh ../tools/apnet_test.sh $(abspath $(B))
	sh ../tools/ip_test.sh $(abspath $(B))
	sh ../tools/wifi_pick_test.sh $(abspath $(B))
	sh ../tools/vcodec_test.sh $(abspath $(B))
	sh ../tools/mpg1_test.sh $(abspath $(B))
	sh ../tools/vbuf_test.sh $(abspath $(B))
	sh ../tools/pcplace_test.sh $(abspath $(B))/pcplace
	sh ../tools/pccard_test.sh $(abspath $(B))
	cc -std=gnu11 -O2 -Wall -Wextra -Werror -DPSMAC_GUEST_HOST -DPSMAC_PC -DPSMAC_A2 -I../emu68/src/psmac -I../tools/pccard_host -o $(B)/guest_test ../tools/guest_test.c ../emu68/src/psmac/psmac_guest.c
	for f in 0 1 4; do $(B)/guest_test $$f > $(B)/guest_test.log || { cat $(B)/guest_test.log; exit 1; }; tail -1 $(B)/guest_test.log; done
	sh ../tools/a2card_test.sh $(abspath $(B))
	sh ../tools/bt_test.sh $(abspath $(B))
	sh ../tools/splash_test.sh $(abspath $(B))
	sh ../tools/adb_test.sh $(abspath $(B))
	sh ../tools/iwm_write_test.sh $(abspath $(B))
	sh ../tools/aux/etalk_test.sh $(abspath $(B))

disasm: $(B)/pidisk.o
	m68k-linux-gnu-objdump -d $(B)/pidisk.o | head -200

# ---- C programs (mac/c/README.md): PiLog ----
CC      = m68k-linux-gnu-gcc
LD      = m68k-linux-gnu-ld
CFLAGS  = -m68020 -O2 -std=gnu99 -ffreestanding -fno-builtin -fno-pic -fno-pie -ffixed-a5 \
          -fno-strict-aliasing -Wall -Wextra -Wno-unused-parameter --param=min-pagesize=0 -Ic -I$(B)
LIBGCC  = $(shell $(CC) -m68020 -print-libgcc-file-name)
C_KIT   = $(B)/crt0.o $(B)/toolbox_glue.o $(B)/libc.o
$(B)/toolbox_glue.s $(B)/toolbox_gen.h: c/traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)
	$(PY) ../tools/mac/mktraps.py c/traps.txt -s $(B)/toolbox_glue.s -H $(B)/toolbox_gen.h
$(B)/crt0.o: c/crt0.s
	@mkdir -p $(B)
	$(AS) -o $@ $<
$(B)/toolbox_glue.o: $(B)/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/libc.o: c/libc.c c/toolbox.h $(B)/toolbox_gen.h
	$(CC) $(CFLAGS) -c -o $@ $<
$(B)/pilog.o: pilog.c c/screens.h c/toolbox.h $(B)/toolbox_gen.h
	$(CC) $(CFLAGS) -c -o $@ $<
$(B)/pilog.elf: $(C_KIT) $(B)/pilog.o c/app.ld
	$(LD) -T c/app.ld --emit-relocs --no-warn-rwx-segments -z noexecstack -o $@ $(C_KIT) $(B)/pilog.o $(LIBGCC)
$(B)/pidepth.o: pidepth.c c/toolbox.h $(B)/toolbox_gen.h
	$(CC) $(CFLAGS) -c -o $@ $<
$(B)/pidepth.elf: $(C_KIT) $(B)/pidepth.o c/app.ld
	$(LD) -T c/app.ld --emit-relocs --no-warn-rwx-segments -z noexecstack -o $@ $(C_KIT) $(B)/pidepth.o $(LIBGCC)
$(B)/Aurora68-Depth.bin: $(B)/pidepth.elf ../tools/mac/elf2app.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2app.py $< --name "Aurora68 Depth 8" --creator PIDP --size 64 --icons depth -o $@
$(B)/Aurora68-Log.bin: $(B)/pilog.elf ../tools/mac/elf2app.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2app.py $< --name "Aurora68 Log" --creator PILG --size 256 --icons log -o $@

# ---- Aurora68 IO Test: the SE's floppy and modem port from the Mac, reported in the Pi's log (mac/iotest,
# docs/08 item 93). A test program, not in "all" nor in the release: make iotest. Its own OS-call glue
# (iotest/glue.s), so crt0.s and the other programs stay as they are.
iotest: $(B)/Aurora68-IOTest.bin
$(B)/it/glue.o: iotest/glue.s
	@mkdir -p $(B)/it
	$(AS) -o $@ $<
$(B)/it/iotest.o: iotest/iotest.c c/toolbox.h $(B)/toolbox_gen.h
	@mkdir -p $(B)/it
	$(CC) $(CFLAGS) -c -o $@ $<
$(B)/iotest.elf: $(C_KIT) $(B)/it/glue.o $(B)/it/iotest.o c/app.ld
	$(LD) -T c/app.ld --emit-relocs --no-warn-rwx-segments -z noexecstack -o $@ $(C_KIT) $(B)/it/glue.o $(B)/it/iotest.o $(LIBGCC)
$(B)/Aurora68-IOTest.bin: $(B)/iotest.elf ../tools/mac/elf2app.py ../tools/mac/rsrc.py
	$(PY) ../tools/mac/elf2app.py $< --name "Aurora68 IO Test" --creator A68T --size 1024 -o $@

# ---- Aurora68 Sound Probe: GetDefaultOutputVolume three times, a transient instance of the output device while
# another program plays (mac/sndprobe, docs/08 item 152). A test program, not in "all" nor in the release: make sndprobe.
sndprobe: $(B)/Aurora68-SoundProbe.bin
$(B)/sp/glue.o: sndprobe/glue.s
	@mkdir -p $(B)/sp
	$(AS) -o $@ $<
$(B)/sp/sndprobe.o: sndprobe/sndprobe.c c/toolbox.h $(B)/toolbox_gen.h
	@mkdir -p $(B)/sp
	$(CC) $(CFLAGS) -c -o $@ $<
$(B)/sndprobe.elf: $(C_KIT) $(B)/sp/glue.o $(B)/sp/sndprobe.o c/app.ld
	$(LD) -T c/app.ld --emit-relocs --no-warn-rwx-segments -z noexecstack -o $@ $(C_KIT) $(B)/sp/glue.o $(B)/sp/sndprobe.o $(LIBGCC)
$(B)/Aurora68-SoundProbe.bin: $(B)/sndprobe.elf ../tools/mac/elf2app.py ../tools/mac/rsrc.py
	$(PY) ../tools/mac/elf2app.py $< --name "Aurora68 Sound Probe" --creator A68P --size 256 -o $@

# ---- Aurora68 SCSI Test: the virtual SCSI devices (scsi.cd=, scsi.disk=) through the SCSI Manager, reported in the Pi's
# log (mac/scsitest, docs/08 item 148). A test program, not in "all" nor in the release: make scsitest.
scsitest: $(B)/Aurora68-SCSITest.bin
$(B)/st/glue.o: scsitest/glue.s
	@mkdir -p $(B)/st
	$(AS) -o $@ $<
$(B)/st/scsitest.o: scsitest/scsitest.c c/toolbox.h $(B)/toolbox_gen.h
	@mkdir -p $(B)/st
	$(CC) $(CFLAGS) -c -o $@ $<
$(B)/scsitest.elf: $(C_KIT) $(B)/st/glue.o $(B)/st/scsitest.o c/app.ld
	$(LD) -T c/app.ld --emit-relocs --no-warn-rwx-segments -z noexecstack -o $@ $(C_KIT) $(B)/st/glue.o $(B)/st/scsitest.o $(LIBGCC)
$(B)/Aurora68-SCSITest.bin: $(B)/scsitest.elf ../tools/mac/elf2app.py ../tools/mac/rsrc.py
	$(PY) ../tools/mac/elf2app.py $< --name "Aurora68 SCSI Test" --creator A68S --size 512 -o $@

# ---- PiPlay: MP3, AIFF and WAV on the sound card's stream channel, an application in C (mac/piplay) ----
# its Toolbox list is c/traps.txt and piplay/traps.txt together, its glue in build/pp/, so that the other
# C programs' binaries do not change; it includes the kernel's psmb.h for the stream block
$(B)/piplay_traps.txt: c/traps.txt piplay/traps.txt
	@mkdir -p $(B)
	cat c/traps.txt piplay/traps.txt > $@
$(B)/pp/toolbox_glue.s $(B)/pp/toolbox_gen.h: $(B)/piplay_traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/pp
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/pp/toolbox_glue.s -H $(B)/pp/toolbox_gen.h
$(B)/pp/toolbox_glue.o: $(B)/pp/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/pp/fs.o: piplay/fs.s
	@mkdir -p $(B)/pp
	$(AS) -o $@ $<
$(B)/pp/libc.o: c/libc.c c/toolbox.h $(B)/pp/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/pp,$(CFLAGS)) -c -o $@ $<
$(B)/pp/net.o: piplay/net.s
	@mkdir -p $(B)/pp
	$(AS) -o $@ $<
PP_CFLAGS = $(subst -I$(B),-I$(B)/pp,$(CFLAGS)) -I$(CORE)/include
PP_H = c/toolbox.h c/screens.h $(B)/pp/toolbox_gen.h ../emu68/src/psmac/psmb.h piplay/radio.h piplay/library.h piplay/fetch.h piplay/media.h piplay/vcard.h piplay/eqwin.h $(CORE_H)
$(B)/pp/piplay.o: piplay/piplay.c $(PP_H)
	$(CC) $(PP_CFLAGS) -I../emu68/src/psmac -c -o $@ $<
# the internet radio: Riptide's .IPP6 (IPP6.h, its interface header) or MacTCP and the resolver (radio.c); the stations' answers
# are taken apart by the core's icy.c
$(B)/pp/radio.o: piplay/radio.c $(PP_H) piplay/IPP6.h
	$(CC) $(PP_CFLAGS) -I../emu68/src/psmac -c -o $@ $<
# the Library (22 November 2026, docs/08 item 99): the window and Now Playing (library.c), the second connection for lists
# and covers and the UDP probe (fetch.c); its model (the pages, the queue, the server's answers) is the core's
$(B)/pp/library.o: piplay/library.c $(PP_H)
	$(CC) $(PP_CFLAGS) -I../emu68/src/psmac -c -o $@ $<
$(B)/pp/eqwin.o: piplay/eqwin.c piplay/eqwin.h $(PP_H)
	$(CC) $(PP_CFLAGS) -I../emu68/src/psmac -c -o $@ $<
$(B)/pp/fetch.o: piplay/fetch.c $(PP_H) piplay/IPP6.h
	$(CC) $(PP_CFLAGS) -I../emu68/src/psmac -c -o $@ $<
# FLAC, Ogg Vorbis and Apple Lossless files (22 November 2026, docs/08 item 105): what a file is, its tags, the bytes
# for the card's decoders and seeking (media.c, also built for the host by `make check`: tools/codec_test.sh). The
# classic Play's alone: the macOS Play leaves files to AVFoundation
$(B)/pp/media.o: piplay/media.c piplay/media.h $(CORE)/include/icy.h
	$(CC) $(PP_CFLAGS) -c -o $@ $<
# the shared core (play/core, docs/08 item 107): text, track names, addresses and discovery, the server's protocol,
# the catalogue's pages, the queue, the devices, ICY and the stations; the same files the macOS Play compiles. Each
# function in a section of its own and the link keeps only those called (--gc-sections: the parts only the macOS Play
# uses cost the SE nothing), and -Os: at -O2 the request builders' small helpers were copied into each of them, and the
# Play came out 5 KB larger than before the core; at -Os it is 184 bytes smaller (22 November 2026, docs/08 item 107)
PP_CORE = $(patsubst $(CORE)/%.c,$(B)/pp/core/%.o,$(CORE_SRC))
$(B)/pp/core/%.o: $(CORE)/%.c $(CORE_H)
	@mkdir -p $(B)/pp/core
	$(CC) $(PP_CFLAGS) -Os -ffunction-sections -fdata-sections -c -o $@ $<
# music videos on the Aurora68 Video Decoder card (23 November 2026, docs/08 item 114): its driver, its ring for the
# receive chain, the video window; the card's block from the kernel's psmac_video.h
$(B)/pp/vcard.o: piplay/vcard.c piplay/vcard.h a68pc/place.h a68pc/repair.h ../emu68/src/psmac/psmac_repair.h $(PP_H) ../emu68/src/psmac/psmac_video.h
	$(CC) $(PP_CFLAGS) -I../emu68/src/psmac -c -o $@ $<
PP_OBJ = $(B)/crt0.o $(B)/pp/toolbox_glue.o $(B)/pp/libc.o $(B)/pp/fs.o $(B)/pp/net.o $(B)/pp/piplay.o $(B)/pp/radio.o \
         $(B)/pp/library.o $(B)/pp/fetch.o $(B)/pp/media.o $(B)/pp/vcard.o $(B)/pp/eqwin.o $(PP_CORE)
$(B)/piplay.elf: $(PP_OBJ) c/app.ld
	$(LD) -T c/app.ld --emit-relocs --gc-sections --no-warn-rwx-segments -z noexecstack -o $@ $(PP_OBJ) $(LIBGCC)
# the Finder's resources (signature, bundle, file references for the application, its MP3, AIFF and WAV
# documents, its preferences and '****', icons: tools/mac/mkicons.py): files dropped on its icon reach it
# as the application's files (AppParmHandle)
$(B)/Aurora68-Play.bin: $(B)/piplay.elf ../tools/mac/elf2app.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2app.py $< --name "Aurora68 Play" --creator PIPY --size 896 --icons play --version 1.9 -o $@

# ---- the menu bar's extras, the clock, the WiFi and Bluetooth menus: an INIT in C (mac/wifimenu, tools/mac/elf2init.py).
# "Aurora68 Menu Extras" since the clock came on 23 November 2026, "Aurora68 Wi-Fi & Bluetooth" before (the extension
# moves an older copy aside at start, clock.c; aurora68-layout.py install takes it out) ----
$(B)/wifimenu_traps.txt: c/traps.txt wifimenu/traps.txt
	@mkdir -p $(B)
	cat c/traps.txt wifimenu/traps.txt > $@
$(B)/wm/toolbox_glue.s $(B)/wm/toolbox_gen.h: $(B)/wifimenu_traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/wm
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/wm/toolbox_glue.s -H $(B)/wm/toolbox_gen.h
$(B)/wm/entry.o: wifimenu/entry.s
	@mkdir -p $(B)/wm
	$(AS) -o $@ $<
$(B)/wm/toolbox_glue.o: $(B)/wm/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/wm/wifimenu.o: wifimenu/wifimenu.c wifimenu/menus.h c/toolbox.h $(B)/wm/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/wm,$(CFLAGS)) -c -o $@ $<
$(B)/wm/btmenu.o: wifimenu/btmenu.c wifimenu/menus.h c/toolbox.h $(B)/wm/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/wm,$(CFLAGS)) -c -o $@ $<
$(B)/wm/bar.o: wifimenu/bar.c wifimenu/menus.h c/toolbox.h $(B)/wm/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/wm,$(CFLAGS)) -c -o $@ $<
$(B)/wm/clock.o: wifimenu/clock.c wifimenu/menus.h c/toolbox.h $(B)/wm/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/wm,$(CFLAGS)) -c -o $@ $<
$(B)/wm/libc.o: c/libc.c c/toolbox.h $(B)/wm/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/wm,$(CFLAGS)) -c -o $@ $<
WM_OBJ = $(B)/wm/entry.o $(B)/wm/toolbox_glue.o $(B)/wm/wifimenu.o $(B)/wm/btmenu.o $(B)/wm/bar.o $(B)/wm/clock.o $(B)/wm/libc.o
$(B)/wifimenu.elf: $(WM_OBJ) wifimenu/init.ld
	$(LD) -T wifimenu/init.ld --emit-relocs --gc-sections --no-warn-rwx-segments -z noexecstack -o $@ $(WM_OBJ) $(LIBGCC)
$(B)/Aurora68-MenuExtras.bin: $(B)/wifimenu.elf ../tools/mac/elf2init.py ../tools/mac/macelf.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2init.py $< --name "Aurora68 Menu Extras" --creator PSWM --icons menus --version 2.0 -o $@

# ---- the Aurora68 Mouse control panel: a 'cdev' in C (mac/mousecp, tools/mac/elf2cdev.py), the settings of the kernel's
# pointer for the Pi's mice (docs/09 "The pointer", 1 December 2026) ----
$(B)/mousecp_traps.txt: c/traps.txt mousecp/traps.txt
	@mkdir -p $(B)
	cat c/traps.txt mousecp/traps.txt > $@
$(B)/mc/toolbox_glue.s $(B)/mc/toolbox_gen.h: $(B)/mousecp_traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/mc
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/mc/toolbox_glue.s -H $(B)/mc/toolbox_gen.h
$(B)/mc/entry.o: mousecp/entry.s
	@mkdir -p $(B)/mc
	$(AS) -o $@ $<
$(B)/mc/toolbox_glue.o: $(B)/mc/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/mc/mousecp.o: mousecp/mousecp.c c/toolbox.h $(B)/mc/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/mc,$(CFLAGS)) -c -o $@ $<
$(B)/mc/libc.o: c/libc.c c/toolbox.h $(B)/mc/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/mc,$(CFLAGS)) -c -o $@ $<
MC_OBJ = $(B)/mc/entry.o $(B)/mc/mousecp.o $(B)/mc/toolbox_glue.o $(B)/mc/libc.o
$(B)/mousecp.elf: $(MC_OBJ) mousecp/cdev.ld
	$(LD) -T mousecp/cdev.ld --emit-relocs --gc-sections --no-warn-rwx-segments -z noexecstack -o $@ $(MC_OBJ) $(LIBGCC)
$(B)/Aurora68-Mouse.bin: $(B)/mousecp.elf ../tools/mac/elf2cdev.py ../tools/mac/macelf.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2cdev.py $< --name "Aurora68 Mouse" --creator A68M --icons mouse --version 1.0 -o $@

# ---- the Aurora68 Keyboard control panel: a 'cdev' in C (mac/kbdcp), the keyboards' map, key tester and Mac keys
# (docs/09 "The keyboard", 1 December 2026); the mouse panel's entry and Toolbox list ----
$(B)/kc/toolbox_glue.s $(B)/kc/toolbox_gen.h: $(B)/mousecp_traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/kc
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/kc/toolbox_glue.s -H $(B)/kc/toolbox_gen.h
$(B)/kc/entry.o: mousecp/entry.s
	@mkdir -p $(B)/kc
	$(AS) -o $@ $<
$(B)/kc/toolbox_glue.o: $(B)/kc/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/kc/kbdcp.o: kbdcp/kbdcp.c c/toolbox.h $(B)/kc/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/kc,$(CFLAGS)) -c -o $@ $<
$(B)/kc/libc.o: c/libc.c c/toolbox.h $(B)/kc/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/kc,$(CFLAGS)) -c -o $@ $<
KC_OBJ = $(B)/kc/entry.o $(B)/kc/kbdcp.o $(B)/kc/toolbox_glue.o $(B)/kc/libc.o
$(B)/kbdcp.elf: $(KC_OBJ) mousecp/cdev.ld
	$(LD) -T mousecp/cdev.ld --emit-relocs --gc-sections --no-warn-rwx-segments -z noexecstack -o $@ $(KC_OBJ) $(LIBGCC)
$(B)/Aurora68-Keyboard.bin: $(B)/kbdcp.elf ../tools/mac/elf2cdev.py ../tools/mac/macelf.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2cdev.py $< --name "Aurora68 Keyboard" --creator A68K --icons keyboard --panel keyboard --version 1.0 -o $@

# ---- the Aurora68 Agent: an INIT in C (mac/piagent), files and programs for the remote control (docs/13) ----
# entry.s carries its own glue for the File Manager, Process Manager and Apple Event calls; c/traps.txt only
# for toolbox.h's prototypes. It includes the kernel's psmb.h for the agent's block in the card window.
# 'sysz' 64 KB: System 6's system heap does not grow by itself, and the INIT (about 22 KB, loaded and then
# copied) was not run at all on System 6.0.8 without it.
$(B)/ag/toolbox_glue.s $(B)/ag/toolbox_gen.h: c/traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/ag
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/ag/toolbox_glue.s -H $(B)/ag/toolbox_gen.h
$(B)/ag/entry.o: piagent/entry.s
	@mkdir -p $(B)/ag
	$(AS) -o $@ $<
$(B)/ag/agent.o: piagent/agent.c c/toolbox.h $(B)/ag/toolbox_gen.h ../emu68/src/psmac/psmb.h
	$(CC) $(subst -I$(B),-I$(B)/ag,$(CFLAGS)) -I../emu68/src/psmac -c -o $@ $<
$(B)/ag/libc.o: c/libc.c c/toolbox.h $(B)/ag/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/ag,$(CFLAGS)) -c -o $@ $<
$(B)/piagent.elf: $(B)/ag/entry.o $(B)/ag/agent.o $(B)/ag/libc.o wifimenu/init.ld
	$(LD) -T wifimenu/init.ld --emit-relocs --gc-sections --no-warn-rwx-segments -z noexecstack -o $@ $(B)/ag/entry.o $(B)/ag/agent.o $(B)/ag/libc.o $(LIBGCC)
$(B)/Aurora68-Agent.bin: $(B)/piagent.elf ../tools/mac/elf2init.py ../tools/mac/macelf.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2init.py $< --name "Aurora68 Agent" --creator PIAG --icons agent --sysz 65536 -o $@

# ---- the Aurora68 Video Decoder's QuickTime components (mac/vdec, docs/08 items 110 and 113): Cinepak, Apple
# Video, Animation, Graphics and MPEG-1 handed to the card's driver (.A68Video, mac/a68video.s, in the card's own
# ROM) for a Pi core to decode, and the MPEG-1 movie import ('eat ', vdec/import.c with the indexer vdec/mpgindex.c,
# which `make check` also runs on the host: tools/mpg1_test.sh). A 'thng' file QuickTime registers from the
# Extensions folder (tools/mac/elf2thng.py); its register-based glue in vdec/entry.s, the import's Toolbox calls by
# selector from vdec/traps.txt (tools/mac/mktraps.py), the card's request layout from the kernel's psmac_video.h
VD_H = vdec/vdec.h ../emu68/src/psmac/psmac_video.h
$(B)/vd/entry.o: vdec/entry.s
	@mkdir -p $(B)/vd
	$(AS) -o $@ $<
$(B)/vd/toolbox_glue.s $(B)/vd/toolbox_gen.h: vdec/traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/vd
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/vd/toolbox_glue.s -H $(B)/vd/toolbox_gen.h
$(B)/vd/toolbox_glue.o: $(B)/vd/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/vd/vdec.o: vdec/vdec.c vdec/mpgindex.h $(B)/vd/toolbox_gen.h $(VD_H)
	$(CC) $(subst -I$(B),-I$(B)/vd,$(CFLAGS)) -Os -c -o $@ $<
$(B)/vd/import.o: vdec/import.c vdec/mpgindex.h $(B)/vd/toolbox_gen.h $(VD_H)
	$(CC) $(subst -I$(B),-I$(B)/vd,$(CFLAGS)) -Os -c -o $@ $<
$(B)/vd/mpgindex.o: vdec/mpgindex.c vdec/mpgindex.h
	@mkdir -p $(B)/vd
	$(CC) $(CFLAGS) -O2 -c -o $@ $<
VD_OBJ = $(B)/vd/entry.o $(B)/vd/vdec.o $(B)/vd/import.o $(B)/vd/mpgindex.o $(B)/vd/toolbox_glue.o
$(B)/vdec.elf: $(VD_OBJ) wifimenu/init.ld
	$(LD) -T wifimenu/init.ld --emit-relocs --gc-sections --no-warn-rwx-segments -z noexecstack -o $@ $(VD_OBJ) $(LIBGCC)
$(B)/Aurora68-VideoDecoder.bin: $(B)/vdec.elf ../tools/mac/elf2thng.py ../tools/mac/macelf.py ../tools/mac/rsrc.py
	$(PY) ../tools/mac/elf2thng.py $< --name "Aurora68 Video Decoder" -o $@

# ---- Aurora68 Video: MPEG-1 films from the Mac's disks on the video decoder card (mac/a68player, docs/08 item 112);
# its Toolbox list is c/traps.txt and a68player/traps.txt, its glue in build/av/; File Manager reads from Play's fs.s
$(B)/a68player_traps.txt: c/traps.txt a68player/traps.txt
	@mkdir -p $(B)
	cat c/traps.txt a68player/traps.txt > $@
$(B)/av/toolbox_glue.s $(B)/av/toolbox_gen.h: $(B)/a68player_traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/av
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/av/toolbox_glue.s -H $(B)/av/toolbox_gen.h
$(B)/av/toolbox_glue.o: $(B)/av/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/av/glue.o: a68player/glue.s
	@mkdir -p $(B)/av
	$(AS) -o $@ $<
$(B)/av/fs.o: piplay/fs.s
	@mkdir -p $(B)/av
	$(AS) -o $@ $<
$(B)/av/libc.o: c/libc.c c/toolbox.h $(B)/av/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/av,$(CFLAGS)) -c -o $@ $<
$(B)/av/video.o: a68player/video.c a68pc/place.h a68pc/repair.h ../emu68/src/psmac/psmac_repair.h c/screens.h c/toolbox.h $(B)/av/toolbox_gen.h ../emu68/src/psmac/psmac_video.h
	$(CC) $(subst -I$(B),-I$(B)/av,$(CFLAGS)) -I../emu68/src/psmac -c -o $@ $<
AV_OBJ = $(B)/crt0.o $(B)/av/toolbox_glue.o $(B)/av/libc.o $(B)/av/glue.o $(B)/av/fs.o $(B)/av/video.o
$(B)/a68player.elf: $(AV_OBJ) c/app.ld
	$(LD) -T c/app.ld --emit-relocs --no-warn-rwx-segments -z noexecstack -o $@ $(AV_OBJ) $(LIBGCC)
# the bundle (tools/mac/mkicons.py, 'video'): MPEG files ('MPEG', 'MPG ') open in it from the Finder
$(B)/Aurora68-Video.bin: $(B)/a68player.elf ../tools/mac/elf2app.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2app.py $< --name "Aurora68 Video" --creator A68V --size 256 --icons video --version 1.2 -o $@

# ---- Aurora68 PC: the PC on the Aurora68 PC Card (slot $D) in a window (mac/a68pc, docs/19-pc-card.md); its Toolbox
# list is c/traps.txt and a68pc/traps.txt, its glue in build/apc/; the driver's calls from Aurora68 Video's glue.s
$(B)/a68pc_traps.txt: c/traps.txt a68pc/traps.txt
	@mkdir -p $(B)
	cat c/traps.txt a68pc/traps.txt > $@
$(B)/apc/toolbox_glue.s $(B)/apc/toolbox_gen.h: $(B)/a68pc_traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/apc
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/apc/toolbox_glue.s -H $(B)/apc/toolbox_gen.h
$(B)/apc/toolbox_glue.o: $(B)/apc/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/apc/glue.o: a68player/glue.s
	@mkdir -p $(B)/apc
	$(AS) -o $@ $<
$(B)/apc/libc.o: c/libc.c c/toolbox.h $(B)/apc/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/apc,$(CFLAGS)) -c -o $@ $<
$(B)/apc/pc.o: a68pc/pc.c a68pc/place.h c/screens.h c/toolbox.h $(B)/apc/toolbox_gen.h ../emu68/src/psmac/psmac_pc.h
	$(CC) $(subst -I$(B),-I$(B)/apc,$(CFLAGS)) -I../emu68/src/psmac -c -o $@ $<
APC_OBJ = $(B)/crt0.o $(B)/apc/toolbox_glue.o $(B)/apc/libc.o $(B)/apc/glue.o $(B)/apc/pc.o
$(B)/a68pc.elf: $(APC_OBJ) c/app.ld
	$(LD) -T c/app.ld --emit-relocs --no-warn-rwx-segments -z noexecstack -o $@ $(APC_OBJ) $(LIBGCC)
$(B)/Aurora68-PC.bin: $(B)/a68pc.elf ../tools/mac/elf2app.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2app.py $< --name "Aurora68 PC" --creator A68P --size 256 --icons pc --version 1.3 -o $@

# ---- Aurora68 Apple II: the Apple on the Aurora68 Apple II Card (slot $E) in a window (mac/a68apple,
# docs/20-apple-ii-card.md); its Toolbox list is c/traps.txt and a68apple/traps.txt, its glue in build/aa2/; the
# driver's calls, the File Manager's, Gestalt and the Toolbox's callbacks in a68apple/glue.s (its disks from the Mac: disks.c)
$(B)/a68apple_traps.txt: c/traps.txt a68apple/traps.txt
	@mkdir -p $(B)
	cat c/traps.txt a68apple/traps.txt > $@
$(B)/aa2/toolbox_glue.s $(B)/aa2/toolbox_gen.h: $(B)/a68apple_traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/aa2
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/aa2/toolbox_glue.s -H $(B)/aa2/toolbox_gen.h
$(B)/aa2/toolbox_glue.o: $(B)/aa2/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/aa2/glue.o: a68apple/glue.s
	@mkdir -p $(B)/aa2
	$(AS) -o $@ $<
$(B)/aa2/libc.o: c/libc.c c/toolbox.h $(B)/aa2/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/aa2,$(CFLAGS)) -c -o $@ $<
$(B)/aa2/apple.o: a68apple/apple.c a68apple/apple.h a68pc/place.h c/screens.h c/toolbox.h $(B)/aa2/toolbox_gen.h ../emu68/src/psmac/psmac_a2.h
	$(CC) $(subst -I$(B),-I$(B)/aa2,$(CFLAGS)) -I../emu68/src/psmac -c -o $@ $<
$(B)/aa2/disks.o: a68apple/disks.c a68apple/apple.h c/toolbox.h $(B)/aa2/toolbox_gen.h ../emu68/src/psmac/psmac_a2.h
	$(CC) $(subst -I$(B),-I$(B)/aa2,$(CFLAGS)) -I../emu68/src/psmac -c -o $@ $<
AA2_OBJ = $(B)/crt0.o $(B)/aa2/toolbox_glue.o $(B)/aa2/libc.o $(B)/aa2/glue.o $(B)/aa2/apple.o $(B)/aa2/disks.o
$(B)/a68apple.elf: $(AA2_OBJ) c/app.ld
	$(LD) -T c/app.ld --emit-relocs --no-warn-rwx-segments -z noexecstack -o $@ $(AA2_OBJ) $(LIBGCC)
$(B)/Aurora68-AppleII.bin: $(B)/a68apple.elf ../tools/mac/elf2app.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2app.py $< --name "Aurora68 Apple II" --creator A68A --size 256 --icons apple2 --version 1.3 \
	    --size-flags 0x58C0 -o $@                  # 0x58C0: Aurora68's 0x5880 and isHighLevelEventAware (Open Documents: images dropped on it)

# ---- PiScrn: the SE board's two screens arranged at the first boot, an INIT in C (mac/piscrn) ----
$(B)/piscrn_traps.txt: c/traps.txt piscrn/traps.txt pidisplay/traps.txt
	@mkdir -p $(B)
	cat c/traps.txt piscrn/traps.txt pidisplay/traps.txt > $@
$(B)/ps/toolbox_glue.s $(B)/ps/toolbox_gen.h: $(B)/piscrn_traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/ps
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/ps/toolbox_glue.s -H $(B)/ps/toolbox_gen.h
$(B)/ps/entry.o: piscrn/entry.s
	@mkdir -p $(B)/ps
	$(AS) -o $@ $<
$(B)/ps/toolbox_glue.o: $(B)/ps/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/ps/piscrn.o: piscrn/piscrn.c pidisplay/pdcommon.h c/toolbox.h $(B)/ps/toolbox_gen.h ../emu68/src/psmac/psmb.h
	$(CC) $(subst -I$(B),-I$(B)/ps,$(CFLAGS)) -Ipidisplay -I../emu68/src/psmac -c -o $@ $<
# the keep-or-revert question after a new HDMI mode (PiDisplay, docs/10): PiScrn asks it at startup
$(B)/ps/pdcommon.o: pidisplay/pdcommon.c pidisplay/pdcommon.h c/toolbox.h $(B)/ps/toolbox_gen.h ../emu68/src/psmac/psmb.h
	$(CC) $(subst -I$(B),-I$(B)/ps,$(CFLAGS)) -Ipidisplay -I../emu68/src/psmac -c -o $@ $<
$(B)/ps/dlgglue.o: pidisplay/dlgglue.s
	@mkdir -p $(B)/ps
	$(AS) -o $@ $<
$(B)/ps/libc.o: c/libc.c c/toolbox.h $(B)/ps/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/ps,$(CFLAGS)) -c -o $@ $<
$(B)/piscrn.elf: $(B)/ps/entry.o $(B)/ps/toolbox_glue.o $(B)/ps/piscrn.o $(B)/ps/pdcommon.o $(B)/ps/dlgglue.o $(B)/ps/libc.o wifimenu/init.ld
	$(LD) -T wifimenu/init.ld --emit-relocs --gc-sections --no-warn-rwx-segments -z noexecstack -o $@ $(B)/ps/entry.o $(B)/ps/toolbox_glue.o $(B)/ps/piscrn.o $(B)/ps/pdcommon.o $(B)/ps/dlgglue.o $(B)/ps/libc.o $(LIBGCC)
$(B)/Aurora68-ScreenSetup.bin: $(B)/piscrn.elf ../tools/mac/elf2init.py ../tools/mac/macelf.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2init.py $< --name "Aurora68 Screen Setup" --creator PISR --icons setup -o $@

# ---- Aurora68 Status 2.0: the Pi's temperature, clock and speed as gauges, an application in C (mac/pistatus;
# until 23 November 2026 the text window of pistatus.s). Its Toolbox list is c/traps.txt and pistatus/traps.txt,
# its glue in build/st/; model.c is also built for the host by `make check` (tools/pistatus_test.c) ----
ST_CFLAGS = $(subst -I$(B),-I$(B)/st,$(CFLAGS)) -Ipistatus
$(B)/pistatus_traps.txt: c/traps.txt pistatus/traps.txt
	@mkdir -p $(B)
	cat c/traps.txt pistatus/traps.txt > $@
$(B)/st/toolbox_glue.s $(B)/st/toolbox_gen.h: $(B)/pistatus_traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/st
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/st/toolbox_glue.s -H $(B)/st/toolbox_gen.h
$(B)/st/toolbox_glue.o: $(B)/st/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/st/status.o: pistatus/status.c pistatus/model.h c/screens.h c/toolbox.h $(B)/st/toolbox_gen.h
	$(CC) $(ST_CFLAGS) -c -o $@ $<
$(B)/st/model.o: pistatus/model.c pistatus/model.h
	@mkdir -p $(B)/st
	$(CC) $(ST_CFLAGS) -c -o $@ $<
$(B)/st/libc.o: c/libc.c c/toolbox.h $(B)/st/toolbox_gen.h
	$(CC) $(ST_CFLAGS) -c -o $@ $<
$(B)/pistatus.elf: $(B)/crt0.o $(B)/st/toolbox_glue.o $(B)/st/libc.o $(B)/st/status.o $(B)/st/model.o c/app.ld
	$(LD) -T c/app.ld --emit-relocs --no-warn-rwx-segments -z noexecstack -o $@ $(B)/crt0.o $(B)/st/toolbox_glue.o $(B)/st/libc.o $(B)/st/status.o $(B)/st/model.o $(LIBGCC)
$(B)/Aurora68-Status.bin: $(B)/pistatus.elf ../tools/mac/elf2app.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2app.py $< --name "Aurora68 Status" --creator PIST --size 128 --icons status -o $@

# ---- PiSlots: the NuBus cards the Slot Manager knows about, an application in C (mac/pislots) ----
$(B)/pislots_traps.txt: c/traps.txt pislots/traps.txt
	@mkdir -p $(B)
	cat c/traps.txt pislots/traps.txt > $@
$(B)/sl/toolbox_glue.s $(B)/sl/toolbox_gen.h: $(B)/pislots_traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/sl
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/sl/toolbox_glue.s -H $(B)/sl/toolbox_gen.h
$(B)/sl/toolbox_glue.o: $(B)/sl/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/sl/pislots.o: pislots/pislots.c c/screens.h c/toolbox.h $(B)/sl/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/sl,$(CFLAGS)) -c -o $@ $<
$(B)/sl/libc.o: c/libc.c c/toolbox.h $(B)/sl/toolbox_gen.h
	$(CC) $(subst -I$(B),-I$(B)/sl,$(CFLAGS)) -c -o $@ $<
$(B)/pislots.elf: $(B)/crt0.o $(B)/sl/toolbox_glue.o $(B)/sl/libc.o $(B)/sl/pislots.o c/app.ld
	$(LD) -T c/app.ld --emit-relocs --no-warn-rwx-segments -z noexecstack -o $@ $(B)/crt0.o $(B)/sl/toolbox_glue.o $(B)/sl/libc.o $(B)/sl/pislots.o $(LIBGCC)
$(B)/Aurora68-Slots.bin: $(B)/pislots.elf ../tools/mac/elf2app.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2app.py $< --name "Aurora68 Slots" --creator PISL --size 192 --icons slots -o $@
# ---- PiDisplay: the HDMI screen's monitor, resolution and rotation, an application in C (mac/pidisplay, docs/10) ----
PD_CFLAGS = $(subst -I$(B),-I$(B)/pd,$(CFLAGS)) -Ipidisplay -I../emu68/src/psmac
$(B)/pidisplay_traps.txt: c/traps.txt pidisplay/traps.txt
	@mkdir -p $(B)
	cat c/traps.txt pidisplay/traps.txt > $@
$(B)/pd/toolbox_glue.s $(B)/pd/toolbox_gen.h: $(B)/pidisplay_traps.txt ../tools/mac/mktraps.py
	@mkdir -p $(B)/pd
	$(PY) ../tools/mac/mktraps.py $< -s $(B)/pd/toolbox_glue.s -H $(B)/pd/toolbox_gen.h
$(B)/pd/toolbox_glue.o: $(B)/pd/toolbox_glue.s
	$(AS) -o $@ $<
$(B)/pd/glue.o: pidisplay/glue.s
	@mkdir -p $(B)/pd
	$(AS) -o $@ $<
$(B)/pd/dlgglue.o: pidisplay/dlgglue.s
	@mkdir -p $(B)/pd
	$(AS) -o $@ $<
$(B)/pd/libc.o: c/libc.c c/toolbox.h $(B)/pd/toolbox_gen.h
	$(CC) $(PD_CFLAGS) -c -o $@ $<
$(B)/pd/pdcommon.o: pidisplay/pdcommon.c pidisplay/pdcommon.h c/toolbox.h $(B)/pd/toolbox_gen.h ../emu68/src/psmac/psmb.h
	$(CC) $(PD_CFLAGS) -c -o $@ $<
$(B)/pd/pidisplay.o: pidisplay/pidisplay.c pidisplay/pdcommon.h c/screens.h c/toolbox.h $(B)/pd/toolbox_gen.h ../emu68/src/psmac/psmb.h
	$(CC) $(PD_CFLAGS) -c -o $@ $<
PD_OBJS = $(B)/crt0.o $(B)/pd/toolbox_glue.o $(B)/pd/libc.o $(B)/pd/glue.o $(B)/pd/dlgglue.o $(B)/pd/pdcommon.o $(B)/pd/pidisplay.o
$(B)/pidisplay.elf: $(PD_OBJS) c/app.ld
	$(LD) -T c/app.ld --emit-relocs --no-warn-rwx-segments -z noexecstack -o $@ $(PD_OBJS) $(LIBGCC)
# Balloon Help for the four menus (System 7) and a 'vers' for the Finder's Get Info
$(B)/pd/pd-hmnu-128.bin: pidisplay/balloons.txt ../tools/mac/mkhmnu.py
	@mkdir -p $(B)/pd
	$(PY) ../tools/mac/mkhmnu.py pidisplay/balloons.txt -o $(B)/pd/pd
	$(PY) ../tools/mac/mkhmnu.py --vers 1.0 "1.0, Aurora68 (21 November 2026)" -o $(B)/pd/pd-vers.bin
$(B)/Aurora68-Display.bin: $(B)/pidisplay.elf $(B)/pd/pd-hmnu-128.bin ../tools/mac/elf2app.py ../tools/mac/rsrc.py $(ICONS)
	$(PY) ../tools/mac/elf2app.py $< --name "Aurora68 Display" --creator PIDY --size 384 --icons display \
	    --rsrc hmnu:128:$(B)/pd/pd-hmnu-128.bin --rsrc hmnu:129:$(B)/pd/pd-hmnu-129.bin --rsrc hmnu:130:$(B)/pd/pd-hmnu-130.bin \
	    --rsrc hmnu:131:$(B)/pd/pd-hmnu-131.bin --rsrc vers:1:$(B)/pd/pd-vers.bin -o $@

# the whole set onto a startup disk: the extensions into the System Folder, the programs in their folders
# (tools/mac/aurora68-layout.py; the old names' extensions taken out, as two copies would both run)
install: all
	$(PY) ../tools/mac/aurora68-layout.py install $(IMG) $(if $(PART),--part $(PART)) --build $(B)

clean:
	rm -rf $(B)
