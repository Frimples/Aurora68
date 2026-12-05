cmake_minimum_required(VERSION 3.14.0)
project(Emu68 VERSION 1.1.0)
set(PROJECT_VERSION 1.1.0-beta.2)

option(ENABLE_DISASM "Enable disassembler" OFF)

include(ExternalProject)

set(PPC_ROM_HEADER ${CMAKE_BINARY_DIR}/include/ppc_rom.h)

ExternalProject_Add(
    ppc_rom
    SOURCE_DIR ${CMAKE_SOURCE_DIR}/src/ppc
    CMAKE_ARGS 
        -DCMAKE_TOOLCHAIN_FILE=${CMAKE_CURRENT_SOURCE_DIR}/toolchains/ppc-linux-gnu.cmake 
        -DCMAKE_INSTALL_PREFIX=${CMAKE_BINARY_DIR}/include
    BUILD_IN_SOURCE 0
    BUILD_ALWAYS TRUE
    INSTALL_COMMAND "" 
    BYPRODUCTS ${PPC_ROM_HEADER}
)

include(cmake/verstring.cmake)
include(cmake/firmware_download.cmake)
include(cmake/devicetree.cmake)
include(cmake/bin2h.cmake)

find_program(GZIP gzip REQUIRED)

get_verstring(VERSTRING)
get_git_sha(GIT_SHA)

set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Preserve flags used by Emu68 m68k and PPC context
set(CONTEXT_RESERVE_FLAGS 
    -ffixed-q19 -ffixed-v19 -ffixed-d19
    -ffixed-q20 -ffixed-v20 -ffixed-d20
    -ffixed-q21 -ffixed-v21 -ffixed-d21
    -ffixed-q22 -ffixed-v22 -ffixed-d22
    -ffixed-q23 -ffixed-v23 -ffixed-d23
    -ffixed-q24 -ffixed-v24 -ffixed-d24
    -ffixed-q25 -ffixed-v25 -ffixed-d25
    -ffixed-q26 -ffixed-v26 -ffixed-d26
)

set(M68K_FIXED_REGS 
        "-ffixed-x12 -ffixed-x18 -ffixed-x19 -ffixed-x20 -ffixed-x21 \
         -ffixed-x22 -ffixed-x23 -ffixed-x24 -ffixed-x25 -ffixed-x26 \
         -ffixed-x13 -ffixed-x14 -ffixed-x15 -ffixed-x16 -ffixed-x17 \
         -ffixed-x27 -ffixed-x28 -ffixed-x29")

set(M68K_SAVED_TEMPS
        "-fcall-saved-x4 -fcall-saved-x5 -fcall-saved-x6 -fcall-saved-x7 \
         -fcall-saved-x8 -fcall-saved-x9 -fcall-saved-x10 -fcall-saved-x11"
)

set(SUPPORTED_TARGETS "raspi64" "pbpro" "rockpro64" "virt")
set(TARGET "raspi64" CACHE STRING "One of target machines: ${SUPPORTED_TARGETS}")
set_property(CACHE TARGET PROPERTY STRINGS ${SUPPORTED_TARGETS})

set(SUPPORTED_VARIANTS "none" "pistorm" "pistorm-classic" "psmac")
set(VARIANT "none" CACHE STRING "Compilation variant: ${SUPPORTED_VARIANTS}")
set_property(CACHE VARIANT PROPERTY STRINGS ${SUPPORTED_VARIANTS})

set(ARCH_FILES "")
set(TARGET_FILES "")
set(BASE_FILES
    src/support.c
    src/tlsf.c
    src/devicetree.c
    src/cpp_support.cpp
    src/HunkLoader.c
    src/ElfLoader.c
    src/md5.c
    src/disasm.c
    src/findtoken.c
    src/cache.c
    src/globals.c
)

set(EMU68_FILES
    src/M68k_Translator.c
    src/M68k_SR.c
    src/M68k_MULDIV.c
    src/M68k_MOVE.c
    src/M68k_EA.c
    src/M68k_Interpreter.cpp
    src/M68k_INT_LINE0.cpp
    src/M68k_INT_LINE4.cpp
    src/M68k_INT_LINE5.cpp
    src/M68k_INT_LINE6.cpp
    src/M68k_INT_LINE7.cpp
    src/M68k_INT_LINE8.cpp
    src/M68k_INT_LINE9.cpp
    src/M68k_INT_LINEA.cpp
    src/M68k_INT_LINEB.cpp
    src/M68k_INT_LINEC.cpp
    src/M68k_INT_LINED.cpp
    src/M68k_INT_LINEE.cpp
    src/M68k_INT_LINEF.cpp
    src/M68k_INT_MOVE.cpp
    src/M68k_LINE0.c
    src/M68k_LINE4.c
    src/M68k_LINE5.c
    src/M68k_LINE6.c
    src/M68k_LINE8.c
    src/M68k_LINE9.c
    src/M68k_LINEB.c
    src/M68k_LINEC.c
    src/M68k_LINED.c
    src/M68k_LINEE.c
    src/M68k_LINEF.c
    src/M68k_Exception.c
    src/M68k_ExceptionEntry.c
    src/M68k_CC.c
    src/ExecutionLoop.c
    src/TranslatorContext.cpp
    src/PPC_Translator.cpp
    src/PPC_ExecutionLoop.cpp
    src/PPC_TranslatorContext.cpp
    src/PPC_LoadStore.cpp
    src/PPC_FPU.cpp
    src/PPC_SystemInstructions.cpp
    src/PPC_Arithmetic.cpp
    src/LRUCache.cpp
    src/ReturnStack.cpp
    
    src/math/__rem_pio2.c
    src/math/__rem_pio2_large.c
    src/math/__tan.c
    src/math/__sin.c
    src/math/__cos.c
    src/math/__expo2.c
    src/math/atan.c
    src/math/atanh.c
    src/math/acos.c
    src/math/asin.c
    src/math/tan.c
    src/math/tanh.c
    src/math/scalbn.c
    src/math/floor.c
    src/math/cosh.c
    src/math/exp.c
    src/math/exp10.c
    src/math/exp2.c
    src/math/expm1.c
    src/math/log.c
    src/math/log1p.c
    src/math/log10.c
    src/math/log2.c
    src/math/sinh.c
    src/math/pow.c
    src/math/modf.c
    src/math/sincos.c
    src/math/sin.c
    src/math/cos.c
    src/math/remquo.c
    src/math/96bit.c
)

set(OVERLAY_FILES
    src/overlays/emu68.dts
    src/overlays/diagnostic.dts
    src/overlays/unicam.dts
    src/overlays/emmc.dts
    src/overlays/sdhc.dts
    src/overlays/z2ram.dts
    src/overlays/pal.dts
    src/overlays/ntsc.dts
    src/overlays/noscsi.dts
    src/overlays/logo.dts
    src/overlays/videocore.dts
    src/overlays/pistorm.dts
    src/overlays/slowram.dts
    src/overlays/swap_df0.dts
    src/overlays/logger.dts
    src/overlays/cma.dts
)

build_devicetree(OVERLAY_FILES)

set_source_files_properties(src/math/96bit.c PROPERTIES COMPILE_FLAGS 
    "${M68K_SAVED_TEMPS} ${M68K_FIXED_REGS}" ${CONTEXT_RESERVE_FLAGS})
set_source_files_properties(src/math/__rem_pio2_large.c PROPERTIES COMPILE_FLAGS
    "-Wno-error=maybe-uninitialized ${M68K_SAVED_TEMPS} ${M68K_FIXED_REGS}" ${CONTEXT_RESERVE_FLAGS})
set_source_files_properties(src/math/__rem_pio2.c PROPERTIES COMPILE_FLAGS
    "-Wno-error=maybe-uninitialized ${M68K_SAVED_TEMPS} ${M68K_FIXED_REGS}" ${CONTEXT_RESERVE_FLAGS})

set_source_files_properties(
    src/M68k_Interpreter.cpp 
    src/M68k_INT_LINE0.cpp 
    src/M68k_INT_LINE4.cpp 
    src/M68k_INT_LINE5.cpp 
    src/M68k_INT_LINE6.cpp 
    src/M68k_INT_LINE7.cpp 
    src/M68k_INT_LINE8.cpp 
    src/M68k_INT_LINE9.cpp 
    src/M68k_INT_LINEA.cpp 
    src/M68k_INT_LINEB.cpp 
    src/M68k_INT_LINEC.cpp 
    src/M68k_INT_LINED.cpp 
    src/M68k_INT_LINEE.cpp 
    src/M68k_INT_LINEF.cpp 
    src/M68k_INT_MOVE.cpp 
    PROPERTIES COMPILE_FLAGS 
    "${M68K_FIXED_REGS}" ${CONTEXT_RESERVE_FLAGS})

# ExecutionLoop breaks the C ABI for aarch64. All m68k registers are fixed (x13-x29)
# The temporary arm code and PC are fixed too (x12, x18)
set_source_files_properties(src/ExecutionLoop.c PROPERTIES COMPILE_FLAGS 
    "${M68K_FIXED_REGS}" ${CONTEXT_RESERVE_FLAGS})


# TODO: PPC need a check which regs need really to be saved here...
set_source_files_properties(src/PPC_Translator.cpp PROPERTIES COMPILE_FLAGS 
    "-fcall-used-x4 -fcall-used-x5 -fcall-used-x6 -fcall-used-x7 -fcall-used-x8 \
     -fcall-used-x9 -fcall-used-x10 -fcall-used-x11 -ffixed-x12 -ffixed-x18  \
     -ffixed-x19 -ffixed-x20 -ffixed-x21 -ffixed-x22 -ffixed-x23 -ffixed-x24 -ffixed-x25 -ffixed-x26 \
     -ffixed-x27 -ffixed-x28 -ffixed-x29" ${CONTEXT_RESERVE_FLAGS})

set_source_files_properties(src/PPC_ExecutionLoop.cpp PROPERTIES COMPILE_FLAGS 
    "-ffixed-x12 -ffixed-x18  \
     -ffixed-x19 -ffixed-x20 -ffixed-x21 -ffixed-x22 -ffixed-x23 -ffixed-x24 -ffixed-x25 -ffixed-x26 \
     -ffixed-x27 -ffixed-x28 -ffixed-x29" ${CONTEXT_RESERVE_FLAGS})


set_source_files_properties(src/LRUCache.cpp PROPERTIES COMPILE_FLAGS 
    "-ffixed-x12 -ffixed-x18  \
     -ffixed-x19 -ffixed-x20 -ffixed-x21 -ffixed-x22 -ffixed-x23 -ffixed-x24 -ffixed-x25 -ffixed-x26 \
     -ffixed-x27 -ffixed-x28 -ffixed-x29" ${CONTEXT_RESERVE_FLAGS})

# Exception entry may be called from translated code directly so it breaks the C ABI for aarch64. 
# All m68k registers are fixed (x13-x29)
# The temporary arm code and PC are fixed too (x12, x18)
set_source_files_properties(src/M68k_ExceptionEntry.c PROPERTIES COMPILE_FLAGS 
    "${M68K_SAVED_TEMPS} ${M68K_FIXED_REGS}" ${CONTEXT_RESERVE_FLAGS})

# ExecutionLoop breaks the C ABI for aarch64. All m68k registers are fixed (x13-x29)
# The temporary arm code and PC are fixed too (x12, x18)
set_source_files_properties(src/aarch64/vectors.c PROPERTIES COMPILE_FLAGS 
     "-ffixed-x19 -ffixed-x20 -ffixed-x21 -ffixed-x22 -ffixed-x23 -ffixed-x24 -ffixed-x25 -ffixed-x26 \
      -ffixed-x27 -ffixed-x28 -ffixed-x29" ${CONTEXT_RESERVE_FLAGS})

if (${TARGET} IN_LIST SUPPORTED_TARGETS)
    message("-- Selected target machine: ${TARGET}")
    if(${TARGET} STREQUAL "raspi64")
        list(APPEND TARGET_FILES src/raspi/start_rpi64.c)
        list(APPEND TARGET_FILES src/raspi/support_rpi.c)
        list(APPEND TARGET_FILES src/raspi/topaz.c)
        download_raspi_firmware()
        if(${VARIANT} STREQUAL "pistorm" OR ${VARIANT} STREQUAL "pistorm-classic")
            if(${VARIANT} STREQUAL "pistorm")
                bin_to_header(${CMAKE_SOURCE_DIR}/firmware/pistorm/firmware_ps16.bin.gz)
                bin_to_header(${CMAKE_SOURCE_DIR}/firmware/pistorm/firmware_ps32.bin.gz)
                install(DIRECTORY ${CMAKE_SOURCE_DIR}/firmware/pistorm DESTINATION firmware/)
            else()
                install(DIRECTORY ${CMAKE_SOURCE_DIR}/firmware/pistorm-classic DESTINATION firmware/)
            endif()
            configure_file(scripts/config_pistorm.txt scripts/config.txt @ONLY)
            install(FILES ${CMAKE_BINARY_DIR}/Emu68.img.gz DESTINATION . RENAME Emu68-${VARIANT}.gz)
            install(FILES ${CMAKE_BINARY_DIR}/scripts/config.txt DESTINATION .)
            install(FILES ${CMAKE_SOURCE_DIR}/documentation/overlays.md DESTINATION overlays/)
        else()
            install(FILES ${CMAKE_BINARY_DIR}/Emu68.img.gz DESTINATION .)
            install(FILES ${CMAKE_SOURCE_DIR}/scripts/config.txt DESTINATION .)
        endif()
        add_compile_definitions(RASPI)
    elseif(${TARGET} STREQUAL "pbpro")
        list(APPEND TARGET_FILES
            src/pine64/start_pbpro.c
            src/pine64/support_pbpro.c
        )
        install(FILES ${CMAKE_SOURCE_DIR}/blobs/rk3399-pinebookpro.dtb DESTINATION .)
        install(FILES ${CMAKE_BINARY_DIR}/Emu68.img.gz DESTINATION .)
        install(FILES ${CMAKE_SOURCE_DIR}/scripts/extlinux.conf DESTINATION extlinux/)
    elseif(${TARGET} STREQUAL "virt")
        list(APPEND TARGET_FILES
            src/virt/start_virt.c
            src/virt/support_virt.c
        )
        install(FILES ${CMAKE_BINARY_DIR}/Emu68.img.gz DESTINATION .)
    endif()

    set(TARGET_ARCH "aarch64")
else()
    message(FATAL_ERROR "Wrong target machine specified: ${TARGET}")
endif()

if (${VARIANT} IN_LIST SUPPORTED_VARIANTS)
    message("-- Selected variant: ${VARIANT}")
    if(${VARIANT} STREQUAL "pistorm" OR ${VARIANT} STREQUAL "pistorm-classic" OR ${VARIANT} STREQUAL "psmac")
        if(${TARGET} STREQUAL "raspi64")
            add_compile_definitions(PISTORM_ANY_MODEL)
            if(${VARIANT} STREQUAL "psmac")
                # AuroraPPC: the full-system PowerPC core and its machine (docs/ppc/01-architecture.md)
                file(GLOB PPCSYS_FILES CONFIGURE_DEPENDS src/ppcsys/*.cpp)
                # Aurora68: Macintosh host layer; PISTORM selects the 2-core IPL path and the pointer-based bus API
                add_compile_definitions(PISTORM PSMAC)
                include_directories(src/psmac)
                list(APPEND BASE_FILES
                    src/psmac/psmac_bus.c
                    src/psmac/psmac_mmu.c
                    src/psmac/psmac_mmufault.c
                    src/psmac/psmac_mbox.c
                    src/psmac/psmac_display.c
                    src/psmac/psmac_splash.c
                    src/psmac/psmac_edid.c
                    src/psmac/psmac_hdmi.c
                    src/psmac/psmac_audio.c
                    src/psmac/psmac_mp3.c
                    src/psmac/psmac_codec.c
                    src/psmac/psmac_flac.c
                    src/psmac/psmac_ogg.c
                    src/psmac/psmac_alac.c
                    src/psmac/psmac_plmpeg.c
                    src/psmac/psmac_video.c
                    src/psmac/psmac_videocard.c
                    src/psmac/psmac_etalk.c
                    src/psmac/psmac_linux.c
                    src/psmac/psmac_vblk.c
                    src/psmac/psmac_wclip.c
                    src/psmac/psmac_vframes.c
                    src/psmac/psmac_vcodec.c
                    src/psmac/psmac_cinepak.c
                    src/psmac/psmac_rpza.c
                    src/psmac/psmac_qtrle.c
                    src/psmac/psmac_smc.c
                    src/psmac/psmac_sane.c
                    src/psmac/psmac_fpu.c
                    src/psmac/psmac_fpu_math.c
                    src/psmac/psmac_gpio.c
                    src/psmac/psmac_board_se.c
                    src/psmac/psmac_board_plus.c
                    src/psmac/psmac_board_solo.c
                    src/psmac/psmac_adb.c
                    src/psmac/psmac_scsidev.c
                    src/psmac/psmac_buscheck.c
                    src/psmac/psmac_buscheck_core.c
                    src/psmac/psmac_card.c
                    src/psmac/psmac_boot.c
                    src/psmac/psmac_crash.c
                    src/psmac/psmac_power.c
                    src/psmac/psmac_recovery.c
                    src/psmac/psmac_cmdline.c
                    src/psmac/psmac_diag.c
                    src/psmac/psmac_apnet.c
                    src/alice/alice_psmac.c
                    src/psmac/psmac_ppc.cpp
                    src/psmac/psmac_ppc_input.cpp
                    src/psmac/psmac_ppc_storage.cpp
                    src/psmac/psmac_ppc_display.cpp
                    src/psmac/psmac_ppc_se.cpp
                    src/psmac/psmac_ppc_scsi.cpp
                    src/psmac/psmac_ppc_se_screen.cpp
                    ${PPCSYS_FILES}
                    src/alice/alice_net.c
                    src/alice/alice_status.c
                    src/alice/alice_psmac_status.c
                    src/alice/wifi/sdio.c
                    src/alice/wifi/chip.c
                    src/alice/wifi/fmac.c
                    src/alice/wifi/fmac_ap.c
                    src/alice/bt/bt_pi.c
                    src/alice/bt/bthost.c
                    src/psmac/psmac_usb.c
                    src/psmac/psmac_usbnet.c
                    src/psmac/psmac_usbdisk.c
                    src/psmac/psmac_fatfs.c
                    src/psmac/psmac_hfsview.c
                    src/psmac/usbnet_frame.c
                    src/psmac/usb_hcint.c
                    src/psmac/psmac_netprobe.c
                    src/psmac/psmac_ip.c
                    src/psmac/psmac_remote.c
                    src/psmac/psmac_files.c
                    src/psmac/psmac_windows.c
                    src/alice/usb/frf_dwc2.c
                    src/alice/usb/frf_dwc2_pio.c
                    src/alice/usb/frf_usb_native_hid.c
                )
                include_directories(src/alice)
                # mac.mmu=full's abort side reads and writes the 68k registers held in x19-x29, as vectors.c does
                set_source_files_properties(src/psmac/psmac_mmufault.c PROPERTIES COMPILE_FLAGS
                     "-ffixed-x19 -ffixed-x20 -ffixed-x21 -ffixed-x22 -ffixed-x23 -ffixed-x24 -ffixed-x25 -ffixed-x26 \
                      -ffixed-x27 -ffixed-x28 -ffixed-x29")
                # The Aurora68 PC Card (slot $D, docs/19-pc-card.md): a PC from Aurora86's libaurora86.a, which this tree
                # does not contain. Off by default, so that the normal kernel and CI need nothing from Aurora86:
                #   -DPSMAC_PC=ON -DAURORA86_DIR=/path/to/aurora86 (its scripts/build-p2.sh made build/p2/aarch64be/)
                option(PSMAC_PC "the Aurora68 PC Card, with Aurora86's libaurora86.a linked in" OFF)
                set(AURORA86_DIR "" CACHE PATH "the Aurora86 checkout whose build/p2/aarch64be/libaurora86.a is linked (PSMAC_PC=ON)")
                if(PSMAC_PC)
                    set(AURORA86_LIB ${AURORA86_DIR}/build/p2/aarch64be/libaurora86.a)
                    if(NOT EXISTS ${AURORA86_LIB} OR NOT EXISTS ${AURORA86_DIR}/src/rt/aurora86.h)
                        message(FATAL_ERROR "PSMAC_PC=ON: no ${AURORA86_LIB} (set AURORA86_DIR to an Aurora86 checkout after its make p2)")
                    endif()
                    add_compile_definitions(PSMAC_PC)
                    list(APPEND BASE_FILES src/psmac/psmac_pc.c)
                    set_source_files_properties(src/psmac/psmac_pc.c PROPERTIES INCLUDE_DIRECTORIES ${AURORA86_DIR}/src/rt)
                    message(STATUS "The Aurora68 PC Card: ${AURORA86_LIB}")
                endif()
                # The Aurora68 Apple II Card (slot $E, docs/20-apple-ii-card.md): an 8-bit Apple II from Aurora65's
                # libaurora65.a, likewise off by default:
                #   -DPSMAC_A2=ON -DAURORA65_DIR=/path/to/aurora65 (its make p2 made build/p2/aarch64be/)
                option(PSMAC_A2 "the Aurora68 Apple II Card, with Aurora65's libaurora65.a linked in" OFF)
                set(AURORA65_DIR "" CACHE PATH "the Aurora65 checkout whose build/p2/aarch64be/libaurora65.a is linked (PSMAC_A2=ON)")
                if(PSMAC_A2)
                    set(AURORA65_LIB ${AURORA65_DIR}/build/p2/aarch64be/libaurora65.a)
                    if(NOT EXISTS ${AURORA65_LIB} OR NOT EXISTS ${AURORA65_DIR}/src/core/aurora65.h)
                        message(FATAL_ERROR "PSMAC_A2=ON: no ${AURORA65_LIB} (set AURORA65_DIR to an Aurora65 checkout after its make p2)")
                    endif()
                    add_compile_definitions(PSMAC_A2)
                    list(APPEND BASE_FILES src/psmac/psmac_a2.c)
                    set_source_files_properties(src/psmac/psmac_a2.c PROPERTIES INCLUDE_DIRECTORIES ${AURORA65_DIR}/src/core)
                    message(STATUS "The Aurora68 Apple II Card: ${AURORA65_LIB}")
                endif()
                # the guest scheduler (psmac_guest.c): the PC and the Apple on one core, the front window's first
                if(PSMAC_PC OR PSMAC_A2)
                    list(APPEND BASE_FILES src/psmac/psmac_guest.c)
                endif()
                # Alice68's FIFO transport, unchanged, under other names: psmac_usb.c's
                # frf_dwc2_pio_* choose between it and the DMA transport (usb=pio)
                set_source_files_properties(src/alice/usb/frf_dwc2_pio.c PROPERTIES COMPILE_DEFINITIONS
                    "frf_dwc2_pio_packet=frf_dwc2_fifo_packet;frf_dwc2_pio_init=frf_dwc2_fifo_init;frf_dwc2_pio_get_descriptor=frf_dwc2_fifo_get_descriptor")
            elseif(${VARIANT} STREQUAL "pistorm")
                add_compile_definitions(PISTORM)
                list(APPEND BASE_FILES
                    src/pistorm/ps_protocol.c
                )
            else()
                add_compile_definitions(PISTORM_CLASSIC)
                list(APPEND BASE_FILES
                    src/pistorm/ps_classic_protocol.c
                    src/pistorm/cpld.c
                    src/pistorm/libxsvf/xsvf.c
                    src/pistorm/libxsvf/tap.c
                    src/pistorm/libxsvf/svf.c
                    src/pistorm/libxsvf/statename.c
                    src/pistorm/libxsvf/scan.c
                    src/pistorm/libxsvf/play.c
                )
            endif()
            include_directories(src/pistorm)
            list(APPEND BASE_FILES
                src/boards/z2ram.c
                src/boards/emu68rom.c
            )
        else()
            message(FATAL_ERROR "PiStorm variants are supported on raspi targets, only.")
        endif()
    endif()
else()
    message(FATAL_ERROR "Wrong variant selected: ${VARIANT}")
endif()

list(APPEND ARCH_FILES
    src/aarch64/start.c
    src/aarch64/mmu.c
    src/aarch64/RegisterAllocator64.c
    src/aarch64/vectors.c
    src/aarch64/intc.c
)

set(LINKER_SCRIPT ${CMAKE_SOURCE_DIR}/scripts/ldscript-be64.lds)
add_link_options(
    -Wl,--build-id
    -nostdlib
    -nostartfiles
    -nodefaultlibs
    -static
    -static-libgcc
    -Wl,-EB
    -Wl,-Map,${CMAKE_BINARY_DIR}/Emu68.map
    -Wl,--format=elf64-bigaarch64
    -T ${LINKER_SCRIPT}
)

add_compile_options(
    -mbig-endian
    -ffreestanding
    -O3
    -march=armv8-a+crc
    -mtune=cortex-a72
    -fomit-frame-pointer
    -fno-exceptions
    -fno-unwind-tables
    -fno-asynchronous-unwind-tables
    -fno-stack-protector
    -fno-pic
    -fno-pie
    -fno-semantic-interposition
    -falign-functions=32
    -Wall
    -Wextra
    -Werror
    -ffixed-x12
    ${CONTEXT_RESERVE_FLAGS}
)

if (CMAKE_COMPILER_IS_GNUCC AND CMAKE_C_COMPILER_VERSION VERSION_GREATER_EQUAL 10.0)
    add_compile_options(-mno-outline-atomics)
endif()

add_executable(Emu68.elf
    ${ARCH_FILES}
    ${TARGET_FILES}
    ${BASE_FILES}
    ${EMU68_FILES}
)

# Disable exceptions and RTTI for all C++ files
target_compile_options(Emu68.elf
  PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti -fno-exceptions>
)

add_custom_command(
    TARGET Emu68.elf POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -v -O binary "${CMAKE_BINARY_DIR}/Emu68.elf" "${CMAKE_BINARY_DIR}/Emu68.img"
    COMMAND ${GZIP} -f "${CMAKE_BINARY_DIR}/Emu68.img"
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
)

add_dependencies(Emu68.elf ppc_rom)

add_subdirectory(external)

target_link_libraries(Emu68.elf libdeflate_static)
if(PSMAC_PC)
    target_link_libraries(Emu68.elf ${AURORA86_LIB})   # its only outside names are the six a86_host_* (psmac_pc.c)
endif()
if(PSMAC_A2)
    target_link_libraries(Emu68.elf ${AURORA65_LIB})   # its only outside names are the three a65_host_* (psmac_a2.c)
endif()

if(${VARIANT} STREQUAL "psmac")
    # The exact FPU (docs/17-exact-fpu.md): Berkeley SoftFloat 3e (src/psmac/third_party/softfloat, README.md
    # there) and the FPU's own two files. They run on core 0, whose floating-point and SIMD registers hold
    # the 68k's state (the double-precision FPU's FP0-FP7, the JIT's context in v19-v26): integer code only,
    # -mgeneral-regs-only. SoftFloat is compiled as its author wrote it, with three of its warnings quieted
    # (unused labels, case fall-through, a signed comparison), not edited.
    include(src/psmac/third_party/softfloat/files.cmake)
    set(SOFTFLOAT_INCLUDES
        ${CMAKE_SOURCE_DIR}/src/psmac/third_party/softfloat
        ${CMAKE_SOURCE_DIR}/src/psmac/third_party/softfloat/include
        ${CMAKE_SOURCE_DIR}/src/psmac/third_party/softfloat/68881)
    add_library(softfloat STATIC ${SOFTFLOAT_FILES})
    target_include_directories(softfloat PRIVATE ${SOFTFLOAT_INCLUDES})
    target_compile_options(softfloat PRIVATE -mgeneral-regs-only -Wno-unused-label -Wno-implicit-fallthrough -Wno-sign-compare)
    set_source_files_properties(src/psmac/psmac_fpu.c src/psmac/psmac_fpu_math.c PROPERTIES
        COMPILE_FLAGS "-mgeneral-regs-only" INCLUDE_DIRECTORIES "${SOFTFLOAT_INCLUDES}")
    target_link_libraries(Emu68.elf softfloat)
endif()
target_include_directories(Emu68.elf PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/external/capstone/include)
target_include_directories(Emu68.elf PRIVATE ${CMAKE_BINARY_DIR}/include)
target_compile_definitions(Emu68.elf PRIVATE 
    EMU68_VERSION_MAJOR=${CMAKE_PROJECT_VERSION_MAJOR}
    EMU68_VERSION_MINOR=${CMAKE_PROJECT_VERSION_MINOR}
)

if(ENABLE_DISASM)
    target_compile_definitions(Emu68.elf PRIVATE EMU68_ENABLE_DISASM=1)
    target_link_libraries(Emu68.elf capstone_static)
endif()

configure_file(include/version.h.in include/version.h @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/.git/index)
