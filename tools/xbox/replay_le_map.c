/* Replay a descriptor through the same ATT read, subscription and input handlers as the SE. */
#define main old_suite_main
#include "bt_report_test.c"
#undef main
#include <assert.h>

static struct pad_state result;
static unsigned received;
static void record_pad(int slot, const struct pad_state *state)
{
    assert(slot == 0 && state);
    result = *state;
    received++;
}

int main(int argc, char **argv)
{
    uint8_t map[1024], reply[247], input[16] = {0};
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file);
    size_t size = fread(map, 1, sizeof map, file);
    assert(size == 283 && fgetc(file) == EOF && !ferror(file));
    fclose(file);
    H.io = &io;
    io.pad = record_pad;
    struct bt_conn *c = &H.conn[0];
    c->used = c->le = 1;
    c->handle = 0x40;
    struct bt_le *l = &c->l;
    l->mtu = sizeof reply;
    l->g = G_MAP;
    l->map = 0x1b;
    l->nchr = 1;
    l->chr_uuid[0] = U_REPORT;
    l->chr_vh[0] = 0x1d;
    l->chr_cccd[0] = 0x1e;
    l->rep_id[0] = l->rep_type[0] = 1;
    for (size_t offset = 0; offset < size;) {
        size_t n = size - offset;
        if (n > sizeof reply - 1) n = sizeof reply - 1;
        reply[0] = offset ? 0x0d : 0x0b;
        memcpy(reply + 1, map + offset, n);
        gatt_rsp(&H, c, reply, n + 1);
        offset += n;
    }
    assert(H.rmap_n == size && !memcmp(map, H.rmap, size));
    printf("%zu bytes reassembled, %u mapped fields\n", size, l->pad_map.n);
    fflush(stdout);
    assert(l->g == G_CCCD && l->pad_map.n);
    reply[0] = 0x13;
    gatt_rsp(&H, c, reply, 1);
    assert(l->g == G_UP && received == 1);
    input[1] = 128; input[3] = 128; input[5] = 128; input[7] = 128;
    input[13] = 1;
    le_notify(&H, c, 0x1d, input, sizeof input);
    assert(received == 2 && (result.buttons & (1u << PAD_A)));
    for (unsigned i = 0; i < 4; i++) assert(result.axis[i] == 0);
    input[0] = 255; input[1] = 255; input[7] = 0; input[13] = 0;
    le_notify(&H, c, 0x1d, input, sizeof input);
    assert(received == 3 && !(result.buttons & (1u << PAD_A)));
    assert(result.axis[AX_LX] == 32767 && result.axis[AX_RY] == -32768);
    puts("PASS subscription, button press/release, neutral and moved sticks");
}
