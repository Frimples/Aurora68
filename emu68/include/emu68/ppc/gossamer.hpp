/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The Power Macintosh G3 desktop ("Gossamer") around the full-system PowerPC core: the Grackle host
// bridge, the Heathrow I/O controller with its VIA and Cuda, NVRAM, the serial controller and idle
// stand-ins for the cells that are not modelled yet. Like the core it has no run-time library and
// allocates nothing: the host owns the Gossamer struct and the RAM and ROM buffers, and everything
// the machine needs from outside goes through GossamerHost. docs/ppc/02-gossamer.md has the detail.

#pragma once

#include <stdint.h>
#include <stddef.h>

#include "emu68/ppc/cpu.hpp"

namespace Emu68::PPC {

struct Gossamer;

// Physical memory map (address map B of the MPC106)
constexpr uint32_t ROM_BASE = 0xFFC00000;
constexpr uint32_t ROM_SIZE = 0x00400000;
constexpr uint32_t PCI_IO_BASE = 0xFE000000;
constexpr uint32_t GRACKLE_CONFIG_ADDRESS = 0xFEC00000;
constexpr uint32_t GRACKLE_CONFIG_DATA = 0xFEE00000;
constexpr uint32_t BOARD_REGISTER_BASE = 0xFF000000;
constexpr uint32_t PCI_MEMORY_BASE = 0x80000000;
constexpr uint32_t HEATHROW_SIZE = 0x00080000;

// What the host keeps between runs
enum StorageKind {
    STORAGE_NVRAM,                    // 8 KB, Open Firmware's and Mac OS's settings
    STORAGE_PRAM,                     // 256 bytes inside the Cuda
};

// What is on an IDE channel as disk 0 to 3
enum DiskKind {
    DISK_HARD,                        // an ATA hard disk
    DISK_CDROM,                       // an ATAPI CD-ROM drive: read-only, the medium may be absent or change
};

enum PowerRequest {
    POWER_NONE,
    POWER_DOWN,
    POWER_RESTART,
};

// The machine's view of the world outside. Any callback may be null.
struct GossamerHost {
    void* opaque;
    // One line of diagnostics, without a newline
    void (*log)(void* opaque, const char* line);
    // The serial ports: channel 0 is A (the modem port, Open Firmware's ttya), 1 is B
    void (*serial_out)(void* opaque, int channel, uint8_t character);
    int (*serial_in)(void* opaque, int channel);          // the next character, or -1 for none
    // Persistent storage: load returns false when there is nothing stored yet
    bool (*storage_load)(void* opaque, StorageKind kind, uint8_t* data, uint32_t size);
    void (*storage_save)(void* opaque, StorageKind kind, const uint8_t* data, uint32_t size);
    // Seconds since midnight, 1 January 1904, local time; asked once at reset
    uint32_t (*time_of_day)(void* opaque);
    // The guest asked the Cuda to switch off or restart; the core has been stopped
    void (*power)(void* opaque, PowerRequest request);
    // An access no device claimed
    void (*unknown_access)(void* opaque, uint32_t address, int size, uint32_t value, bool is_write);
    // The ATA disks, in 512-byte blocks. Disk 0 and 1 are the first IDE channel's drive 0 and 1, disk 2
    // and 3 the second channel's. disk_blocks gives a disk's size, 0 for no disk; it is asked at reset.
    // read and write return false when the blocks could not be moved.
    uint32_t (*disk_blocks)(void* opaque, int disk);
    bool (*disk_read)(void* opaque, int disk, uint32_t block, uint32_t count, uint8_t* data);
    bool (*disk_write)(void* opaque, int disk, uint32_t block, uint32_t count, const uint8_t* data);
    // The display has reached the end of a frame's displayed lines (vertical blanking begins)
    void (*display_frame)(void* opaque);
    // Which of the disks are CD-ROM drives; null means none is. A CD-ROM drive is there whether or not it
    // holds a disc: disk_blocks gives the image's size in 512-byte blocks (a disc's 2048-byte sectors are
    // four of them each) or 0 for an empty drive, and disk_write is never called for it. Asked at reset.
    DiskKind (*disk_kind)(void* opaque, int disk);
};

// Timed events, as instruction counts (the core's only clock)
enum TimerId {
    TIMER_VIA_T1,
    TIMER_VIA_T2,
    TIMER_VIA_SHIFT,                  // the shift register interrupt that ends a Cuda byte
    TIMER_CUDA_TREQ,                  // the Cuda asserting TREQ for its response
    TIMER_CUDA_POLL,                  // ADB autopoll and the one-second tick
    TIMER_MESH,                       // the end of a SCSI selection
    TIMER_RAGE_VBL,                   // the display: the start and the end of vertical blanking
    TIMER_ATA_0,                      // an IDE channel's interrupt, a moment after its cause
    TIMER_ATA_1,
    TIMER_CARD_VBL,                   // the display cards' vertical blanking, 60 times a second
    TIMER_COUNT,
};

constexpr uint64_t TIMER_IDLE = UINT64_MAX;

// Grackle (MPC106): host bridge and memory controller
struct Grackle {
    uint8_t config_address[4];        // CONFIG_ADDR, in bus byte order (little-endian on the bus)
    uint8_t config[256];              // its own configuration space, little-endian
};

// Heathrow's interrupt sources: bit numbers in the 64 bits of the two banks
constexpr int IRQ_DMA_MESH = 0;       // the SCSI cell's DBDMA interrupt
constexpr int IRQ_DMA_IDE0 = 2;       // the IDE channels' DBDMA interrupts
constexpr int IRQ_DMA_IDE1 = 3;
constexpr int IRQ_MESH = 12;
constexpr int IRQ_IDE0 = 13;
constexpr int IRQ_IDE1 = 14;
constexpr int IRQ_SCC_A = 15;
constexpr int IRQ_SCC_B = 16;
constexpr int IRQ_VIA_CUDA = 18;
constexpr int IRQ_RAGE = 22;          // the on-board video's PCI interrupt

constexpr int DBDMA_CHANNELS = 16;

struct Heathrow {
    uint8_t pci_config[256];
    uint32_t base;                    // where BAR0 puts the registers; 0 while unassigned
    uint64_t irq_events;
    uint64_t irq_mask;                // bit 31 of the first bank is the mode bit
    uint64_t irq_levels;
    uint32_t feature_control;
    uint32_t aux_control;
    uint32_t id;
    uint32_t sound_control;
    uint32_t codec_control;
};

// The VIA cell: two timers, the shift register and the interrupt flags
struct Via {
    uint8_t port_b_out;
    uint8_t port_a;
    uint8_t direction_b;
    uint8_t direction_a;
    uint8_t shift;
    uint8_t aux_control;
    uint8_t peripheral_control;
    uint8_t interrupt_flags;
    uint8_t interrupt_enable;
    uint8_t t1_latch_low;
    uint8_t t1_latch_high;
    uint8_t t2_latch_low;
    uint16_t t1_counter;              // the value loaded at t1_started
    uint16_t t2_counter;
    uint64_t t1_started;
    uint64_t t2_started;
    bool t2_armed;
};

constexpr int ADB_MAX_DEVICES = 4;
constexpr int ADB_KEY_QUEUE = 32;

enum AdbKind {
    ADB_NONE,
    ADB_KEYBOARD,
    ADB_MOUSE,
};

struct AdbDevice {
    AdbKind kind;
    uint8_t address;
    uint8_t handler;
    bool srq_enabled;
    bool collision;
    // Keyboard
    uint8_t keys[ADB_KEY_QUEUE];      // key transitions waiting for a Talk register 0
    uint8_t key_head;
    uint8_t key_count;
    uint16_t modifiers;               // register 2, a 0 bit is a key held down
    uint8_t leds;
    // Mouse
    int32_t delta_x;
    int32_t delta_y;
    uint8_t buttons;                  // bit 0 is the button, 1 is down
    bool changed;
};

struct AdbBus {
    AdbDevice devices[ADB_MAX_DEVICES];
    int device_count;
    uint8_t reply[8];
    int reply_count;
    uint32_t random;
};

constexpr int I2C_MAX_DEVICES = 6;

enum I2cKind {
    I2C_EEPROM,                       // a memory with an address pointer; read-only here
    I2C_CLOCK_GENERATOR,
};

struct I2cDevice {
    I2cKind kind;
    uint8_t address;                  // 7 bits
    uint8_t pointer;
    uint8_t write_index;              // bytes written since the start condition
    uint8_t data[256];
};

struct I2cBus {
    I2cDevice devices[I2C_MAX_DEVICES];
    int device_count;
};

constexpr int CUDA_IN_SIZE = 272;
constexpr int CUDA_OUT_SIZE = 16;

// What follows the buffered part of an open-ended response
enum CudaTail {
    CUDA_TAIL_ZERO,
    CUDA_TAIL_PRAM,
    CUDA_TAIL_I2C,
};

struct Cuda {
    bool tip;                         // the lines as levels: true is high, which is negated
    bool byteack;
    bool treq;
    bool sync_state;
    uint8_t in_buffer[CUDA_IN_SIZE];
    int in_count;
    uint8_t out_buffer[CUDA_OUT_SIZE];
    int out_count;
    int out_position;
    bool open_ended;
    CudaTail tail;
    uint8_t pram_address;
    uint8_t i2c_address;
    uint8_t pram[256];
    bool pram_dirty;
    bool autopoll;
    uint8_t autopoll_rate;            // milliseconds
    uint16_t device_bitmap;
    uint8_t one_second_mode;
    bool one_second_first;
    bool one_second_missed;
    uint32_t last_second;
    uint32_t time_base;               // the host's time of day at reset
    uint32_t time_offset;             // what Set Real Time moved it by
    uint64_t time_started;            // the instruction count at reset
    bool file_server;
    bool power_messages;
};

struct EsccChannel {
    uint8_t pointer;
    uint8_t write_registers[16];
    int received;                     // a character waiting to be read, or -1
};

struct Escc {
    EsccChannel channels[2];          // 0 is A, 1 is B
    uint8_t interrupt_vector;
    uint8_t master_interrupt;
};

// What the SCSI bus is doing: bit 2 is the MSG line, bit 1 C/D and bit 0 I/O, as a target drives them
// while it asks for a byte; SCSI_BUS_FREE when no target is connected
enum ScsiPhase {
    SCSI_DATA_OUT = 0,
    SCSI_DATA_IN = 1,
    SCSI_COMMAND = 2,
    SCSI_STATUS = 3,
    SCSI_MESSAGE_OUT = 6,
    SCSI_MESSAGE_IN = 7,
    SCSI_BUS_FREE = 8,
    SCSI_NO_REQUEST = 9,              // a target is connected and asks for no byte at the moment
};

// The SCSI bus behind MESH, as its back end gives it (mesh.cpp, docs/ppc/06-se.md section 5). Every
// function has finished what it does when it returns; a back end on a real bus takes real time.
struct ScsiBus {
    void* opaque;
    // Arbitration and selection of `target` by `initiator`, with or without the attention line. False
    // when no target answered within the selection timeout (the bus is free again).
    bool (*select)(void* opaque, uint8_t initiator, uint8_t target, bool attention);
    // The phase the connected target asks for now, or SCSI_BUS_FREE once it has let the bus go
    ScsiPhase (*phase)(void* opaque);
    // Up to `count` bytes in the phase given; fewer when the target changed phase first
    uint32_t (*read)(void* opaque, ScsiPhase phase, uint8_t* data, uint32_t count);
    uint32_t (*write)(void* opaque, ScsiPhase phase, const uint8_t* data, uint32_t count);
    void (*attention)(void* opaque, bool asserted);
    // The reset line pulsed: every target lets go
    void (*reset)(void* opaque);
};

constexpr int MESH_FIFO_SIZE = 16;

// MESH, the SCSI cell
struct Mesh {
    uint16_t count;
    uint8_t sequence;
    uint8_t bus_status[2];
    uint8_t exception;
    uint8_t error;
    uint8_t interrupt_mask;
    uint8_t interrupt;
    uint8_t source_id;
    uint8_t destination_id;
    uint8_t sync_parameters;
    uint8_t selection_timeout;
    // The bus (mesh.cpp); what follows is kept by a reset of the chip only where it says so
    ScsiBus bus;                      // kept; `phase` is null while no back end is attached (an empty bus)
    bool connected;                   // a target answered a selection and has not let go
    bool transferring;                // a phase command is under way
    bool dma;                         // and moves its bytes through the DBDMA channel
    uint8_t phase;                    // the phase of that command
    bool between;                     // an incoming phase command has ended: acknowledge is held until the next command
    uint8_t timer_purpose;
    uint8_t fifo[MESH_FIFO_SIZE];
    uint8_t fifo_count;
    uint8_t message[MESH_FIFO_SIZE];  // a message going out, held until it is whole
    uint8_t message_count;
    uint8_t answer[4];                // bytes the cell itself gives the driver as a message in
    uint8_t answer_count;
    uint8_t answer_position;
    uint32_t log_left;                // kept: so many register accesses still go to the host's log
    uint8_t logged[16];               // the value each register was last logged as read
    uint32_t reads[16];               // how often each register was read since the chip's reset
};

// ---- The disks: the DBDMA channels (dbdma.cpp) and the IDE channels with their drives (ata.cpp) ----

constexpr int DBDMA_REGISTERS = 16;
constexpr int DBDMA_MESH = 0x0;       // the channel that serves the SCSI cell
constexpr int DBDMA_IDE0 = 0xB;       // the channels that serve the IDE cells
constexpr int DBDMA_IDE1 = 0xC;

struct DbdmaChannel {
    uint32_t status;                  // RUN, PAUSE, FLUSH, WAKE, DEAD, the branch flag and the device's bits
    uint32_t command_pointer;
    uint32_t interrupt_select;
    uint32_t branch_select;
    uint32_t wait_select;
    uint32_t other[DBDMA_REGISTERS];  // the registers that are only stored
    uint32_t done;                    // bytes of the command in hand that have been moved
    bool stopped;                     // by a STOP command, until WAKE or a new RUN
    bool interrupt_held;              // an IDE channel's interrupt, waiting for the drive's own (dbdma.cpp)
};

struct Dbdma {
    DbdmaChannel channels[DBDMA_CHANNELS];
};

constexpr int ATA_CHANNELS = 2;
constexpr int ATA_DRIVES = 2;
constexpr uint32_t ATA_SECTOR_SIZE = 512;
constexpr uint32_t CD_SECTOR_SIZE = 2048;
constexpr uint32_t CD_RAW_SECTOR_SIZE = 2352;   // with the sync pattern, the header and the check bytes
constexpr uint32_t ATA_BUFFER_SIZE = CD_RAW_SECTOR_SIZE;
constexpr uint32_t ATAPI_PACKET_SIZE = 12;

enum AtaPhase {
    ATA_IDLE,
    ATA_PIO_IN,                       // the host reads the data register
    ATA_PIO_OUT,
    ATA_DMA_IN,                       // the DBDMA channel moves the data
    ATA_DMA_OUT,
    ATA_PACKET_COMMAND,               // an ATAPI drive waits for the twelve bytes of its command packet
    ATA_PACKET_IN,                    // and moves the command's data through the data register
    ATA_PACKET_OUT,
    ATA_PACKET_DMA_IN,                // or through the DBDMA channel
    ATA_PACKET_DMA_OUT,
};

struct AtaDrive {
    bool present;
    uint32_t blocks;
    uint8_t heads;                    // the translation for cylinder, head and sector addresses
    uint8_t sectors;
    uint8_t multiple;                 // blocks to an interrupt for READ and WRITE MULTIPLE; 0: not set
    uint8_t transfer_mode;            // as SET FEATURES gave it
    uint8_t status;
    uint8_t error;
    // An ATAPI CD-ROM drive (atapi.cpp); `blocks` is then the disc's size in 2048-byte sectors, 0: no disc
    bool packet;
    bool unit_attention;              // the disc was changed and the host has not been told yet
    bool media_event;                 // the same, for GET EVENT STATUS NOTIFICATION
    bool locked;                      // PREVENT ALLOW MEDIUM REMOVAL
    uint8_t sense_key;                // what REQUEST SENSE will say
    uint8_t sense_code;
    uint8_t sense_qualifier;
    uint32_t head;                    // the sector last read, for the commands that ask where the head is
};

struct AtaChannel {
    AtaDrive drives[ATA_DRIVES];
    // The registers both drives take
    uint8_t features;
    uint8_t sector_count;
    uint8_t lba_low;
    uint8_t lba_mid;
    uint8_t lba_high;
    uint8_t device;
    uint8_t control;
    bool interrupt;                   // INTRQ, before the device control register's enable
    uint32_t timing;                  // Heathrow's timing register: stored
    // The command in hand
    AtaPhase phase;
    bool identify;                    // the buffer holds IDENTIFY DEVICE's answer, not a block
    uint32_t block;                   // the block in the buffer, or the next to go there
    uint32_t left;                    // blocks still to move, this one included
    uint32_t group;                   // blocks to an interrupt
    uint32_t group_left;
    uint32_t position;                // bytes of the buffer that have been moved
    bool signature;                   // the address registers still show what a reset put there
    // The packet command in hand
    uint8_t packet[ATAPI_PACKET_SIZE];
    uint16_t byte_limit;              // the most the host takes for one interrupt (PIO)
    uint32_t filled;                  // bytes of the buffer that hold data
    uint32_t chunk_left;              // bytes still to move before the next interrupt
    uint32_t data_left;               // bytes of the command's data that are not in the buffer yet
    uint32_t sector_left;             // sectors still to be fetched for a read
    uint8_t sector_parts;             // which parts of a sector READ CD asked for
    uint8_t buffer[ATA_BUFFER_SIZE];
};

struct Ata {
    AtaChannel channels[ATA_CHANNELS];
    uint32_t seen_packets[8];         // unmodelled packet commands already reported, a bit a code
    bool log_commands;                // gossamerLogDiskCommands
};

constexpr uint32_t NVRAM_SIZE = 0x2000;

struct Nvram {
    uint8_t data[NVRAM_SIZE];
    bool dirty;
};

// ---- The display: an ATI 3D Rage II+ on the PCI bus (ati_rage.cpp) ----

constexpr int RAGE_REGISTER_COUNT = 512;        // two blocks of 1 KB, 32 bits a register
constexpr uint32_t IO_UNASSIGNED = 0xFFFFFFFF;

struct AtiRage {
    uint8_t* vram;                    // the host's buffer; null when no display is attached
    uint32_t vram_size;
    uint8_t monitor_sense;            // what the monitor's three sense lines say, and the extended code
    uint8_t monitor_extended_sense;
    int region_little;                // the core's memory regions for the two copies of the video RAM
    int region_big;
    uint8_t pci_config[256];
    uint32_t aperture_base;           // where the 16 MB aperture is; 0 while unassigned or disabled
    uint32_t register_base;           // the 4 KB register aperture, likewise
    uint32_t io_base;                 // in PCI I/O space; IO_UNASSIGNED
    uint32_t regs[RAGE_REGISTER_COUNT];
    uint8_t pll[64];                  // the clock synthesiser's registers, behind CLOCK_CNTL
    uint8_t palette[256][3];          // red, green, blue; 8 bits each
    uint8_t dac_write_index;
    uint8_t dac_read_index;
    uint8_t dac_mask;
    uint8_t dac_component;
    uint8_t dac_latch[3];
    bool changed;                     // a register, the palette or the engine changed the picture
    bool irq;
    bool in_blank;
    bool engine_reported;
    bool engine_trace;                // every engine register write and operation to the log (the host's choice)
    // The engine's operation that takes its source from HOST_DATA, while it waits for data: the rectangle
    // and the next pixel in it, and the bits written but not yet drawn (docs/ppc/04-display.md section 8)
    bool host_active;
    uint32_t host_width;
    uint32_t host_height;
    uint32_t host_column;
    uint32_t host_row;
    int32_t host_x;                   // the rectangle's first pixel and the directions it is drawn in
    int32_t host_y;
    int32_t host_step_x;
    int32_t host_step_y;
    uint64_t host_bits;               // the leftmost pending bit is bit `host_bit_count - 1`
    uint32_t host_bit_count;
    uint32_t frame_microseconds;
    uint32_t blank_microseconds;
    uint64_t phase_started;           // the instruction count at which the display or the blanking began
    uint64_t frame_count;
    uint32_t seen_reads[RAGE_REGISTER_COUNT / 32];      // unmodelled registers already reported
    uint32_t seen_writes[RAGE_REGISTER_COUNT / 32];
};

// What the guest has set the display to. `offset` is where the picture starts in the video RAM and
// `row_bytes` the distance between rows. Pixels are as the Macintosh writes them: the leftmost pixel in
// the most significant bits of a byte for 1, 2, 4 and 8 bits (palette indices); 16 bits big-endian, 5-5-5
// (or 5-6-5 when green_bits is 6); 32 bits as bytes x, red, green, blue.
struct DisplayMode {
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t green_bits;
    uint32_t row_bytes;
    uint32_t offset;
    uint32_t frame_microseconds;      // machine time between two display_frame calls
    bool blanked;
    bool cursor_visible;              // the guest shows the hardware cursor (gossamerDisplayRow draws it)
    bool card_cursor;                 // a display card's pointer is shown, where below says (gossamerCardRow draws it)
    int32_t cursor_x;                 // its top left corner, which may be off the picture
    int32_t cursor_y;
    uint32_t cursor_width;
    uint32_t cursor_height;
};

// The display card of our own (display_card.cpp, docs/ppc/09-display-card.md): a PCI card whose frame buffer is
// host memory, whose modes are whatever the host lists, and whose driver comes in its expansion ROM
constexpr int CARD_MAX_MODES = 16;
constexpr uint32_t CARD_CURSOR_SIZE = 32;           // the pointer's image: up to 32 x 32, a byte a pixel
constexpr uint8_t CARD_CURSOR_INVERT = 254;         // a pixel of the image that inverts the picture under it
constexpr uint8_t CARD_CURSOR_CLEAR = 255;          // one that leaves the picture as it is
constexpr int CARD_COUNT = 2;                      // slot 14 (the first) and slot 13
constexpr uint32_t CARD_DEPTH_1 = 1u << 0;          // a mode's depths, as a mask
constexpr uint32_t CARD_DEPTH_8 = 1u << 3;
constexpr uint32_t CARD_DEPTH_16 = 1u << 4;
constexpr uint32_t CARD_DEPTH_32 = 1u << 5;

struct CardMode {
    uint16_t width;
    uint16_t height;
    uint32_t depths;
};

struct DisplayCard {
    uint8_t pci_config[256];
    uint8_t* vram;                    // null: no card
    uint32_t vram_size;
    int region;                       // the CPU's memory region for the frame buffer
    uint32_t frame_base;              // where BAR 0 put it, 0 while not placed
    uint32_t register_base;           // BAR 1
    uint32_t rom_base;                // the expansion ROM's address register, when enabled
    const uint8_t* rom;
    uint32_t rom_size;
    CardMode modes[CARD_MAX_MODES];
    uint32_t mode_count;
    uint32_t selected;                // the mode the next reads of MODE_WIDTH ... describe
    uint32_t width;                   // the mode set
    uint32_t height;
    uint32_t depth;
    uint32_t row_bytes;
    uint32_t offset;
    bool on;
    bool blanked;
    uint32_t palette_index;
    uint8_t palette[256 * 3];
    bool vbl_enabled;
    bool vbl_pending;
    uint32_t vbl_ticks;                     // vertical blanks acknowledged by the driver
    int irq;                                // its line at Heathrow (the slot's)
    bool changed;                     // a register changed the picture (the mode, the colours, blanking)
    // The pointer (docs/ppc/09-display-card.md section 4): drawn over the picture by gossamerCardRow, so that
    // moving it changes no row of the frame buffer
    int32_t cursor_x;
    int32_t cursor_y;
    bool cursor_visible;
    uint32_t cursor_width;
    uint32_t cursor_height;
    uint32_t cursor_color_index;
    uint32_t cursor_colors[256];      // 00RRGGBB for the image's values below CARD_CURSOR_INVERT
    uint8_t cursor_image[CARD_CURSOR_SIZE * CARD_CURSOR_SIZE];
    uint32_t cursor_moves;            // counts every change to the pointer, for hosts that watch it
};

struct Gossamer {
    Cpu cpu;
    GossamerHost host;
    uint32_t ram_size;
    uint16_t board_register;

    // The one conversion between the core's clock and time: how many instructions make a microsecond
    uint32_t instructions_per_microsecond;
    uint64_t timers[TIMER_COUNT];
    PowerRequest power_request;

    Grackle grackle;
    Heathrow heathrow;
    Via via;
    Cuda cuda;
    AdbBus adb;
    I2cBus i2c;
    Escc escc;
    Mesh mesh;
    Nvram nvram;
    Dbdma dbdma;
    Ata ata;
    AtiRage rage;
    DisplayCard cards[CARD_COUNT];
};

// Set-up. `ram` is `ram_size` bytes (a sum of at most three DIMMs of 8 to 256 MB each, powers of two) and
// `rom` is the 4 MB ROM image. False when the RAM size cannot be made of DIMMs.
bool gossamerInit(Gossamer* machine, const GossamerHost* host, uint8_t* ram, uint32_t ram_size, uint8_t* rom);
void gossamerReset(Gossamer* machine);
// Runs until `instructions` more have been executed or the core has stopped, then saves changed storage
void gossamerRun(Gossamer* machine, uint64_t instructions);
void gossamerSetSpeed(Gossamer* machine, uint32_t instructions_per_microsecond);
void gossamerSaveStorage(Gossamer* machine);

// ADB devices and their events; call these between runs, on the thread that runs the machine
bool gossamerAddKeyboard(Gossamer* machine);
bool gossamerAddMouse(Gossamer* machine);
void gossamerKeyEvent(Gossamer* machine, uint8_t adb_key_code, bool down);
void gossamerMouseEvent(Gossamer* machine, int delta_x, int delta_y, bool button_down);

// The SCSI bus behind MESH (docs/ppc/06-se.md section 5). Without this call the bus is empty: every
// selection times out. `bus` is copied; call after gossamerInit().
void gossamerAttachScsi(Gossamer* machine, const ScsiBus* bus);

// The disc in a CD-ROM drive (a disk for which GossamerHost::disk_kind says DISK_CDROM) was taken out or
// put in: disk_blocks is asked again and the guest is told at its next command. Call between runs.
void gossamerDiskChanged(Gossamer* machine, int disk);

// Every command the guest gives a drive goes to the host's log (for finding out what a driver wants)
void gossamerLogDiskCommands(Gossamer* machine, bool enabled);

// The display. `vram` is 1, 2, 4 or 8 MB that the host keeps for as long as the machine; call this once,
// after gossamerInit(). Without it the machine has no PCI video device (and Open Firmware's console is
// the serial port).
bool gossamerAttachDisplay(Gossamer* machine, uint8_t* vram, uint32_t vram_size);
// Which monitor is connected, as Apple's sense code and extended sense code (the default is 6 and 0B, a
// multiple scan 17 inch display; 2 and 21 is the 12 inch RGB display, 512x384). The guest reads it when
// its drivers start.
void gossamerSetMonitor(Gossamer* machine, uint8_t sense, uint8_t extended_sense);
// False while the guest has not set a mode that can be shown
bool gossamerDisplayMode(const Gossamer* machine, DisplayMode* mode);
// 256 entries of red, green, blue
const uint8_t* gossamerDisplayPalette(const Gossamer* machine);
// True when the picture may have changed since the last call; call between runs
bool gossamerDisplayChanged(Gossamer* machine);
// The same, with the pages of the shown card's frame buffer written since the last call marked in `pages`
// (gossamerCardDirty); *whole when only a new picture will do (and always for the ATI's)
bool gossamerDisplayDirty(Gossamer* machine, uint32_t* pages, uint32_t page_count, bool* whole);
// One row as `mode->width` pixels of 00RRGGBB, palette applied and hardware cursor drawn in
void gossamerDisplayRow(const Gossamer* machine, const DisplayMode* mode, uint32_t y, uint32_t* pixels);

// The display cards of our own (two: `index` 0 is slot 14, 1 slot 13): `vram` the frame buffer (at most 16 MB),
// `rom` the expansion ROM (the FCode with the driver in it). Attach after gossamerInit(), then the modes each
// offers, before the guest starts. Each card's picture is its own: the host shows each where it belongs.
bool gossamerAttachCard(Gossamer* machine, int index, uint8_t* vram, uint32_t vram_size, const uint8_t* rom,
                        uint32_t rom_size);
void gossamerCardAddMode(Gossamer* machine, int index, uint32_t width, uint32_t height, uint32_t depths);
bool gossamerCardMode(const Gossamer* machine, int index, DisplayMode* mode);
bool gossamerCardChanged(Gossamer* machine, int index);
bool gossamerCardDirty(Gossamer* machine, int index, uint32_t* pages, uint32_t page_count, bool* whole);
void gossamerCardRow(const Gossamer* machine, int index, const DisplayMode* mode, uint32_t y, uint32_t* pixels);

// ---- Between the chip models; not for the host ----

// A log line: each '%' in `text` is replaced by the next value as eight hexadecimal digits
void machineLog(Gossamer* machine, const char* text, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0);
void unknownAccess(Gossamer* machine, uint32_t address, int size, uint32_t value, bool is_write);
void timerSet(Gossamer* machine, TimerId id, uint64_t delay_instructions);
void timerCancel(Gossamer* machine, TimerId id);
bool timerActive(const Gossamer* machine, TimerId id);
uint64_t microseconds(const Gossamer* machine, uint64_t count);

void grackleReset(Gossamer* machine);
uint32_t grackleRead(Gossamer* machine, uint32_t address, int size);
void grackleWrite(Gossamer* machine, uint32_t address, int size, uint32_t value);

void heathrowReset(Gossamer* machine);
uint32_t heathrowRead(Gossamer* machine, uint32_t offset, int size);
void heathrowWrite(Gossamer* machine, uint32_t offset, int size, uint32_t value);
uint8_t heathrowConfigRead(Gossamer* machine, uint32_t reg);
void heathrowConfigWrite(Gossamer* machine, uint32_t reg, uint8_t value);
void heathrowSetIrq(Gossamer* machine, int irq, bool level);

void viaReset(Gossamer* machine);
uint8_t viaRead(Gossamer* machine, uint32_t reg);
void viaWrite(Gossamer* machine, uint32_t reg, uint8_t value);
void viaTimerFired(Gossamer* machine, TimerId id);
void viaShiftDone(Gossamer* machine, uint32_t delay_microseconds);

void cudaReset(Gossamer* machine);
void cudaLinesChanged(Gossamer* machine, bool tip, bool byteack);
void cudaTimerFired(Gossamer* machine, TimerId id);

void adbReset(Gossamer* machine);
// Runs one ADB command; the reply is in adb.reply. False when no device answered a Talk.
bool adbCommand(Gossamer* machine, const uint8_t* data, int size);
// The Talk register 0 command of a device that asks for service, with its data in adb.reply; 0 for none
uint8_t adbPoll(Gossamer* machine);

// Splits the RAM into DIMMs for the three slots, largest first; false when it does not fit
bool i2cPlanDimms(uint32_t ram_size, uint32_t megabytes[3]);
void i2cReset(Gossamer* machine);
bool i2cStart(Gossamer* machine, uint8_t address);
bool i2cSend(Gossamer* machine, uint8_t address, uint8_t value);
bool i2cSetSubaddress(Gossamer* machine, uint8_t address, uint8_t subaddress);
uint8_t i2cReceive(Gossamer* machine, uint8_t address);

void esccReset(Gossamer* machine);
uint8_t esccRead(Gossamer* machine, uint32_t reg);
void esccWrite(Gossamer* machine, uint32_t reg, uint8_t value);

void meshReset(Gossamer* machine);
uint8_t meshRead(Gossamer* machine, uint32_t reg);
void meshWrite(Gossamer* machine, uint32_t reg, uint8_t value);
void meshTimerFired(Gossamer* machine);
// Moves up to `count` bytes between the connected SCSI target and memory for the DBDMA channel; the
// number moved, which is 0 when no data phase with DMA is under way
uint32_t meshDmaTransfer(Gossamer* machine, bool to_memory, uint32_t address, uint32_t count);

void rageReset(Gossamer* machine);
void rageTimerFired(Gossamer* machine);
// These return false when the address is not the display's (or there is no display)
bool rageConfigRead(Gossamer* machine, uint32_t reg_number, uint8_t* value);
void rageConfigWrite(Gossamer* machine, uint32_t reg_number, uint8_t value);
bool rageIoRead(Gossamer* machine, uint32_t io_address, int size, uint32_t* value);
bool rageIoWrite(Gossamer* machine, uint32_t io_address, int size, uint32_t value);
bool rageRead(Gossamer* machine, uint32_t address, int size, uint32_t* value);
bool cardConfigRead(Gossamer* machine, int index, uint32_t reg_number, uint8_t* value);
void cardConfigWrite(Gossamer* machine, int index, uint32_t reg_number, uint8_t value);
bool cardRead(Gossamer* machine, uint32_t address, int size, uint32_t* value);
bool cardWrite(Gossamer* machine, uint32_t address, int size, uint32_t value);
void cardTimerFired(Gossamer* machine);
void cardReset(Gossamer* machine);
bool rageWrite(Gossamer* machine, uint32_t address, int size, uint32_t value);

void nvramReset(Gossamer* machine);
uint8_t nvramRead(Gossamer* machine, uint32_t index);
void nvramWrite(Gossamer* machine, uint32_t index, uint8_t value);

void dbdmaReset(Gossamer* machine);
uint32_t dbdmaRead(Gossamer* machine, uint32_t offset, int size);
void dbdmaWrite(Gossamer* machine, uint32_t offset, int size, uint32_t value);
// The device behind a channel has become ready: the channel's program goes on if it was waiting
void dbdmaKick(Gossamer* machine, int number);
// The drive behind an IDE channel ends its command in machine time (its interrupt, or the host has read
// its status): the channel's interrupt held back until then is raised (docs/ppc/07-macos9.md section 7)
void dbdmaDeviceDone(Gossamer* machine, int number);

void ataReset(Gossamer* machine);
uint32_t ataRead(Gossamer* machine, int channel, uint32_t offset, int size);
void ataWrite(Gossamer* machine, int channel, uint32_t offset, int size, uint32_t value);
void ataTimerFired(Gossamer* machine, int channel);
// Moves up to `count` bytes between the drive and memory for the DBDMA channel; the number moved,
// which is 0 when the drive has no DMA command in hand
uint32_t ataDmaTransfer(Gossamer* machine, int channel, bool to_memory, uint32_t address, uint32_t count);
// For atapi.cpp: the channel's interrupt a moment from now, and the copies between a buffer and guest memory
void ataInterrupt(Gossamer* machine, int channel);
// For dbdma.cpp: the end of the channel's command has happened at once but is still on its way in machine time
bool ataInterruptPending(const Gossamer* machine, int channel);
void ataCopyToGuest(Gossamer* machine, uint32_t address, const uint8_t* data, uint32_t count);
void ataCopyFromGuest(Gossamer* machine, uint32_t address, uint8_t* data, uint32_t count);
// Puts the selected drive's signature into the registers, as after a reset
void ataSignature(AtaChannel* channel);

// The ATAPI CD-ROM drives (atapi.cpp), called by ata.cpp for a drive whose `packet` is set
void atapiCommand(Gossamer* machine, int channel, uint8_t code);
uint16_t atapiDataRead(Gossamer* machine, int channel);
void atapiDataWrite(Gossamer* machine, int channel, uint16_t value);
uint32_t atapiDmaTransfer(Gossamer* machine, int channel, bool to_memory, uint32_t address, uint32_t count);

// A little-endian 32-bit register seen through a bus access of `size` bytes whose first byte is byte
// `offset` of the register. The bus value carries the bytes in address order, most significant first.
static inline uint32_t LE_REGISTER_READ(uint32_t reg, uint32_t offset, int size)
{
    uint32_t value = 0;
    for (int i = 0; i < size; i++) {
        value = (value << 8) | ((reg >> (((offset + i) & 3) * 8)) & 0xFF);
    }
    return value;
}

static inline uint32_t LE_REGISTER_WRITE(uint32_t reg, uint32_t offset, int size, uint32_t value)
{
    for (int i = 0; i < size; i++) {
        const uint32_t shift = ((offset + i) & 3) * 8;
        const uint32_t byte = (value >> ((size - 1 - i) * 8)) & 0xFF;
        reg = (reg & ~(0xFFu << shift)) | (byte << shift);
    }
    return reg;
}

}  // namespace Emu68::PPC
