/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The 8 KB non-volatile RAM behind Heathrow, one byte every 16 bytes of address. Its contents are
// loaded from the host when the machine is set up and handed back after a run that changed them.

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>

namespace Emu68::PPC {

void nvramReset(Gossamer* machine)
{
    (void)machine;      // the contents outlive a reset
}

uint8_t nvramRead(Gossamer* machine, uint32_t index)
{
    return machine->nvram.data[index & (NVRAM_SIZE - 1)];
}

void nvramWrite(Gossamer* machine, uint32_t index, uint8_t value)
{
    Nvram* nvram = &machine->nvram;
    if (nvram->data[index & (NVRAM_SIZE - 1)] != value) {
        nvram->data[index & (NVRAM_SIZE - 1)] = value;
        nvram->dirty = true;
    }
}

}  // namespace Emu68::PPC
