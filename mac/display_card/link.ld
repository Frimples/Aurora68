/* SPDX-License-Identifier: MPL-2.0
 * link.ld: the display driver's layout for elf2pef.py. The code from 0; the data section at 100000h with the
 * small data first, so that _SDA_BASE_ is its start plus 8000h (glue.S relies on it). Everything else that
 * holds data goes into the same section: PEF's driver has one code section and one data section.
 */
ENTRY(DoDriverIOEntry)
SECTIONS
{
    . = 0;
    .text : { *(.text*) }
    . = 0x100000;
    __data_start = .;
    .sdata : {
        *(.sdata*) *(.sbss*) *(.scommon) *(.data*) *(.rodata*) *(.bss*) *(COMMON)
    }
    _SDA_BASE_ = __data_start + 0x8000;
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.gnu.attributes) }
}
