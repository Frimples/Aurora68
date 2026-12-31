// SPDX-License-Identifier: MPL-2.0
// BCM2711 EMMC2: polled, 3.3V default-speed SD, no DMA. Included only by psmac_card.c.
// The private header also lets the host fixture execute the exact production driver.
// Register and firmware references, restrictions and bench gates: the STORAGE1 build report.
#ifdef D23_SIM
/* QEMU raspi4b SD card is wired to SDHCI0. */
#define EMMC2 (PSMAC_PERIPH_HI + 0x300000u)
#else
#define EMMC2 (PSMAC_PERIPH_HI + 0x340000u)
#endif
#define E_BLKSIZE 0x04u
#define E_ARG 0x08u
#define E_CMD 0x0cu
#define E_RESP 0x10u
#define E_DATA 0x20u
#define E_STATUS 0x24u
#define E_CONTROL0 0x28u
#define E_CONTROL1 0x2cu
#define E_INTERRUPT 0x30u
#define E_MASK 0x34u
#define E_ENABLE 0x38u
#define E_CONTROL2 0x3cu
#define E_ERRORS 0xffff8000u
#define E_R1_ERRORS 0xfff9a008u
// Private write-transaction handoff: only consume old command-complete, never pending errors.
#define E_CMD_KEEP_ERRORS 0x80000000u
static uint32_t emmc_base_hz, emmc_clock_hz;
#ifndef PSMAC_SD_BARRIER
#define PSMAC_SD_BARRIER() __asm__ volatile("dsb sy" ::: "memory")
#endif

static uint32_t emmc_r(uint32_t offset)
{
    // pump() may switch to the UART: order accesses across peripherals (BCM2711 section 1.3).
    PSMAC_SD_BARRIER();
    uint32_t value = rd32le(EMMC2 + offset);
    PSMAC_SD_BARRIER();
    return value;
}
static void emmc_w(uint32_t offset, uint32_t value)
{
    PSMAC_SD_BARRIER();
    wr32le(EMMC2 + offset, value);
    PSMAC_SD_BARRIER();
    // BCM2711 needs four SD clocks between writes at low rates (Linux iProc).
    if (emmc_clock_hz <= 400000u) {
        udelay(emmc_clock_hz ? (4000000u + emmc_clock_hz - 1) / emmc_clock_hz : 20u);
    }
}
static int emmc_wait(uint32_t offset, uint32_t mask, uint32_t value, uint32_t timeout_ms, uint32_t *failed)
{
    uint32_t start = ms(), observed;
    do {
        observed = emmc_r(offset);
        if ((observed & mask) == value) {
            return 0;
        }
        pump();
    } while ((uint32_t)(ms() - start) < timeout_ms);
    if (failed) *failed = observed;
    return -1;
}
static int emmc_reset(uint32_t bits, uint32_t *failed)
{
    emmc_w(E_CONTROL1, emmc_r(E_CONTROL1) | bits);
    return emmc_wait(E_CONTROL1, bits, 0, 100, failed);
}
static int emmc_fail(void)
{
    sd.last_hsts = emmc_r(E_INTERRUPT);
    sd.errors++;
    if (sd.state == 1) {
        sd.state = -1; // card-side transfer state is uncertain: a host reset alone cannot make it safe
    }
    // Clear both engines without assuming that the card has recovered.
    if (emmc_reset(0x06000000u, 0)) {
        sd.state = -1;
    }
    emmc_w(E_INTERRUPT, 0xffffffffu);
    return -1;
}
static int emmc_irq(uint32_t mask, uint32_t timeout_ms)
{
    uint32_t start = ms();
    do {
        uint32_t irq = emmc_r(E_INTERRUPT);
        if (irq & E_ERRORS) {
            return emmc_fail();
        }
        if (irq & mask) {
            emmc_w(E_INTERRUPT, mask);
            return 0;
        }
        pump();
    } while ((uint32_t)(ms() - start) < timeout_ms);
    return emmc_fail();
}
static int emmc_mailbox(uint32_t tag, uint32_t a, uint32_t b, uint32_t out[2])
{
#ifdef D23_SIM
    /* QEMU models SDHCI, but lacks the 4B expander and clock tags. */
    (void)b;
    out[0]=tag==0x00038041u?0:a;
    out[1]=tag==0x00030002u?100000000u:1;
    return 0;
#else
    extern int alice_mbox_sd_property(uint32_t tag, uint32_t a, uint32_t b, uint32_t out[2]);
    for (int i = 0; i < 20; i++) {
        int rc = alice_mbox_sd_property(tag, a, b, out);
        if (rc != -9) {
            return rc;
        }
        udelay(5000);
    }
    return -9;
#endif
}
static int emmc_clock(uint32_t hz, uint32_t *failed)
{
    if (!hz || !emmc_base_hz) {
        return -1;
    }
    uint32_t divisor = (uint32_t)(((uint64_t)emmc_base_hz + hz - 1) / hz);
    if (divisor > 1) {
        divisor = (divisor + 1) & ~1u;
    }
    if (divisor > 2046) {
        return -1;
    }
    uint32_t encoded = divisor <= 1 ? 0 : divisor / 2;
    uint32_t control = emmc_r(E_CONTROL1) & ~(0xffe0u | 4u);
    emmc_w(E_CONTROL1, control);
    control |= ((encoded & 255u) << 8) | ((encoded & 0x300u) >> 2) | 1u | (14u << 16);
    emmc_w(E_CONTROL1, control);
    if (emmc_wait(E_CONTROL1, 2, 2, 100, failed)) {
        return -1;
    }
    emmc_w(E_CONTROL1, control | 4u);
    udelay(2000);
    emmc_clock_hz = emmc_base_hz / (divisor ? divisor : 1);
    return 0;
}
static int emmc_cmd(uint32_t idx, uint32_t arg, uint32_t flags, uint32_t *rsp)
{
    uint32_t inhibit = 1u;
    if (flags & (CMD_BUSY | CMD_READ | CMD_WRITE)) {
        inhibit |= 2u;
    }
    if (emmc_wait(E_STATUS, inhibit, 0, 100, 0)) {
        return emmc_fail();
    }
    emmc_w(E_INTERRUPT, (flags & E_CMD_KEEP_ERRORS) ? 1u : 0xffffffffu);
    uint32_t command = idx << 24;
    if (!(flags & CMD_NORSP)) {
        command |= (flags & CMD_LONG) ? (1u << 16) :
                   (flags & CMD_BUSY) ? (3u << 16) : (2u << 16);
        // R3/OCR has neither CRC nor command index; R2 has CRC but no index.
        if (idx != 41) {
            command |= 1u << 19;
            if (!(flags & CMD_LONG)) {
                command |= 1u << 20;
            }
        }
    }
    if (flags & (CMD_READ | CMD_WRITE)) {
        emmc_w(E_BLKSIZE, (1u << 16) | 512u);
        command |= (1u << 21) | 2u; // data-present, block-count enabled, no DMA
        if (flags & CMD_READ) {
            command |= 1u << 4;
        }
    }
    emmc_w(E_ARG, arg);
    emmc_w(E_CMD, command);
    if (emmc_irq(1u, 100)) {
        return -1;
    }
    if (rsp) {
        rsp[0] = emmc_r(E_RESP);
        if (flags & CMD_LONG) {
            for (unsigned i = 1; i < 4; i++) {
                rsp[i] = emmc_r(E_RESP + i * 4);
            }
        }
    }
    if (flags & CMD_BUSY) {
        return emmc_irq(2u, 1000);
    }
    return 0;
}
static int emmc_start_failed(const char *stage, int code, uint32_t status)
{
    if (!card_first_failure.stage) card_first_failure = (struct PsmacSdFailure){ stage, code, status };
    return code;
}
static int emmc_init(void)
{
    uint32_t out[2] = { 0, 0 };
    emmc_clock_hz = 0;
    sd.rca = 0;
    sd.ccs = 0;
    // Pi4 Model B uses dedicated SD pins, not legacy GPIO48-53 (which belong to other functions).
    int rc = emmc_mailbox(0x00028001u, 0, 3, out);
    if (rc || out[0] != 0 || !(out[1] & 1u) || (out[1] & 2u)) {
        return emmc_start_failed("power", -10, rc ? (uint32_t)rc : out[0] ? out[0] : out[1]);
    }
    rc = emmc_mailbox(0x00038041u, 132, 0, out); // expander GPIO4: disable 1.8V
    if (rc || out[0]) {
        return emmc_start_failed("voltage", -11, rc ? (uint32_t)rc : out[0]);
    }
    udelay(5000);
    rc = emmc_mailbox(0x00030002u, 12, 0, out);
    if (rc || out[0] != 12 || !out[1]) {
        return emmc_start_failed("base_clock", -12, rc ? (uint32_t)rc : out[0] != 12 ? out[0] : out[1]);
    }
    emmc_base_hz = out[1];
    emmc_w(E_ENABLE, 0); // poll status, never deliver controller interrupts to a core
    uint32_t failed = 0;
    if (emmc_reset(0x01000000u, &failed)) {
        return emmc_start_failed("reset", -13, failed);
    }
    emmc_w(E_CONTROL0, 0x0f00u); // 3.3V power, one-bit, no high-speed bit
    emmc_w(E_CONTROL2, 0);
    emmc_w(E_MASK, 0xffffffffu);
    emmc_w(E_ENABLE, 0);
    emmc_w(E_INTERRUPT, 0xffffffffu);
    udelay(2000);
    if (emmc_clock(400000, &failed)) {
        return emmc_start_failed("id_clock", -14, failed);
    }
    uint32_t rsp[4];
    if (emmc_cmd(0, 0, CMD_NORSP, 0)) {
        return emmc_start_failed("cmd0", -15, sd.last_hsts);
    }
    int v2 = emmc_cmd(8, 0x1aa, 0, rsp) == 0;
    if (!v2 && (sd.state < 0 || (sd.last_hsts & E_ERRORS) != 0x00018000u)) {
        return emmc_start_failed("cmd8", -16, sd.last_hsts); // only a command timeout means pre-CMD8
    }
    if (v2 && (rsp[0] & 0xfffu) != 0x1aa) {
        return emmc_start_failed("cmd8_echo", -16, rsp[0]);
    }
    sd.last_hsts = 0; // a tolerated CMD8 timeout is not a subsequent failure
    uint32_t start = ms();
    for (;;) {
        if (emmc_cmd(55, sd.rca << 16, 0, rsp)) {
            return emmc_start_failed("cmd55", -17, sd.last_hsts);
        }
        if ((rsp[0] & E_R1_ERRORS) || !(rsp[0] & 32u)) {
            return emmc_start_failed("cmd55_r1", -17, rsp[0]);
        }
        if (emmc_cmd(41, v2 ? 0x40ff8000u : 0x00ff8000u, 0, rsp)) {
            return emmc_start_failed("acmd41", -17, sd.last_hsts);
        }
        if (rsp[0] & 0x80000000u) {
            break;
        }
        if ((uint32_t)(ms() - start) >= 1500u) {
            return emmc_start_failed("ocr_ready", -18, rsp[0]);
        }
        udelay(10000);
    }
    if (!(rsp[0] & 0x00ff8000u)) {
        return emmc_start_failed("ocr_voltage", -19, rsp[0]);
    }
    sd.ccs = v2 && (rsp[0] & 0x40000000u);
    if (emmc_cmd(2, 0, CMD_LONG, rsp)) {
        return emmc_start_failed("cmd2", -20, sd.last_hsts);
    }
    if (emmc_cmd(3, 0, 0, rsp)) {
        return emmc_start_failed("cmd3", -20, sd.last_hsts);
    }
    if ((rsp[0] & 0xe000u) || !(sd.rca = rsp[0] >> 16)) {
        return emmc_start_failed("rca", -20, rsp[0]);
    }
    if (!sd.ccs || emmc_cmd(9,sd.rca<<16,CMD_LONG,rsp) || ((rsp[3]>>22)&3)!=1)
        return emmc_start_failed("csd", -24, sd.last_hsts);
    work36_capacity=((uint64_t)((rsp[1]>>8)&0x3fffffu)+1u)<<10;
    if (emmc_cmd(7, sd.rca << 16, CMD_BUSY, rsp)) {
        return emmc_start_failed("cmd7", -21, sd.last_hsts);
    }
    if (rsp[0] & E_R1_ERRORS) {
        return emmc_start_failed("cmd7_r1", -21, rsp[0]);
    }
    // Leave the bus at one bit: no SCR/ACMD6 negotiation, no UHS/1.8V/high-speed mode.
    if (!sd.ccs) {
        if (emmc_cmd(16, 512, 0, rsp)) return emmc_start_failed("cmd16", -22, sd.last_hsts);
        if (rsp[0] & E_R1_ERRORS) return emmc_start_failed("cmd16_r1", -22, rsp[0]);
    }
    rc = emmc_clock(25000000, &failed);
    if (rc) return emmc_start_failed("default_clock", -23, failed);
    kprintf("[CARD] EMMC2 PIO, 3.3V, 1-bit, base %u Hz, SD %u Hz\n", emmc_base_hz, emmc_clock_hz);
    return 0;
}

static int emmc_read(uint32_t lba, uint8_t *buf)
{
    if (sd.state != 1 || (!sd.ccs && lba > 0x7fffffu)) {
        return -1;
    }
    uint32_t rsp = 0;
    if (emmc_cmd(17, sd.ccs ? lba : lba * 512u, CMD_READ, &rsp)) {
        return -1;
    }
    if (rsp & E_R1_ERRORS) {
        return emmc_fail();
    }
    if (emmc_irq(32u, 100)) {
        return -1;
    }
    for (unsigned i = 0; i < 512; i += 4) {
        uint32_t data = emmc_r(E_DATA);
        // Numeric LE MMIO, explicit bytes: valid on big-endian AArch64 and unaligned buffers.
        buf[i] = (uint8_t)data;
        buf[i + 1] = (uint8_t)(data >> 8);
        buf[i + 2] = (uint8_t)(data >> 16);
        buf[i + 3] = (uint8_t)(data >> 24);
    }
    if (emmc_irq(2u, 100)) {
        return -1;
    }
    sd.reads++;
    return 0;
}

// The verified image path and the serialized boot log are separate capabilities.
#define EMMC_WRITE_FOUNDATION 1
static int emmc_write_pending, emmc_write_data_done;
static uint32_t emmc_write_started;

static int __attribute__((used)) emmc_write_start(uint64_t lba, const uint8_t *buf,
                                                  uint32_t bytes, uint64_t media_sectors)
{
    int volume=allow36(lba) && emmc_selected && psmac_card_pi4_opted_in() && !sd.ro;
    if ((!volume && !allow_log85(lba) && !allow_ppc88(lba)) || !psmac_pi4b_sd_identity(psmac_board_cached_revision()) ||
        sd.state != 1 || emmc_write_pending ||
        !sd.rca || sd.rca > 0xffffu || (sd.ccs != 0 && sd.ccs != 1) ||
        !buf || bytes != 512 || !media_sectors || lba >= media_sectors ||
        media_sectors > 0x100000000ull || lba > UINT32_MAX || (!sd.ccs && lba > 0x7fffffu)) {
        return -1;
    }
    uint32_t rsp = 0;
    if (emmc_cmd(24, sd.ccs ? (uint32_t)lba : (uint32_t)lba * 512u, CMD_WRITE, &rsp)) {
        return -1;
    }
    if (rsp & E_R1_ERRORS) {
        return emmc_fail();
    }
    if (emmc_irq(16u, 100)) {
        return -1;
    }
    for (unsigned i = 0; i < 512; i += 4) {
        uint32_t data = (uint32_t)buf[i] | ((uint32_t)buf[i + 1] << 8) |
                        ((uint32_t)buf[i + 2] << 16) | ((uint32_t)buf[i + 3] << 24);
        emmc_w(E_DATA, data);
    }
    emmc_write_started = ms();
    emmc_write_data_done = 0;
    emmc_write_pending = 1;
    return 0;
}

// 1: controller/card acknowledgement, 0: pending, -1: failure/no request. Not durability proof.
static int __attribute__((used)) emmc_write_poll(void)
{
    if (!emmc_write_pending || sd.state != 1) {
        return -1;
    }
    uint32_t irq = emmc_r(E_INTERRUPT);
    uint32_t errors = irq & E_ERRORS;
    // HCSS 2.00 section 2.2.17: TC overrides simultaneous DATA_TIMEOUT, not CRC/other errors.
    if (!emmc_write_data_done && (irq & 2u) && (errors & ~0x8000u) == 0x100000u) {
        errors = 0;
    }
    // One second is host policy (>500ms recommended by SDA Physical 9.10 section 4.6.2.2).
    if (errors || (uint32_t)(ms() - emmc_write_started) >= 1000u) {
        return emmc_fail();
    }
    if (!emmc_write_data_done) {
        if (!(irq & 2u)) {
            return 0;
        }
        emmc_w(E_INTERRUPT, 2u | (irq & 0x108000u));
        emmc_write_data_done = 1;
    }
    if (emmc_r(E_STATUS) & 2u) {
        return 0;
    }
    uint32_t rsp = 0;
    // Preserve error latches across TC acknowledgement, inhibit polling and CMD13 launch.
    // A second snapshot followed by a blanket clear would still lose an intervening error.
    if (emmc_cmd(13, sd.rca << 16, E_CMD_KEEP_ERRORS, &rsp)) {
        return -1;
    }
    // Include errors latched after the command IRQ snapshot and during response handling.
    // Do not clear any error on this path: the final snapshot is our acknowledgement boundary.
    if ((emmc_r(E_INTERRUPT) & E_ERRORS) || (rsp & E_R1_ERRORS) ||
        (uint32_t)(ms() - emmc_write_started) >= 1000u) {
        return emmc_fail();
    }
    if (((rsp >> 9) & 15u) != 4 || !(rsp & 256u)) {
        return 0;
    }
    emmc_write_pending = 0;
    sd.writes++;
    return 1;
}
