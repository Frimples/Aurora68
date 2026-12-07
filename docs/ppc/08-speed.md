# AuroraPPC: making the PowerPC fast

The record and the plan for the PowerPC's speed, begun on 4 December 2026 (night), when Mac OS 9.2.1 had
started from its install CD on a real Raspberry Pi 3B and the owner's verdict was "going to seriously need to
speed this up". `01-architecture.md` section 2 says why the core is an interpreter first and a translator
later; this document is the "later". Order of work, the owner's (4 December 2026): Mac OS to the Finder from
the hard disk first, then speed.

## 1. Where it stands

| Machine | Interpreter's rate | Machine time (85 % of it) | Against a real G3/233 |
|---|---|---|---|
| Raspberry Pi 3B, 1200 MHz (kernel, measured at start) | 17.4 million instructions a second | 14 a microsecond | about a fifth |
| Raspberry Pi 4, 1500 MHz (kernel, the same build) | 30.8 million | 26 a microsecond | about two fifths |
| The development Mac (native harness) | about 300 million | | |

A real G3/233 runs about 67 instructions a microsecond in this accounting (`05-kernel.md`). The Pi 3B is 70
host cycles for each PowerPC instruction; the interpreter is plain C++ (fetch through the software TLB,
decode with a `switch`, execute) and nothing in it has been tuned yet.

## 2. The first profile (4 December 2026)

The native harness under macOS's `sample`, five seconds in the middle of the CD's start (the Finder coming
up, the 68k emulator and the nanokernel busy):

| Where | Samples | Share |
|---|---|---|
| `cpuRun` (fetch, decode, execute, inlined) | 1620 | 66 % |
| `mmuFlush` | 767 | 31 % |
| `cpuWriteSpr`, `translate`, `executeLoadStore`, others | about 90 | 3 % |

`mmuFlush` invalidates the whole software TLB: 3 tables (read, write, execute) for 4 modes, 1024 entries
each, 12 288 entries, about 196 KB of stores. An instrumented copy of the core counted, over 3 000 000 000
instructions of the same start:

- 160 810 whole flushes: one every 18 600 instructions;
- 104 382 `mtsr`/`mtsrin`, of which 26 107 wrote the value already there;
- 56 422 BAT writes, of which 18 848 wrote the value already there.

Mac OS 9's nanokernel reloads the segment registers and some BATs at each switch between its tasks and
address spaces, and every one of those writes threw the TLB away. On a Pi 3, whose caches are 32 KB (L1) and
512 KB (L2), 196 KB of stores 8 000 times a second of machine time are likely to cost more than on the Mac.

## 3. The plan

In order; each step is measured on the same CD start and on the hard disk's start before and after, and must
keep the CPU test vectors (integer 5620 of 5620, floating point the 22 known) and both starts to the Finder.

1. **Cheap TLB invalidation.** Keep a list of the TLB entries filled since the last flush and clear only
   those (the whole table when the list overflows); skip the flush when `mtsr`, `mtsrin` or a BAT write
   leaves the register as it was; for `mtsr`, clear only the entries of that segment. The fast path (one
   compare per access) stays as it is.
2. **No TLB lookup per instruction fetch.** Keep the host address of the page being executed and the end of
   that page; look the TLB up again only on a branch out of it, a page crossing, or an MSR change.
   (4 December 2026: overtaken by step 3. The translator reads a block's instructions once, when it
   translates them, and looks the execute TLB up once per block entry; the interpreter is left as it was.)
3. **The translator (the JIT).** PowerPC blocks translated to AArch64, the way Emu68 translates 68k: a block
   at a time, keyed by its physical address and the MSR bits that change its meaning (IR, DR, PR, FP),
   chained to its successors, thrown away when its page is written. Loads and stores inline the TLB's fast
   path and call the slow path on a miss; an exception leaves the block with the guest PC of the instruction
   that raised it; the instruction count (the machine's time) is decremented per block, and the block exits
   when an event is due. CR and XER[CA] are kept in host registers between instructions where possible. The
   interpreter stays as the reference: a lockstep mode runs both and compares the state at each block's end,
   which is how the translator is tested against Mac OS itself and not only against the test vectors. It runs
   in the kernel (big-endian AArch64, no byte swaps on guest memory) and in the native harness on the Mac
   (little-endian AArch64: the same code with byte swaps, `MAP_JIT` memory), so that every test can be run on
   the Mac first.
4. **The kernel's share.** Idle time: when Mac OS sleeps (MSR[POW]), the kernel skips to the next event
   instead of counting through it; the pacing figures (`05-kernel.md` section 5) are revisited with the
   translator's rate.

What this is expected to give is not known until it is measured. Step 1 should remove most of the 31 %;
step 2 is a few per cent; the translator is where a several-fold gain is, as Emu68's own 68k translator shows.

## 4. Record

All native figures are the CD start of `01`'s reference (the ROM, `-ram 256 -n 3000000000 -fixed-clock`, the
Mac OS 9.2.1 CD, a fresh NVRAM), on the development Mac (an M1 Pro, shared with other work: the load average
was 3.5 to 4 during these runs, so a wall time is good to about 10 %). "Identical" means every line of the
harness's output except the times and the translator's own statistics.

### 4 December 2026 (night): the translator, stages 1 to 4

**The reference moved under it.** The first interpreter run of the evening ended `pc=001ca1d4 lr=001ca1b8
msr=00049042, 806331 exceptions`; the same run built from the tree an hour later ends with 804082 exceptions
and the same PC, LR and MSR. Other work was changing the machine's files at the same time (`gossamer.hpp`,
`ata.cpp`, `ati_rage.cpp`); with the translator switched off its hooks change nothing, so the reference is
now the interpreter built from the same tree as the translator, each time.

| Stage | Wall time | Rate | Notes |
|---|---|---|---|
| Interpreter, before the translator | 7.27 s | 413 M/s | the evening's first run |
| Interpreter, the same tree as the translator | 7.3 to 8.8 s | 340 to 410 M/s | varies with the Mac's load |
| Stage 2: every instruction a call to the interpreter (`-jit-interp`), first 200 M | 2.66 s against 0.91 | 75 M/s | the skeleton costs three times the interpreter; branches already translated |
| Stage 3, first batch (integer, branches, loads and stores) | 5.37 s | 558 M/s | 2.9 M blocks translated, 179 000 page invalidations, 257 M returns to the C dispatcher |
| + invalidation by 128-byte piece, links undone | (first 200 M: 0.59 s) | | Open Firmware's start no longer slower than the interpreter |
| + the lookup stub for indirect and cross-page exits | 3.65 s | 822 M/s | returns to C: 58.5 M |
| + second batch (OE forms, `mftb`, SPRs, `lmw`/`stmw`, `lfd`/`stfd`, `tw`/`twi`, `mcrxr`), jump cache 32 K entries | 2.92 s | 1029 M/s | 0.19 % of instructions left to the interpreter |
| + 64 K links and 8 MB of tables | 2.85 s | 1053 M/s | 6 flushes instead of 17; returns to C: 6.25 M |
| + the lookup inline at each indirect exit, exits to other pages linked behind a TLB guard, a full link table flushes | 2.62 s | 1143 M/s | |
| + a write throws away only the blocks whose own bytes it touches | 2.21 s | 1356 M/s | first 200 M: 0.19 s against the interpreter's 0.87; invalidations 6414 instead of 148 829 |

Back to back at the end (load average 4.5 to 6): the interpreter 8.95 s (335 M/s), `-jit-interp` 9.59 s
(313 M/s, identical), the translator 2.21 s (1356 M/s): **4.0 times the interpreter**. The installed hard
disk (`build/install/MacHD-installed.img`, a copy, 3 000 000 000 instructions, Mac OS 9.2 loading its
extensions): the interpreter 14.87 s, the translator 3.61 s (4.1 times), identical output and the same
screenshot.

The last row was the largest single gain. Open Firmware keeps a variable's cell right after the `bl` that
uses it, so its stores land a word past a block's end: in the same 128-byte piece (and the same 64-byte one;
trying those changed 147 000 invalidations into 146 000), but in no block's bytes. The pieces now only say
where to look, and the blocks' own ranges decide.

Every row from stage 3 on ends identical to the interpreter of the same tree. The lockstep check
(`-jit-check`, section 5.8) ran the whole 3 000 000 000 instructions with the second batch: 449 378 616 blocks
each compared with the interpreter, no divergence, 375 s; and again with the final code: 449 233 730 blocks
compared, no divergence, 373 s, the run ending identical to the interpreter's. `test_cpu -jit` (each vector translated as a block of one
instruction): integer 5620 of 5620, all of them through native translations; floating point the same 22
known differences, the same list. `test_disk` 195 of 195, `test_mesh` 192 checks, 0 failed.

What the profile said at each step, in short: first the dispatcher in C (45 % of samples) and the
enter/leave trampoline (15 %); then translation itself (`sys_icache_invalidate`, the emitter) because Open
Firmware writes its Forth dictionary next to its own compiled code, so whole pages of translations were
thrown away tens of thousands of times (one page, `0040c000`, 100 000 times); then the fallbacks: the 68k
emulator's `addco`/`subfco` (43 M executions, its overflow flags), `mftb` (15.9 M, the time base) and
`mfspr`/`mtspr` of the SPRGs and SRRs (11 M). After the second batch the single hottest place is the shared
lookup stub (indirect branches: `blr`, and the 68k emulator's `bctr` to each handler).

Three things the checker taught: a store to a device register can start a DMA, whose writes must not be
counted as the processor's; a block-to-block lookup in check mode runs many blocks in one go, so it is
switched off there; and comparing each write's bytes "as written" is wrong when a later write overlaps it
(the final bytes are taken before the undo).

**The kernel** (`mac.jit=on`, QEMU 8.2.2 `raspi3b` in the container, section 7): builds with warnings as
errors; reaches the 832x624 grey desktop with the question-mark disk, as `mac.jit=off` does. The kernel's
speed calibration measures the first 8 M instructions; with the translator that is Open Firmware compiling
its dictionary (149 000 blocks translated and 41 600 code-page writes in 9 M instructions on the Mac), which
measures translation, not speed: 7.7 M/s cold and 8.1 M/s warm (a second pass from a reset, tried and not
kept) under QEMU, against the interpreter's 10.2.
So with the translator machine time is the G3's own 67 a microsecond unless `mac.ips=` says otherwise; the
pacing already gives up lag rather than chasing it. Free-running under QEMU (machine time 67, which neither
reaches, so the heartbeat's rate is the core's own): the interpreter 9 to 10.5 M/s throughout; the translator
with the final code 19 M/s in the calibration and 37 to 62 M/s from Open Firmware on (4 to 6 times). Before
the last row above, Open Firmware's start under QEMU ran at 1.3 to 2.3 M/s with the translator, because QEMU
too must translate every block the translator writes. **Not tried on a real Pi**; `mac.jit` stays off by
default until the owner has.

**4 December 2026, step 1: cheap TLB invalidation.** `mmuFlush` clears only the entries filled since the last
flush (`Cpu::tlb_filled`, 512 remembered; the whole tables when more were filled); `mtsr` and `mtsrin` clear
only their segment's entries (`mmuFlushSegment`) and nothing when the value is unchanged; a BAT write flushes
only when it changes the BAT. The CD start's reference run (`-fixed-clock`, 3 000 000 000 instructions) ends
in exactly the same state as before (PC 001ca1d4, 806 331 exceptions, 58 504 CD blocks read); the CPU, disk and
SCSI tests pass. Wall time of that run on the development Mac: 8.17 s before, 7.66 s after (6 %); `mmuFlush`
no longer appears in the profile, and `cpuRun` (the interpreter loop) is 94 % of the samples. The share of
flushing differs by phase: it was 31 % in the busiest part of the start, less over the whole run. Not yet
measured on a Pi.

## 5. The translator's design (4 December 2026)

The files: `emu68/src/ppcsys/jit.cpp` (the run time: dispatcher, block table, invalidation, links, the
lockstep check), `jit_translate.cpp` (the code generator), `emu68/include/emu68/ppc/jit.hpp` (the interface),
`jit_internal.hpp` (what the two share), `jit_emit.hpp` (AArch64 encoders). The interpreter's files carry
only marked hooks: four fields at the end of `Cpu` (`jit`, `jit_run`, `jit_slow_writes`,
`jit_page_written`), `cpuExecuteOne()` and the call of `jit_run` in `cpuRun()`, the watched-page branch in
`mmuWriteSlow()` and `physicalWrite()`, `mmuDmaWritten()` (called by `ata.cpp`'s DMA copy), and
`TLB_WATCHED`. With the translator off they cost one null test per `cpuRun` pass and one per slow write.

**Why not Emu68's own pieces.** Emu68's PowerPC translator (`src/PPC_*.cpp`) is a user-mode engine (section
2 of `01`); its code is tied to the kernel (its register-variable PC in w18, TLSF, the 68k globals) and its
instruction translations assume guest address = host address, so none of it is reused. `include/A64.h`'s
encoders are sound but the header needs the 68k translator's `host_flags`, `kprintf` and
`RegisterAllocator.h`, and cannot be built in the native harness; `jit_emit.hpp` is a small set of encoders
with the same encodings, written for both builds. Emu68's ideas are reused: blocks entered through a
trampoline that keeps the context in a fixed register, exits patched to jump straight to the next block,
cache maintenance by `arm_flush_dcache_for_jit` and `arm_flush_icache_for_jit` in the kernel.

### 5.1 Blocks and their keys

A block is straight-line code inside one 4 KB page: from its entry to a branch, an instruction that changes
the MSR or the address translation (`sc`, `rfi`, `mtmsr`, `mtsr`, `mtsrin`, `tlbie`, `tlbia`, `mtspr` of a
BAT or SDR1), an opcode that is no instruction, the end of the page, or 64 instructions. It is looked up by
its effective address, its physical address (from the execute TLB, so a change of mapping is a different
block) and the MSR bits it depends on (`PR`: privileged instructions are translated for supervisor blocks
only; `FP`: `lfd`/`stfd` are translated only where the FPU is on). The effective address is in the key
because relative branch targets are computed from it.

The dispatcher (`jitRun`, in place of `cpuRun`'s inner loop) looks the PC up in a direct-mapped jump cache
(32 K entries), then in a hash table, then translates. It runs a block only when the block's whole length
fits before `stop_at`; otherwise the interpreter steps one instruction (so the instruction count reaches each
event exactly as the interpreter's would).

### 5.2 Code memory

The embedder gives code memory and table memory (`JitHost`). The native harness maps 32 MB with `MAP_JIT`,
switches it with `pthread_jit_write_protect_np` around every write and calls `sys_icache_invalidate`; the
kernel carves 16 MiB, maps it executable at `0xffffffe400000000` beside Emu68's two JIT pools, and calls
Emu68's cache functions. Instruction words are always stored little-endian (`Emitter::emit` swaps them on the
big-endian kernel); guest data needs a byte swap (`rev`) on the little-endian Mac only, decided at compile
time. When the code memory or the block table is full, everything is thrown away (a flush) and translation
starts again.

### 5.3 Registers

Fixed: x19 the `Cpu`, x20 the instruction count at the block's entry, x21 and x22 the read and write TLB
tables of the current MSR (an instruction that changes the MSR ends the block and goes back through the
dispatcher, which reloads them), x28 one value an instruction keeps across a call. Guest registers r0-r31,
LR, CTR, CR and XER are cached in x23-x27 (callee-saved) and x9-x15 (caller-saved, reloaded after a call),
loaded on first use and written back, if changed, before every exit and every call that can see them. CR and
XER are whole 32-bit words in host registers; a comparison builds its 4-bit field with two `csel`s and
inserts it with `bfi`; a conditional branch is one `tbz`/`tbnz` on the CR bit. The carry and overflow of
`addc`, `adde`, `subfc`, `subfe` and their relatives and OE forms are the host's own C and V flags (PowerPC
subtraction is rB + ~rA + 1, as AArch64's `subs` and `sbcs` are).

### 5.4 Memory access

Loads and stores look the software TLB up inline: index by the first byte's page, compare the entry's tag
with the *last* byte's page (an entry's tag always has the entry's own index, so equality means both bytes
are on the tag's page), then load through the entry's addend. A miss calls `mmuReadSlow` or `mmuWriteSlow`
with the exact PC and count stored first; after it, the block leaves if `stop_at` has been reached (a device
may have raised an interrupt). `lmw`/`stmw` and `lfd`/`stfd` take the whole access through one lookup and
leave everything else to the interpreter.

### 5.5 Code that is written over

A page that holds translated code is *watched*: its bit is set in `jit_slow_writes`, and its write TLB
entries carry `TLB_WATCHED`, a tag bit the fast path never matches. `mmuWriteSlow` then uses the entry's
translation as a hit would (so the page table's R and C bits see exactly what they would without the
translator; re-walking the table on every store set them again and changed what Mac OS saw) and calls
`jit_page_written` before storing. Within a page, the translator knows which 128-byte pieces hold code (for
the first 256 MB of physical memory); a write that misses them costs nothing more. One that hits them looks
at the page's blocks and throws away those whose own bytes it touches, undoes the links into them, and sets
`stop_at` to 0, so that the running block, if it is one of them, leaves at its next check; the interpreter's loop then calls `serviceEvents`,
which with nothing due does nothing. DMA into memory (`ata.cpp`'s copy, `physicalWrite`) goes through the
same function. `icbi` and `isync` are therefore no-ops, as in the interpreter.

### 5.6 Exceptions and time

Time is the instruction count, kept exact: within a block x20 holds the count at entry, and the count of any
point is x20 plus the instruction's index. Before every call that can raise an exception or observe time (a
slow load or store, an instruction run by the interpreter), the block stores `cpu->pc` and
`cpu->insn_count` exactly; a synchronous exception unwinds from inside the call to `cpuRun` as it does in
the interpreter, with the guest registers already written back. `mftb` and `mfspr` of the time base compute
`cpuTimeBase()` inline from x20 (a 128-bit product by `mul` and `umulh`). Each exit stores the count.

### 5.7 Exits, links and the lookup stub

A direct exit ends in a branch to a stub that returns the exit's address to the dispatcher, which patches the
branch to jump straight into the target's block (a *link*; the target's entry checks `stop_at` first). Links
join blocks of one mode; each is recorded on its target and undone when the target is thrown away. Within a
page the two blocks share their translation. An exit to another page first compares the execute TLB's entry
for the target page with the physical page the target was translated from (written into the exit's
`movz`/`movk` when it is linked), so a link is only taken while the mapping is the one it was made under.
Indirect branches (`blr`, `bctr`) do the dispatcher's lookup inline (execute TLB, jump cache, about 25
instructions), each with its own host `br`, which branch predictors handle far better than one shared jump;
the same code, shared, serves instructions that end a block without changing the MSR (`mtsr`, `tlbie`...).
Instructions that change the MSR return to the dispatcher. A full link table schedules a flush.

### 5.8 The lockstep check (`-jit-check`, `mac.jit=check`)

Each block runs translated, with every store taking the slow path and recorded (address, old bytes) and
every device access recorded; then memory is put back, the architected state restored, and the interpreter
runs the same number of instructions with the devices' answers replayed and their writes compared instead
of made. Registers (GPRs, FPRs, PC, LR, CTR, CR, XER, FPSCR, MSR, SRs, all SPRs, the reservation), the
instruction count, the decrementer, the time base and the memory written must agree; the first divergence
stops the machine with the block, its instructions and the registers that differ. A store's DMA (a device
writing memory because of the store) happens once and is neither undone nor compared. It does not test the
inline store fast path (every store is slow in it); the end-to-end comparison with the interpreter does.

### 5.9 The fallback

Any instruction without a translation of its own is a call to `jitFallback`, which runs the interpreter's
`execute()` for that one instruction (`cpuExecuteOne`). Translations are therefore added one at a time, by
measurement (`run_gossamer -histogram N` prints the instructions the interpreter still runs for the
translator), and correctness never depends on coverage. Floating-point arithmetic, `dcbz` (the interpreter's
probe re-walks the page table, which the fast path would not), `lwarx`/`stwcx.`, the string instructions,
`rfi`, `sc` and the rest of the system instructions are on it.

## 6. What next (4 December 2026)

In the order the measurements suggest:

1. **Measure on a real Pi 3B** (`mac.jit=on`), with and without; QEMU's timing says little about a
   Cortex-A53, and this is where the next choices come from.
2. **Indirect branches.** The 68k emulator ends every 68k instruction's handler with a `bctr`: about 25
   host instructions of lookup each. A return-address cache for `bl`/`blr`, and a direct table from the
   68k opcode's handler address to its block, would cut that.
3. **Fewer flags and stores.** CR fields are computed eagerly; most are overwritten before being read. Keep
   the last comparison's operands and build the field only when it is read or at an exit. Guest registers
   are written back at every exit even when the next block reloads them at once.
4. **The kernel's pacing with the translator** (step 4 of section 3): machine time fixed at 67 a microsecond
   is a guess; measure Mac OS's rate on the Pi and choose from that, or adjust as it runs.
5. **Code memory.** The kernel has 16 MiB; the CD start used 22 MB of the harness's 32 before its two flushes.
   Code size (the inline lookups, the write-backs at each exit) and the number of flushes on the Pi should be
   watched (the heartbeat's translator line). Done on 5 December: section 7.
6. `dcbz` (1 M executions), `lwarx`/`stwcx.` (1.2 M), `rfi` (0.8 M) and DEC reads and writes are what the
   interpreter still runs most; floating-point arithmetic is all on the interpreter and has not been measured
   in an application yet.

## 7. The code memory and the code's size (5 December 2026)

**What the Pi showed.** The first hard-disk start on a Pi 3B with the translator (`05-kernel.md` section 15)
reached the Mac OS 9.2.1 desktop, slowly: between 5 and 55 million instructions a second from one heartbeat
to the next, 27 flushes of the whole code memory and 355 thousand code pages written by 3 thousand million
instructions. The harness on the same disk with the kernel's sizes (`-ram 640 -jit-code 16`) showed the same
thing once it ran long enough: from 3 to 10 thousand million instructions 21 more flushes and 580 thousand
blocks translated, but only 6 thousand more invalidations. The churn was not code being written over; the
code memory was full every 280 million instructions or so.

**Why.** `run_gossamer -jit-trace` logs every block translated (PC, physical address, mode, instructions,
bytes of code and where) and every flush with its reason; `-jit-dump FILE` writes the code memory at the end
for a disassembler (`clang -c` of a `.incbin` of a slice, then `objdump -d`). Over 10 thousand million
instructions of the disk start: 233 thousand distinct blocks (PC, physical, mode), 672 thousand
translations, every flush "the code memory full" at 14 to 36 thousand blocks. The code was 84 bytes for each
PowerPC instruction, 21 host instructions; 16 MiB held a tenth of the working set. A disassembled block
(`cmpwi r3,0; beqlr`, 256 bytes) and a block of 28 stores and loads (1832 bytes) showed where it went: each
load and store carried its own slow path (write the cached registers back, store the PC and the count, a
64-bit address in four instructions and `blr`, reload the caller-saved registers, the stop check with
another write-back), 31 to 45 words beside a fast path of ten; each `blr`/`bctr` carried the 25-instruction
lookup; each exit a 64-bit block address in four instructions.

**What was changed,** measured over the first 3 thousand million instructions of the disk start (bytes of
code for each PowerPC instruction translated):

| Change | Bytes |
|---|---|
| As it was | 97.1 |
| Write-through: the guest registers an instruction changed are stored at its end, so a slow path or an exit has (almost) nothing to write back | 91.5 |
| Shared slow paths (`jit->slow_read`, `slow_write`, `slow_fallback`, in the trampolines): a block calls them with `bl`; they store the PC and the count, keep x9-x15 across the call, and leave the stop check's answer in the flags. Exits load the block's address from a literal after the block's code; `exit_link` and `exit_at` stores the count and the PC once | 67.0 |
| `blr`/`bctr` through the shared lookup stub instead of a copy at each | 62.4 |
| The slow paths find the PC from their return address (`jitSlowEnter`: the blocks lie in code memory in the order of the block table, so halving finds the block); a site is `movz w17, #index` and `bl` | 59.4 |
| The slow paths of loads and stores after the block's code, so that the fast path has no taken branch | 57.8 |

The kernel is big-endian, so its loads and stores also lose the byte reversal the harness needs: its code is
smaller still. Tried and taken back: the block-entry check's exit as a `bl` to a stub that finds the PC the
same way (three words a block less) stopped Open Firmware early with the PC at 0, though the lockstep check
passed (there every block runs alone); not understood, left as it was.

**The memory.** The kernel's code memory is now 64 MiB (`mac.jitmb=` from 1 to 96; a block's branch reaches
128 MiB), the tables scale with it (`jitDataBytes()`: 2 MiB and a third of the code's size, the blocks and the
links in it, as many links as blocks). The Pi had 112 MiB that nothing used once the Macintosh's 640 were
chosen, so the Macintosh still gets 640 MiB (QEMU: "740 free ... 688; the Macintosh gets 640").

**Results.** The harness, the disk start to the desktop over 10 thousand million instructions: 288 thousand
blocks translated, one flush (the code memory, during the start), 35 MB in use at the end (before: 697
thousand blocks and 22 flushes at 16 MiB). The kernel under QEMU, same disk: after the start 67 million
instructions a second (the paced rate, 20 to 23 % asleep), about 50 new blocks a heartbeat, 2 flushes in 21
thousand million instructions. Checks: `test_cpu -jit` integer 5620 of 5620, floating point the 22 known;
`-jit-check` over 400 million instructions of the disk start, 122 million blocks compared, no divergence; the
desktop the same as before. Not yet on the Pi.

What next, after the Pi's numbers: the CR fields (nine instructions for `cmpwi`, mostly overwritten before
they are read), the block-entry check (eight words a block), and the counter on the Pi (`05-kernel.md`
section 15).

## 8. Where the speed is: the analysis of 5 December 2026, and the plan

Three sources: Emu68's own 68k translator in this tree (`src/M68k_*.c`, `src/aarch64/`, `include/A64.h`,
`RegisterMapping.h`, read for what it does that this translator does not), published descriptions of other
translators (Dolphin's JitArm64, QEMU's TCG, Cemu, Xenia, RPCS3, Rosetta 2, Box64, FEX; techniques only, from
their documents, papers and posts: they are GPL and nothing of them is copied), and the measurements above.

**Does PowerPC map onto AArch64 one to one?** For the arithmetic, almost: `add`, `subf`, `and`, `or`, the
shifts, `rlwinm` (`ubfx`/`ubfiz`/`ror` and a logical immediate), `rlwimi` (`bfi`), `mullw`, `divw` are one or
two host instructions each today. The cost is around them: a load or a store is ten host instructions (the
software TLB), a compare nine (the CR field built at once), every instruction ends with stores of what it
changed (write-through, section 7), and a block of a few instructions carries an entry check and its exits.
The A53 is in order, has a 32 KB instruction cache and no branch target buffer (a taken branch costs about
three cycles): at 58 bytes a guest instruction the cache holds about 560 of them, so code size is speed there.

**What Emu68's 68k translator does that this one does not** (file and line in the tree):
1. Guest registers live in host registers for good (`RegisterMapping.h`); blocks never load or store them.
2. Condition codes are the host's NZCV, computed only for the flags something reads (`M68K_GetSRMask`
   looks 20 instructions ahead, through branches), and a compare and its branch become `cmp` and `b.cond`.
3. Blocks are traces: a conditional branch continues on the predicted path with a side exit after the
   block's body, `bsr` and `rts` are followed inline with a check, loops are unrolled and close on
   themselves (`M68k_Translator.c`, `M68k_LINE6.c`).
4. Memory is a host pointer: the 68k's space is mapped by the host MMU and I/O pages fault into a handler
   that decodes the access (`vectors.c`). One instruction a load.
5. Changed code is found from the guest's cache instructions and a checksum when the block is next used,
   not by watching writes (`M68K_VerifyUnit`).

**The plan, in order** (each step measured on the Pi with the heartbeat's translator line, and checked with
`test_cpu -jit` and `-jit-check` before the next):
1. **CR fields only when read.** A backward pass over the block finds which CR fields are read before
   they are overwritten; a compare whose field the block's own `bc` reads becomes `cmp` and `b.cond`;
   fields still live at an exit are built there (CR stays exact at every exit and slow path, where an
   exception can see it). XER[CA] kept in the host carry flag between `addc`/`adde`/`subfc`/`subfe`.
   Cheap, and it shrinks the code.
2. **Registers written back at exits, not after every instruction.** The slow paths already find their
   instruction from their return address; the same table gives them the registers to store.
3. **Returns and the 68k emulator's dispatch.** `bl` pushes the guest and host return addresses on a
   small stack; `blr` checks it and returns with the host's `ret`. The dispatch `bctr` (hundreds of
   targets, which no predictor follows) gets a five-instruction table instead of the 25 of the lookup. First
   confirm which 68k emulator Mac OS 9.2 runs on this machine (the interpreter in the ROM or the DR emulator,
   which writes PowerPC code and would make step 5 matter more).
4. **Blocks through branches** (traces within a page): `b` followed, `bc` continued on the likely path with
   a side exit, a loop closed on itself. Gives steps 1 and 2 more to work with.
5. **Invalidation by the guest's own `icbi`** with a checksum, instead of watching every write to a page
   with code: the Pi wrote over code pages 940 thousand times in a start where the harness, with the same
   disks, saw 22 thousand; why the Pi differs is not known yet (the counter, `05-kernel.md` section 15, is
   being looked at first).
6. **Memory through the host MMU ("fastmem").** The guest's BATs and page table mirrored into host page
   tables, a window for each of real mode, supervisor and user; a load is one instruction, an unmapped page
   or a device faults into a handler, the Changed bit by mapping read-only until the first write. The largest
   gain (about nine instructions each load and store) and the largest piece of work; Emu68 does the same for
   the 68030 (`mac.mmu=full`).

**The disk.** The start read 120 thousand blocks (58 MB) from the card at about 16 MB/s with a 16 MB cache of
32 KB pieces; that is a few seconds of a start of minutes, so the disk is not where the time goes now.
Read-ahead of the next pieces and a larger cache would help the CD's large files later.

## 9. The first full-speed desktop on the Pi, and what churns (5 December 2026, evening)

Two changes went into the kernel before this start: the clock (`05-kernel.md` section 15: every wait and the
pacing on the SoC's system timer, since the generic counter keeps starting again) and a cache of
`jitSlowEnter`'s answers by call site. A profile of the harness at the desktop (`/usr/bin/sample`, 10 s) had
`jitSlowEnter`'s halving on top (727 samples of about 3000): slow paths are far more frequent than assumed,
mostly TLB misses after Mac OS changes a segment register (`translate`, `mmuFlushSegment` next in the
profile). With the cache it fell to 86; translated code is about 60 % of the time, the dispatcher 14 %, the
interpreter's fallbacks 8 %.

**On the Pi 3B** (translator, hard disk and CD, the owner using the mouse: 1302 movements, 48 clicks): the
start runs at 16 to 55 million instructions a second; from 5.7 thousand million on, at the desktop, 64 to 67
million, the paced rate of a G3/233, with 22 to 29 % of the time asleep. The first time on hardware.

**The churn** (the heartbeat's new "code written over" lines, `jitReportWrites`): of about a million
invalidations, nearly all are pages 0x27AF7000 to 0x27B14000 at the top of the 640 MiB RAM, written by the
instruction at 0x690178C0 (a few by 0x69017D28 and 0x69016CF4). That is the shape of Mac OS 9's dynamically
recompiling 68k emulator writing PowerPC code into its cache: each time it recompiles, this translator throws
away its translation of what was there. It peaks while 68k code runs (the start, control panels). Every store
to such a page also takes the slow path while the page holds translations, whether it touches code or not.
That makes step 5 of section 8 (invalidation by the guest's `icbi` with a checksum, stores to code pages fast)
the next target for the start's speed; the desktop is already at the paced rate.

## 10. Changed code found by the guest's `icbi` (5 December 2026, evening)

Until now every page holding translated code was watched: a store to it went through the slow path (C, the
TLB's translation, the check of the 128-byte pieces) whether it touched code or not. On the Pi the 68k
emulator writes its PowerPC code cache all the time (section 9), so its stores went slow as well as throwing
code away. The PowerPC architecture already requires a program that writes code to say so: `dcbst`, `sync`,
`icbi` for each cache block, `isync` (a 750's instruction cache does not see stores or DMA). So now:
- the processor's stores are no longer watched (`Cpu::jit_watch_stores` false; no TLB entry is marked
  `TLB_WATCHED`, `mmuWriteSlow` does not call the translator);
- `icbi` is the interpreter's again (translated blocks fall back for it) and throws away the translations of
  its 32-byte block (`jit_page_written` with the block's physical address, found through the data side's
  translation, else the instruction side's);
- a device's writes (the disk's DMA, `mmuDmaWritten`, `physicalWrite`) are still watched, since software that
  loads code by DMA and forgets `icbi` works on a real Mac often enough by luck;
- `mac.jitwatch=on` (`-jit-watch` in the harness) brings the old way back, for software that writes code
  without `icbi`; the lockstep check always watches every store.

Harness, hard disk and CD to the desktop, 10 thousand million instructions: the same end state and a
byte-identical screen either way (16.9 thousand invalidations against 21.7). With the scripted mouse (`-adb
-control`, 25 thousand million): the same end state either way. `test_cpu` integer 5620 of 5620 with and
without the translator, floating point the 22 known; `-jit-check` over 400 million instructions, 122 million
blocks, no divergence. The workload that churned on the Pi (control panels in use) is not reproduced in the
harness: the Pi says whether it helps.

## 11. The speed limit lifted: machine time that follows the Pi (5 December 2026, evening)

Until now machine time was fixed with the translator at 67 instructions a microsecond, a G3/233: on the Pi at
the desktop the Macintosh ran at exactly that with a quarter of the time asleep, so anything busy (a
benchmark) could go no faster. `gossamerSetSpeed()` changes the rate while the machine runs: the time base and
the decrementer keep their values (`cpuSetTimeBaseRate`), and the Cuda's clock, which counts seconds of
instructions, is moved on to now at the old rate first, so the Macintosh's clock does not jump. The CPU counts
the instructions it skips while asleep (`Cpu::insn_idle`, MSR[POW]).

Three ways of choosing the rate were tried under QEMU (the Pi's disk, the translator):
1. From the measured rate while not asleep, 85 % of it: machine time ahead of real time, so the pacer slept
   15 % while the Pi could have run, and during the start the rate fell to 20.
2. The same at 97 %: at the desktop it settled at 16 with a third of the time asleep. The measured rate is
   not the Pi's: at a slower machine time Mac OS's housekeeping, which is per second of machine time
   (interrupts, task switches, the cursor), is a larger share of the instructions, and that code is the
   slowest for the translator; the rate fed on itself downwards.
3. From the outcome, as it is now: once a second, if the pacer slept although the Macintosh was not asleep
   (ahead of real time after running) by more than 3 % of the second, the rate goes up by that share (at most
   a quarter); if machine time was given up (behind), it goes back down by that share, never under the
   start's rate (67 with the translator, the measured rate with the interpreter); asleep, it stays. With
   `mac.ips=N` the rate is fixed as before. The heartbeat says the rate ("machine time N a microsecond").

Under QEMU the start is as before and the idle desktop stays at 67 (all its sleep is the Macintosh's own); a
busy Macintosh on a Pi with time in hand is what raises it, and that is for the Pi to show (Speedometer).

## 12. Fewer trips through the dispatcher (5 December 2026, evening)

Measured on the Pi's own disk (copied from the card, Virtual Memory off) with the CD, 8 thousand million
instructions: 15.4 million dispatcher passes, 8.8 million of them misses of the jump cache, 316 thousand blocks
translated for 163 thousand distinct (PC, physical) pairs. Two causes:

1. **MSR[FP] in the block's key.** Mac OS 9 turns the FPU on and off with every task, so 35 thousand blocks
   existed twice, 34 thousand of them differing only in FP; the two copies fought over one jump cache slot.
   First tried: a block without native floating point ignores FP (`JitBlock::mode_mask`); fewer blocks (263
   thousand), but an exit from such a block cannot be linked to one that depends on FP, and unlinked exits
   tripled. Now FP is not in the key at all (`JIT_MODE_BITS` is MSR[PR]): floating point is always translated
   natively, and a block's first floating-point instruction checks MSR[FP] once (`ldr`, `tbnz`); clear, the
   block leaves at that instruction, and the dispatcher, seeing `needs_fp` with FP clear, has the interpreter
   run it, which raises the FP-unavailable exception as before.
2. **The jump cache's size.** 32 thousand entries indexed by the PC: code 128 KB apart shares a slot, and Mac
   OS's code is far larger. Now 256 thousand (2 MB of the tables; `JIT_DATA_FIXED_BYTES` 4 MB).

| | dispatcher passes | jump cache misses | blocks translated | unlinked exits |
|---|---|---|---|---|
| before | 15.4 M | 8.8 M | 316 k | 261 k |
| FP ignored where unused | 16.1 M | 7.7 M | 263 k | 776 k |
| FP checked in the block | 15.5 M | 7.7 M | 263 k | 214 k |
| and the jump cache 256 k | 7.1 M | 0.3 M | 220 k | 177 k |

`test_cpu -jit` integer 5620 of 5620, floating point the 22 known; `-jit-check` 400 million instructions, no
divergence; the desktop the same (the menu bar's clock aside: the harness starts it from the host's time).
What is left at the dispatcher is mostly misses of the execute TLB (1.5 million) after Mac OS changes a segment
register: step 3.

## 13. The TLB across Mac OS's address-space switches (5 December 2026, night)

Counted on the Pi's disk with the CD, 8 thousand million instructions: 276 thousand segment register changes,
every one of the sixteen flipping between two values (`F00000` and `F00001`, `E00000` and `E00001`, ...),
about 16 700 times each: Mac OS 9 switches between two address spaces, and each switch threw away the
translations of all sixteen segments. Only 3 400 of the changes found more than `TLB_FILL_LOG` entries and
emptied everything. The BATs change at the same switches: `mmuFlush` ran 134 thousand times.

Now:
- `mmuSwitchSegment` (`mtsr`, `mtsrin`): the segment's entries are put aside in one of two banks under the
  value it had (`Cpu::tlb_banks`, 96 entries each), and those kept for the new value come back into their
  slots if nothing newer has them.
- A changed BAT invalidates only its old and its new block (`flushBatBlock`, `mmuFlushRange`), in the
  tables and in the banks of the segments the block covers; before, it emptied every table.
- `mmuFlush` (SDR1, `tlbia`, a region moved) and `tlbie` (`mmuFlushPage`) clear the banks as well, so a
  restored entry is one that would still be made the same way (the R and C bits are only cleared by Mac OS
  with a `tlbie` after).

Execute TLB misses went from 2.27 to 1.77 million, dispatcher passes from 8.4 to 8.0 million: less than
hoped, since a BAT that covers the switched regions changes at the same switches and takes many of the kept
entries with it. Keying a whole snapshot by all the segment registers and BATs together would keep more; the
remaining cost is estimated at a few per cent and left for later. Checks: `test_cpu` integer 5620 of 5620 with
and without the translator; `-jit-check`, no divergence; the desktop the same.

## 14. A benchmark in the harness, and the dispatcher's three biggest callers (5 December 2026, night)

**The yardstick.** `build/bench/bench.sh [options]` boots the Pi's disk (a copy of the card's `MacHD.img`) in
the harness with the scripted ADB mouse, opens Macintosh HD, Utilities and Speedometer 4.02, dismisses its
splash and registration dialog, runs its benchmark mix (Command-B) and quits after 40.8 thousand million
instructions; it prints the time and the translator's counters. Speedometer's own scores are not the measure:
it times itself in machine time, so under the paced rate it reports the rate the kernel gives the Macintosh,
not what the Pi achieves (section 11; on the Pi it read CPU 4.6 whatever the translator did). The host's time
for the fixed workload is.

**What the benchmark is made of.** Speedometer 4.02 is PowerPC code (its splash: "PowerPC Version!"), built
for the 601: 17.5 million `mfspr` and 17.5 million `mtspr` of SPR 0, the 601's MQ register, which a 750 does
not have. Each raises the illegal-instruction exception and Mac OS's nanokernel emulates it (with a `twi`,
17.5 million, and an `rfi`, 31 million in all). A real G3 pays the same; implementing MQ would make this one
benchmark fast and is not done.

**Changes**, each measured on the benchmark (21.9 s before):
- The dispatcher fills a missing execute TLB entry itself (`mmuFillExecute`, as a fetch would, R bit set) and
  goes on to the block, instead of having the interpreter run one instruction: single steps 19.2 million to
  0.8 million. This first set off 24 flushes: an exit already linked to another page, whose guard missed
  after a segment switch, came back and was linked again, filling the link table; `linkExit` now leaves an
  exit alone that already branches to its target. 21.3 s.
- `rfi`, `sc` and `mtmsr` (by the interpreter) no longer leave the translated code: the block reloads its TLB
  table registers, the count and the PC and goes on through the lookup, unless stop_at is reached. For that,
  an MSR with EE set no longer sets stop_at to 0 unless an interrupt is waiting (the external line or a
  decrementer exception held); one raised later stops the loop itself (`cpuSetExternalInterrupt`, the
  decrementer at stop_at). Dispatcher passes 83 million to 51 million; 21.4 s on this Mac, where the
  dispatcher is cheap. On the Pi's in-order core it is not; the Pi will say.

What is left in the benchmark is the cost of the interpreter's fallbacks (153 million, each through the shared
stub, a C call and a full decode) and the exceptions themselves. Checks: `test_cpu -jit` integer 5620 of 5620,
floating point the 22 known; `-jit-check`, 122 million blocks, no divergence; the desktop as before.

## 15. Blocks through `b`, and three fallbacks translated (5 December 2026, night)

`build/bench/boot.sh` times the Pi's disk to the desktop in the harness (7 thousand million instructions):
5.2 s, the same to within 0.15 s from run to run. A profile of it (`sample`, 5 s): translated code 42 %, the
host's file reads 9 % (the harness's disk), the interpreter's floating-point arithmetic 7 %, the host's
instruction cache flushes after translation 7 %, the interpreter's other fallbacks 5 %.

- **Blocks follow a plain `b`** (no link, relative) to an instruction of the same page not in the block yet:
  the block goes on at its target, the `b` costs nothing but its count. A block's instructions need not
  follow on from its entry, so it keeps the span of its page they lie in (`span_start`, `span_end`, for the
  pieces watched and for invalidation), and the slow paths' argument packs the instruction's word in the page
  with its place in the block (`slowArgument`, `jitSlowEnter`). The first version computed the exit of a
  block that ran to the end of its page with an OR, which lost the carry into the next page (the lockstep
  check stopped Open Firmware at once); it is an addition now. Fewer exits (links 172 to 160 thousand), the
  boot's time the same here.
- **`lwarx`, `stwcx.` and `dcbz` translated** (1.5, 1.5 and 2.8 million fallbacks in the boot): the load and
  the reservation; the reservation checked inline, the store, CR0; the 32-byte block zeroed with two `stp`
  when it is memory, the interpreter otherwise. The boot's fallbacks: 13.8 million (0.2 %).

On this Mac the boot's time does not move (5.0 to 5.3 s): its cores take the interpreter's fallbacks and the
dispatcher's passes in their stride. The Pi's in-order core does not, and the Pi is where these are measured.
Floating point by the interpreter is the largest fallback left; translating it exactly (the FPSCR's sticky,
summary and result-class bits around the host's arithmetic) is a piece of work of its own.
Checks: `test_cpu -jit` integer 5620 of 5620, floating point the 22 known; `-jit-check`, 119 million blocks, no
divergence.

## 16. Side exits: blocks through conditional branches (5 December 2026, night)

A `bc` with a condition, no link and a relative target (`isSideExit`) no longer ends a block: the block goes
on with the next instruction and the taken way leaves through an exit of its own (`branch(op, true)`: the
condition tested, the taken exit, the not-taken way landing on the rest of the block). Every register is
mapped before the condition is tested (as for a block's last branch), so the exit and the rest see the same
cache; the exit writes back what is changed (the CTR of a `bdnz`) and adds its own count to x20, the rest does
not. A loop's backward branch is such an exit; linked, it goes back to the block's entry, whose check keeps the
loop to stop_at.

Boot benchmark: 4.95 s (5.2 before), blocks of 10.7 instructions on average (7.4), links 147 thousand (160).
Checks: `test_cpu -jit` integer 5620 of 5620, floating point the 22 known; `-jit-check`, 104 million blocks,
no divergence; the desktop the same. Condition-register fields computed only when read (section 8, step 1)
come next on top of this: longer blocks are what give them fields to leave out.

## 17. The first real Pi: a Pi 3 in an SE (7 December 2026)

The owner's Pi 3 in the SE (`mac.board=se mac.cpu=ppc mac.jit=on`, the kernel of commit 5f119bc, both display
cards: the SE's screen and HDMI at 2560 x 1440 in thousands of colours) ran Mac OS 9.2.2 from a hard disk image.
Its saved log (60 heartbeats, about five minutes, the processor mostly idle at the Finder) shows:

- **The machine at its full rate.** 66 960 to 67 040 thousand instructions a second at every heartbeat, the G3/233
  the pacing aims at, with the core asleep about half of each second (46 to 51 %). On the interpreter the same Pi
  ran at about 17 million a second, awake all the time (`03-disk.md` section 13's tester's log). So the
  translator gives at least four times the interpreter's speed here, and the cap, not the Pi, sets the rate.
- **The code memory.** 617 000 blocks translated, 57 MB of the 64 MB in use, 6 flushes; about 460 thousand
  instructions a second still through the interpreter and 53 thousand dispatches. No `jit` complaint and no
  stall in Mac OS's own code.
- **A false stall.** The heartbeat's `stalled:` lines appeared in Mac OS 9's idle loop (`mtmsr` with MSR[POW],
  `isync`, `b .` at 001F3DF4, translation off): with the translator the core is ahead and is asleep only about
  half the time, so the "mostly asleep" test (`05-kernel.md` section 17) no longer kept the idle task out. The
  report now also leaves out a processor whose MSR has POW set.

The pointer moved in jerks. That is the HDMI picture, not the processor: the display reported 21 to 24 frames
converted a heartbeat, under 5 a second. The display card has no hardware cursor, so each move of the pointer
is a change to the frame buffer, and the service loop converts 16 384 pixels a turn (about one turn a
millisecond beside the USB polls), so a 2560 x 1440 frame takes about 225 turns. 1024 x 768 takes 48 and
1280 x 720 56, near the 30 frames a second cap. Open: skip the rows of the frame buffer that did not change
(a copy of the last frame's rows compared before converting), and a hardware cursor for the card.
