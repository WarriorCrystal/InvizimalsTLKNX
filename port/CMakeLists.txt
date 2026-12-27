cmake_minimum_required(VERSION 3.20)
# One source tree, two executables: the story game (EBOOT) and Battle Mode
# (ARENA.SELF), each configured into its own build dir with its own lift.
set(PORT_NAME "InvizimalsStory" CACHE STRING "Executable name")
project(${PORT_NAME}
    VERSION 0.1.0
    LANGUAGES C CXX
    DESCRIPTION "Recompiled PS3 game project (ps3recomp)"
)

# ---------------------------------------------------------------------------
# Standards
# ---------------------------------------------------------------------------
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Prefer Ninja if available
if(NOT CMAKE_GENERATOR MATCHES "Ninja" AND NOT DEFINED ENV{CMAKE_GENERATOR})
    message(STATUS "Tip: use -G Ninja for faster builds")
endif()

# ---------------------------------------------------------------------------
# The two directories this project is built from
# ---------------------------------------------------------------------------
# PS3RECOMP_DIR is the toolkit checkout: include/, runtime/, libs/, tools/.
# RECOMP_DIR is where the lifter's output for THIS game lives. They are
# separate on purpose -- a port keeps its generated code in its own tree and
# points at whatever toolkit checkout it is building against:
#
#   cmake -B build -G Ninja \
#         -DPS3RECOMP_DIR=/path/to/ps3recomp \
#         -DRECOMP_DIR=/path/to/my_game/recompiled
#
if(NOT DEFINED PS3RECOMP_DIR)
    # Default: this project is still sitting inside ps3recomp/templates/project/
    get_filename_component(PS3RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../" ABSOLUTE)
endif()
get_filename_component(PS3RECOMP_DIR "${PS3RECOMP_DIR}" ABSOLUTE)

set(RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/recompiled" CACHE PATH
    "Directory holding the lifter's output: ppu_recomp.h and the lifted sources")
get_filename_component(RECOMP_DIR "${RECOMP_DIR}" ABSOLUTE)

message(STATUS "ps3recomp SDK:   ${PS3RECOMP_DIR}")
message(STATUS "Lifted output:   ${RECOMP_DIR}")

if(NOT EXISTS "${RECOMP_DIR}/ppu_recomp.h")
    message(FATAL_ERROR
        "No ppu_recomp.h in ${RECOMP_DIR}.\n"
        "That header and the lifted sources beside it are what "
        "tools/ppu_lifter.py writes. Run the lifter, drop its output there, "
        "or point -DRECOMP_DIR= at wherever it already is.")
endif()

# The lifted translation units. A game's lift is hundreds of generated files,
# so they are globbed rather than listed; re-run CMake after a fresh lift.
file(GLOB RECOMP_SOURCES CONFIGURE_DEPENDS
    "${RECOMP_DIR}/*.c"
    "${RECOMP_DIR}/*.cpp"
)
if(NOT RECOMP_SOURCES)
    message(FATAL_ERROR
        "${RECOMP_DIR} has a ppu_recomp.h but no .c or .cpp beside it. The "
        "lifted functions and the function table live in those; without them "
        "there is nothing to run.")
endif()
list(LENGTH RECOMP_SOURCES RECOMP_SOURCE_COUNT)
message(STATUS "Lifted sources:  ${RECOMP_SOURCE_COUNT} file(s)")

# ---------------------------------------------------------------------------
# ps3recomp runtime library
# ---------------------------------------------------------------------------
# Built from source as a subdirectory rather than imported as a prebuilt
# archive. A static library carries none of its own link requirements, so an
# imported one arrives without SDL2, pthreads, the Metal frameworks or the
# Winsock/XInput imports -- the link then fails on every platform for a
# different reason. add_subdirectory hands all of that over with the target.
# PORT_RSX_GL: draw through OpenGL (port/gl) in place of D3D12. The Switch
# build always does; on Windows it is there to test that path.
option(PORT_RSX_GL "RSX renderer on OpenGL" ${NINTENDO_SWITCH})
if(PORT_RSX_GL)
    add_compile_definitions(RSX_D3D12_ON_GL)
    include_directories("${CMAKE_CURRENT_SOURCE_DIR}/gl")
endif()
add_subdirectory("${PS3RECOMP_DIR}" "${CMAKE_BINARY_DIR}/ps3recomp_sdk"
                 EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# The HLE NID table
# ---------------------------------------------------------------------------
# Maps each firmware import NID onto the handler in the runtime that answers
# it. A port may keep a hand-curated one beside its lift; otherwise generate
# the canonical every-module table, which is what the toolkit's own boot
# harness uses.
if(EXISTS "${RECOMP_DIR}/ppu_hle_nids.cpp")
    set(HLE_NID_TABLE "${RECOMP_DIR}/ppu_hle_nids.cpp")
    message(STATUS "HLE NID table:   ${HLE_NID_TABLE}")
else()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(HLE_NID_TABLE "${CMAKE_CURRENT_BINARY_DIR}/ppu_hle_nids.cpp")
    # The generator discovers handlers from library definitions. Rebuild when
    # an existing module changes, and reconfigure when a new module is added.
    file(GLOB_RECURSE HLE_NID_SOURCES CONFIGURE_DEPENDS
        "${PS3RECOMP_DIR}/libs/*.c")
    # A removed input cannot make the output older than a remaining dependency.
    # Track the list itself so deletions also remove stale handler references.
    set(HLE_NID_SOURCE_LIST "${CMAKE_CURRENT_BINARY_DIR}/hle_nid_sources.txt")
    file(GENERATE OUTPUT "${HLE_NID_SOURCE_LIST}" CONTENT "${HLE_NID_SOURCES}\n")
    add_custom_command(
        OUTPUT "${HLE_NID_TABLE}"
        COMMAND "${Python3_EXECUTABLE}"
                "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                --out "${HLE_NID_TABLE}" --all
        DEPENDS "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                "${PS3RECOMP_DIR}/tools/nid_database.py"
                ${HLE_NID_SOURCES} "${HLE_NID_SOURCE_LIST}"
        COMMENT "Generating the HLE NID -> handler table")
    message(STATUS "HLE NID table:   generated (every module)")
endif()

# ---------------------------------------------------------------------------
# The game executable
# ---------------------------------------------------------------------------
# The PPU boot scaffold is compiled here rather than taken from the runtime
# library: every one of these files #includes the lifter's per-game
# ppu_recomp.h, so they can only be built against a particular lift.
set(PS3RECOMP_SCAFFOLD
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_loader.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_hle.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_fs.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_sysprx.cpp"
)

# ---------------------------------------------------------------------------
# Lifted SPU images (optional)
# ---------------------------------------------------------------------------
# A title that runs SPU work gets its images lifted into <SPU_DIR>/<image>/ by
# tools/spu_lifter.py, with a registration TU generated by
# tools/build_spu_workloads.py. cellSpurs dispatches them by content
# fingerprint, so the generated table is keyed to the images THIS build ships:
# a table generated from another release registers signatures that can never
# match, which is worse than shipping none. Both the table and the job-module
# registry self-register from constructors and are therefore optional -- a tree
# that has not lifted its SPU images yet configures and links without them.
set(SPU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/spu" CACHE PATH
    "Directory holding the lifted SPU images (<SPU_DIR>/<image>/spu_recomp.c)")
option(PORT_ENABLE_SPU "Compile and register the title's lifted SPU images" ON)

set(PORT_SPU_INPUTS "" CACHE STRING
    "Input files to scan for all embedded SPU ELF programs (semicolon-separated decrypted ELF/PRX/data paths)")
set(SPU_SOURCES "")
if(PORT_ENABLE_SPU AND PORT_SPU_INPUTS)
    include("${PS3RECOMP_DIR}/cmake/PS3RecompSPU.cmake")
    ps3recomp_generate_spu("${CMAKE_CURRENT_BINARY_DIR}/generated_spu" ${PORT_SPU_INPUTS})
    list(APPEND SPU_SOURCES ${SPU_GENERATED_SOURCES}
         "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c")
elseif(PORT_ENABLE_SPU)
    file(GLOB SPU_LIFTED CONFIGURE_DEPENDS "${SPU_DIR}/*/spu_recomp.c")
    if(SPU_LIFTED)
        # scripts/spu_reg_cache.py's rewrite (registers in locals between
        # calls) takes the place of the plain lift wherever it has been run.
        option(PORT_SPU_REG_CACHE "Use spu_recomp_rc.c where it exists" ON)
        if(PORT_SPU_REG_CACHE)
            set(_l "")
            foreach(f IN LISTS SPU_LIFTED)
                string(REPLACE "spu_recomp.c" "spu_recomp_rc.c" r "${f}")
                if(EXISTS "${r}")
                    list(APPEND _l "${r}")
                else()
                    list(APPEND _l "${f}")
                endif()
            endforeach()
            set(SPU_LIFTED ${_l})
        endif()
        list(LENGTH SPU_LIFTED SPU_IMAGE_COUNT)
        message(STATUS "Lifted SPU:      ${SPU_IMAGE_COUNT} image(s)")
        # The musttail indirect-branch fast path. Excluded from the runtime
        # library on purpose (see the SDK root CMakeLists): it must be built
        # here, by clang, or the tail call degrades to a plain call and a guest
        # loop that branches indirectly walks the thread stack off its guard
        # page a few thousand iterations in.
        list(APPEND SPU_SOURCES ${SPU_LIFTED}
             "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c"
             "${CMAKE_CURRENT_SOURCE_DIR}/spu_skin_host.c" "${CMAKE_CURRENT_SOURCE_DIR}/spu_mp3.c" "${CMAKE_CURRENT_SOURCE_DIR}/spu_snd.c")
        # Generated beside the lift; each is present only once its generator
        # has been run, so each is included only if it is actually here.
        foreach(gen IN ITEMS spu_workloads.c jobmods_register.c taskset_policy_bytes.c)
            if(EXISTS "${SPU_DIR}/${gen}")
                list(APPEND SPU_SOURCES "${SPU_DIR}/${gen}")
            else()
                message(STATUS "  (no ${gen} -- not registered)")
            endif()
        endforeach()
    else()
        message(STATUS "Lifted SPU:      none found in ${SPU_DIR}")
    endif()
endif()

# On the console the lifted SPU images are compiled by the PC's clang instead of
# devkitA64's GCC: 15-20 % fewer instructions in the sound mixer's loops. They
# are plain C that calls the runtime, so the objects link like any other.
# SPU_CLANG= (empty) goes back to GCC.
# LIFT_PROFILE=<file.profdata>: which paths really run (port/switch/pgo.sh), for the layout of the
# code; it never changes what the code does. Used by both the SPU images and the PPU code below.
set(LIFT_PROFILE "" CACHE FILEPATH "merged clang profile for the lifted code of the console build")
set(_prof "")
if(LIFT_PROFILE AND EXISTS "${LIFT_PROFILE}")
    set(_prof "-fprofile-instr-use=${LIFT_PROFILE}")
endif()
# With the profile, the parts of a function that never run go to a section of their own (.text.split.*,
# which port/switch/nx.ld puts away from the rest): the A57 holds 48 KB of code, a sound pass runs through
# several times that, and what it fetches should not be half unused. LIFT_SPLIT=OFF: functions in one piece.
option(LIFT_SPLIT "Console: split never-run code off the lifted functions" ON)
set(_split "")
if(_prof AND LIFT_SPLIT)
    set(_split "-fsplit-machine-functions")
endif()
set(SPU_INRANGE_FLAG "-DSPU_FLOAT_INRANGE" CACHE STRING "-DSPU_FLOAT_INRANGE: no extended-range fix-up in the job modules")
if(NINTENDO_SWITCH AND SPU_SOURCES)
    file(GLOB _clang "${CMAKE_CURRENT_SOURCE_DIR}/../tools/llvm-mingw/bin/clang.exe")
    set(SPU_CLANG "${_clang}" CACHE STRING "clang for the lifted SPU images of the console build")
    if(SPU_CLANG)
        set(_a "${CMAKE_CURRENT_SOURCE_DIR}/../tools/devkitpro")
        set(_src "")
        foreach(f IN LISTS SPU_SOURCES)
            if(f MATCHES "/([^/]+)/spu_recomp_rc\\.c$")
                set(_n "${CMAKE_MATCH_1}")
                set(_o "${CMAKE_CURRENT_BINARY_DIR}/spu_clang/${_n}.o")
                set(_x "")
                if(_n MATCHES "^jobmod_")
                    set(_x ${SPU_INRANGE_FLAG})
                endif()
                get_filename_component(_d "${f}" DIRECTORY)
                add_custom_command(OUTPUT "${_o}"
                    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/spu_clang"
                    COMMAND "${SPU_CLANG}" --target=aarch64-none-elf -DRSX_D3D12_ON_GL -DSPU_USE_DISPATCH_MT
                        "-I${PS3RECOMP_DIR}/include" "-I${PS3RECOMP_DIR}/runtime/spu" "-I${PS3RECOMP_DIR}/runtime/ppu"
                        "-I${PS3RECOMP_DIR}/runtime/memory" "-I${PS3RECOMP_DIR}/runtime/syscalls"
                        "-I${PS3RECOMP_DIR}/runtime/platform" "-I${CMAKE_CURRENT_SOURCE_DIR}" "-I${_d}"
                        -march=armv8-a+crc+crypto -mtune=cortex-a57 -fPIE -ffunction-sections -fdata-sections
                        -D__SWITCH__ -D_GNU_SOURCE -isystem "${CMAKE_CURRENT_SOURCE_DIR}/switch/include"
                        -include "${CMAKE_CURRENT_SOURCE_DIR}/switch/include/nx_prelude.h"
                        -isystem "${_a}/libnx/include" -isystem "${_a}/devkitA64/aarch64-none-elf/include"
                        -DNDEBUG -std=gnu17 -w -fno-strict-aliasing -fwrapv -fno-math-errno -fdirect-access-external-data -O2 ${_split} ${_x} ${_prof}
                        -MD -MF "${_o}.d" -MT "spu_clang/${_n}.o" -o "${_o}" -c "${f}"
                    DEPENDS "${f}" ${LIFT_PROFILE} DEPFILE "${_o}.d" VERBATIM COMMENT "SPU image ${_n} (clang)")
                set_source_files_properties("${_o}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
                list(APPEND _src "${_o}")
            else()
                list(APPEND _src "${f}")
            endif()
        endforeach()
        set(SPU_SOURCES ${_src})
    endif()
endif()

# PPU_CLANG=ON: the lifted PPU code through the same clang, with the profile.
option(PPU_CLANG "Console: compile the lifted PPU code with clang" OFF)
if(NINTENDO_SWITCH AND PPU_CLANG)
    file(GLOB _clangxx "${CMAKE_CURRENT_SOURCE_DIR}/../tools/llvm-mingw/bin/clang++.exe")
    set(_a "${CMAKE_CURRENT_SOURCE_DIR}/../tools/devkitpro")
    file(GLOB _cxxinc "${_a}/devkitA64/aarch64-none-elf/include/c++/*")
    set(_src "")
    foreach(f IN LISTS RECOMP_SOURCES)
        if(f MATCHES "/(ppu_recomp_[0-9]+)\\.cpp$")
            set(_n "${CMAKE_MATCH_1}")
            set(_o "${CMAKE_CURRENT_BINARY_DIR}/ppu_clang/${_n}.o")
            add_custom_command(OUTPUT "${_o}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/ppu_clang"
                COMMAND "${_clangxx}" --target=aarch64-none-elf -nostdinc++ -DRSX_D3D12_ON_GL
                    -march=armv8-a+crc+crypto -mtune=cortex-a57 -fPIE -ffunction-sections -fdata-sections
                    -D__SWITCH__ -D_GNU_SOURCE -isystem "${CMAKE_CURRENT_SOURCE_DIR}/switch/include"
                    -include "${CMAKE_CURRENT_SOURCE_DIR}/switch/include/nx_prelude.h"
                    -isystem "${_cxxinc}" -isystem "${_cxxinc}/aarch64-none-elf"
                    -isystem "${_a}/libnx/include" -isystem "${_a}/devkitA64/aarch64-none-elf/include"
                    "-I${RECOMP_DIR}" "-I${PS3RECOMP_DIR}/include" "-I${PS3RECOMP_DIR}/runtime/ppu"
                    "-I${PS3RECOMP_DIR}/runtime/spu" "-I${PS3RECOMP_DIR}/runtime/memory"
                    "-I${PS3RECOMP_DIR}/runtime/syscalls" "-I${PS3RECOMP_DIR}/runtime/platform" "-I${CMAKE_CURRENT_SOURCE_DIR}"
                    -DNDEBUG -std=gnu++20 -w -fno-exceptions -fno-strict-aliasing -fwrapv -ffp-contract=off -fno-math-errno -fdirect-access-external-data -O2 ${_split} ${_prof}
                    -MD -MF "${_o}.d" -MT "ppu_clang/${_n}.o" -o "${_o}" -c "${f}"
                DEPENDS "${f}" ${LIFT_PROFILE} DEPFILE "${_o}.d" VERBATIM COMMENT "PPU ${_n} (clang)")
            set_source_files_properties("${_o}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
            list(APPEND _src "${_o}")
        else()
            list(APPEND _src "${f}")
        endif()
    endforeach()
    set(RECOMP_SOURCES ${_src})
endif()

add_executable(${PROJECT_NAME}
    main.cpp
    fcov.cpp
    stubs.cpp
    port_extension.cpp
    ${PS3RECOMP_SCAFFOLD}
    ${HLE_NID_TABLE}
    ${RECOMP_SOURCES}
    ${SPU_SOURCES}
)

# The lifted SPU sources use bare #include "spu_context.h". Scope that include
# directory (and their flags) to those TUs alone: adding it to the whole target
# changes the compile command of every lifted PPU TU, and those are large enough
# that the needless rebuild is measured in tens of minutes.
#   SPU_USE_DISPATCH_MT -- route SPU_IB_DISPATCH through the musttail path.
#   -O2                 -- the target-wide -O1 exists for the huge PPU TUs; the
#                          SPU sources are small and decode-hot, so they get
#                          full optimization. The last -O on the line wins.
if(SPU_SOURCES)
    set_source_files_properties(${SPU_SOURCES} PROPERTIES
        INCLUDE_DIRECTORIES "${PS3RECOMP_DIR}/runtime/spu;${CMAKE_CURRENT_SOURCE_DIR}"
        COMPILE_DEFINITIONS SPU_USE_DISPATCH_MT)
    if(NOT MSVC OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set_source_files_properties(${SPU_SOURCES} PROPERTIES COMPILE_OPTIONS "-O2")
        # The sound mixer's modules, on the console: see SPU_FLOAT_INRANGE in spu_helpers.h.
        if(NINTENDO_SWITCH OR CMAKE_SYSTEM_NAME MATCHES "Horizon|Switch|Generic")
            foreach(f IN LISTS SPU_SOURCES)
                if(f MATCHES "/jobmod_")
                    set_source_files_properties("${f}" PROPERTIES COMPILE_OPTIONS "-O2;${SPU_INRANGE_FLAG}")
                endif()
            endforeach()
        endif()
    endif()
endif()

# app.rc carries the icon, the version block and the manifest, and needs a
# resource compiler. Listing it as a source on a host that has none is not a
# link error, it is a "no rule to make" for a file nothing can consume.
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/app.rc")
    enable_language(RC)
    set(APP_RC "${CMAKE_CURRENT_SOURCE_DIR}/app.rc")
    target_sources(${PROJECT_NAME} PRIVATE "${APP_RC}")
    set(APP_TITLE "Invizimals: The Lost Kingdom")
    if(PORT_NAME MATCHES "Arena")
        string(APPEND APP_TITLE " - Battle Mode")
    endif()
    # A header, not -D: windres loses the quotes and spaces of a definition.
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/app_rc.h.tmp" "#define APP_TITLE \"${APP_TITLE}\"\n#define APP_EXE \"${PORT_NAME}.exe\"\n")
    set(APP_ICO "${CMAKE_CURRENT_SOURCE_DIR}/../game/icon.ico")
    if(EXISTS "${APP_ICO}")
        file(APPEND "${CMAKE_CURRENT_BINARY_DIR}/app_rc.h.tmp" "#define APP_ICON \"${APP_ICO}\"\n")
        set_source_files_properties("${APP_RC}" PROPERTIES OBJECT_DEPENDS "${APP_ICO}")
    endif()
    configure_file("${CMAKE_CURRENT_BINARY_DIR}/app_rc.h.tmp" "${CMAKE_CURRENT_BINARY_DIR}/app_rc.h" COPYONLY)
    set_property(SOURCE "${APP_RC}" APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
endif()

if(NINTENDO_SWITCH)
    target_sources(${PROJECT_NAME} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/switch/nx_boot.c" "${CMAKE_CURRENT_SOURCE_DIR}/switch/nx_test.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/switch/nx_posix.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/switch/nx_audio.c" "${CMAKE_CURRENT_SOURCE_DIR}/switch/nx_stretch.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/switch/nx_house.c" "${CMAKE_CURRENT_SOURCE_DIR}/switch/nx_gpumem.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/switch/nx_remap.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/switch/nx_vm.c")
    if(PORT_NAME MATCHES "Arena")
        target_compile_definitions(${PROJECT_NAME} PRIVATE NX_GAME="arena")
    endif()
    target_link_options(${PROJECT_NAME} PRIVATE
        -Wl,--wrap=__libnx_init -Wl,--wrap=pthread_create -Wl,--wrap=SDL_SetWindowSize
        -Wl,--wrap=svcSleepThread -Wl,--wrap=svcWaitProcessWideKeyAtomic -Wl,--wrap=fsFileRead -Wl,--wrap=fsFileWrite -Wl,--wrap=nv50_ir_generate_code -Wl,--wrap=_debug_vprintf -Wl,--wrap=_ZN7nv50_ir7Program10emitBinaryEP17nv50_ir_prog_info
        -Wl,--wrap=st_get_program_binary_driver_sha1 -Wl,--wrap=nvMapCreate -Wl,--wrap=nvAddressSpaceCreate -Wl,--wrap=abort)
    # The few files of the graphics driver that patches/mesa-nouveau.diff changes; linked ahead of
    # the same ones in portlibs' libEGL.a (same Mesa tag, same structure layouts).
    get_filename_component(MESA "${CMAKE_CURRENT_SOURCE_DIR}/../tools/src/mesa" ABSOLUTE)
    set(NV "${MESA}/src/gallium/drivers/nouveau")
    find_program(PY NAMES python python3 REQUIRED)
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/mesagen")
    execute_process(COMMAND "${PY}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/nir_lists.py" "${MESA}/src/compiler/nir" "${CMAKE_BINARY_DIR}/mesagen" COMMAND_ERROR_IS_FATAL ANY)
    add_library(nx_nouveau OBJECT "${NV}/nvc0/nx_gm20b.c" "${NV}/nouveau_fence.c" "${NV}/nvc0/nvc0_state_validate.c"
        "${NV}/nvc0/nvc0_surface.c" "${NV}/nvc0/nvc0_miptree.c" "${NV}/nvc0/nvc0_context.c" "${NV}/nvc0/nvc0_tex.c" "${NV}/nvc0/nvc0_transfer.c" "${NV}/nvc0/nvc0_vbo.c" "${NV}/nvc0/nvc0_program.c" "${NV}/nvc0/nvc0_screen.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/switch/nx_shader_cache.c")
    target_include_directories(nx_nouveau PRIVATE "${CMAKE_BINARY_DIR}/mesagen" "${MESA}/include" "${MESA}/src" "${MESA}/src/gallium/include"
        "${MESA}/src/gallium/auxiliary" "${MESA}/src/gallium/drivers" "${NV}" "${MESA}/src/mapi" "${MESA}/src/mesa"
        "${MESA}/src/compiler/nir" "${MESA}/../libdrm_nouveau/include")
    target_compile_definitions(nx_nouveau PRIVATE HAVE_PTHREAD HAVE_TIMESPEC_GET HAVE_STRUCT_TIMESPEC NDEBUG _GNU_SOURCE)
    target_compile_options(nx_nouveau PRIVATE -std=gnu11 -O2 -w)
    target_sources(${PROJECT_NAME} PRIVATE $<TARGET_OBJECTS:nx_nouveau>)
    add_library(nx_bomap OBJECT "${CMAKE_CURRENT_SOURCE_DIR}/switch/nx_bomap.c")     # ahead of libdrm_nouveau.a's
    target_include_directories(nx_bomap PRIVATE "${MESA}/../libdrm_nouveau/source" "${MESA}/../libdrm_nouveau/include")
    target_compile_options(nx_bomap PRIVATE -std=gnu11 -O2 -w)
    target_sources(${PROJECT_NAME} PRIVATE $<TARGET_OBJECTS:nx_bomap>)
endif()

target_include_directories(${PROJECT_NAME} PRIVATE
    "${RECOMP_DIR}"                            # the generated ppu_recomp.h
    "${PS3RECOMP_DIR}/include"
    "${PS3RECOMP_DIR}/runtime/ppu"
    "${PS3RECOMP_DIR}/runtime/spu"
    "${PS3RECOMP_DIR}/runtime/memory"
    "${PS3RECOMP_DIR}/runtime/syscalls"
    "${PS3RECOMP_DIR}/runtime/platform"        # win32_compat.h and friends
    "${PS3RECOMP_DIR}/libs/video"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

if(PORT_RSX_GL)
    get_filename_component(INVZ_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/gl" "${CMAKE_BINARY_DIR}/gl")
    target_link_libraries(ps3recomp_runtime PUBLIC d3d12_gl)
endif()
# Story: the sound mixer's silent buses (needs the lifted job module)
if(PORT_NAME STREQUAL "InvizimalsStory" AND EXISTS "${SPU_DIR}/jobmod_9936a9a1c359_e16B00/spu_recomp.c")
    target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/spu_mixskip.c")
endif()
# The files the drawing, sound and job threads spend their time in: on the console through the same
# clang and profile as the game code, counted along with it by PORT_PROFILE_GEN. Thread-local variables:
# see switch/tls_fix.cmake. HOT_CLANG=OFF goes back to GCC.
option(HOT_CLANG "Console: compile the renderer's busy files with clang" ON)
set(HOT_LIB "")
foreach(f rsx_d3d12_backend rsx_commands rsx_texture_layout rsx_fp_decompiler rsx_vp_decompiler)
    list(APPEND HOT_LIB "libs/video/${f}.c")
endforeach()
list(APPEND HOT_LIB libs/video/cellGcmSys.c)
foreach(f spu_channels spu_drain spu_workload spurs_job spurs_policy spu_coherency)
    list(APPEND HOT_LIB "runtime/spu/${f}.c")
endforeach()
set(HOT_PORT spu_mixskip spu_snd spu_mp3 spu_skin_host)      # port/<f>.c, sources of the game itself
if(NINTENDO_SWITCH AND HOT_CLANG AND SPU_CLANG AND PORT_RSX_GL)
    set(_a "${CMAKE_CURRENT_SOURCE_DIR}/../tools/devkitpro")
    get_target_property(_ls ps3recomp_runtime SOURCES)
    set(_hot "${CMAKE_CURRENT_SOURCE_DIR}/gl/d3d12_gl.c")
    foreach(f IN LISTS HOT_LIB)
        list(APPEND _hot "${PS3RECOMP_DIR}/${f}")
        list(FILTER _ls EXCLUDE REGEX "(^|/)${f}$")
    endforeach()
    set_property(TARGET ps3recomp_runtime PROPERTY SOURCES ${_ls})
    get_target_property(_ps ${PROJECT_NAME} SOURCES)
    foreach(f IN LISTS HOT_PORT)
        if("${CMAKE_CURRENT_SOURCE_DIR}/${f}.c" IN_LIST _ps)
            list(REMOVE_ITEM _ps "${CMAKE_CURRENT_SOURCE_DIR}/${f}.c")
            list(APPEND _hot "${CMAKE_CURRENT_SOURCE_DIR}/${f}.c")
        endif()
    endforeach()
    set_property(TARGET ${PROJECT_NAME} PROPERTY SOURCES ${_ps})
    set(_objs "")
    foreach(f IN LISTS _hot)
        get_filename_component(_n "${f}" NAME_WE)
        set(_o "${CMAKE_CURRENT_BINARY_DIR}/hot_clang/${_n}.o")
        set(_x "")
        if(_n MATCHES "^spu_(snd|mp3|skin_host)$")          # built with the lifted images, see SPU_SOURCES
            set(_x -DSPU_USE_DISPATCH_MT)
        endif()
        add_custom_command(OUTPUT "${_o}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/hot_clang"
            COMMAND "${SPU_CLANG}" --target=aarch64-none-elf -DRSX_D3D12_ON_GL
                "-I${CMAKE_CURRENT_SOURCE_DIR}/gl" "-I${CMAKE_CURRENT_SOURCE_DIR}/gl/khronos" "-I${PS3RECOMP_DIR}/include"
                "-I${PS3RECOMP_DIR}/libs/system" "-I${PS3RECOMP_DIR}/libs/video" "-I${PS3RECOMP_DIR}/libs/input"
                "-I${PS3RECOMP_DIR}/libs/spurs" "-I${PS3RECOMP_DIR}/runtime/spu" "-I${PS3RECOMP_DIR}/runtime/platform"
                "-I${PS3RECOMP_DIR}/runtime/ppu" "-I${PS3RECOMP_DIR}/runtime/memory" "-I${PS3RECOMP_DIR}/runtime/syscalls"
                "-I${CMAKE_CURRENT_SOURCE_DIR}"
                -march=armv8-a+crc+crypto -mtune=cortex-a57 -fPIE -ffunction-sections -fdata-sections
                -D__SWITCH__ -D_GNU_SOURCE -isystem "${CMAKE_CURRENT_SOURCE_DIR}/switch/include"
                -include "${CMAKE_CURRENT_SOURCE_DIR}/switch/include/nx_prelude.h"
                -isystem "${_a}/libnx/include" -isystem "${_a}/portlibs/switch/include" -isystem "${_a}/portlibs/switch/include/SDL2"
                -isystem "${_a}/devkitA64/aarch64-none-elf/include"
                -DNDEBUG -std=gnu17 -w -fno-strict-aliasing -fwrapv -ffp-contract=off -fno-math-errno -fdirect-access-external-data -O2 ${_split} ${_x} ${_prof}
                -MD -MF "${_o}.d" -MT "hot_clang/${_n}.o" -o "${_o}.s" -S "${f}"
            COMMAND "${CMAKE_COMMAND}" "-DF=${_o}.s" -P "${CMAKE_CURRENT_SOURCE_DIR}/switch/tls_fix.cmake"
            COMMAND "${SPU_CLANG}" --target=aarch64-none-elf -march=armv8-a+crc+crypto -o "${_o}" -c "${_o}.s"
            DEPENDS "${f}" "${CMAKE_CURRENT_SOURCE_DIR}/switch/tls_fix.cmake" ${LIFT_PROFILE} DEPFILE "${_o}.d" VERBATIM COMMENT "${_n} (clang)")
        set_source_files_properties("${_o}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
        list(APPEND _objs "${_o}")
    endforeach()
    target_sources(${PROJECT_NAME} PRIVATE ${_objs})   # d3d12_gl.a's own copy is then never pulled in
endif()
target_link_libraries(${PROJECT_NAME} PRIVATE
    ps3recomp_runtime
)

# The runtime is C++, and on Apple also Objective-C. Letting CMake infer the
# link language from the generated C would leave the C++ standard library out.
set_target_properties(${PROJECT_NAME} PROPERTIES LINKER_LANGUAGE CXX)

# Windows system import libraries. dbghelp symbolizes crash-handler addresses
# against the PDB, user32 and gdi32 are what the backend's window and its GDI
# present are made of, and winmm is timeBeginPeriod. None of the four names
# anything a POSIX linker can find; the D3D12 backend's own imports come in
# through the #pragma comment(lib) in libs/video/rsx_d3d12_backend.c.
if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE
        dbghelp
        user32
        gdi32
        winmm
    )
endif()

# ---------------------------------------------------------------------------
# Compiler-specific flags
# ---------------------------------------------------------------------------
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(${PROJECT_NAME} PRIVATE
        -Wall -Wextra -Wno-unused-parameter
        -fno-strict-aliasing
        # The lift spells PPC arithmetic as signed C arithmetic, which must wrap;
        # without this, clang exploits overflow UB (e.g. folds "x*x < 0" to false).
        -fwrapv
        # The target-wide -O1 the SPU note above relies on, for a build whose
        # configuration sets no optimisation level (no CMAKE_BUILD_TYPE, or one
        # CMake has no defaults for). Without it every lifted PPU TU compiled at
        # -O0: each static inline helper (ppc_rlw64, vmx_w, vm_read32_inl) is a
        # real call that spills to the stack, and those calls were most of the
        # PPU thread's profile. -O1 keeps the huge TUs' build time sane. Debug
        # and the optimised configurations keep their own levels.
        $<$<NOT:$<CONFIG:Debug,Release,RelWithDebInfo,MinSizeRel>>:-O1>
    )
elseif(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE
        /W3 /wd4100 /wd4244 /wd4267
        /Zc:__cplusplus         # report correct __cplusplus value
        # ppu_recomp.h defines PPU_FENCE, the lowering of the guest's
        # sync/lwsync/eieio/isync, and in C that is <stdatomic.h>. The lifter
        # writes C++ by default, but --single-file writes ppu_recomp.c, and a
        # port that took it would not compile without this. The runtime's own
        # build already carries the same flag for the same reason.
        /experimental:c11atomics
    )
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        _CRT_SECURE_NO_WARNINGS
    )
endif()

# The lifted translation units are machine-generated and can run to hundreds of
# thousands of lines each, so they get their own flags:
#
#   - warnings off. They are about generated code and nobody will act on them,
#     and at this volume they bury the diagnostics that matter.
#   - no floating-point contraction. arm64 fuses a multiply and an add by
#     default; a PPC fmadd is spelt as one where the lifter means one.
#   - /bigobj on MSVC. A single lifted file routinely passes the 65,536-section
#     limit of the default object format.
if(MSVC)
    set_source_files_properties(${RECOMP_SOURCES} PROPERTIES
        COMPILE_OPTIONS "/w;/bigobj")
else()
    set_source_files_properties(${RECOMP_SOURCES} PROPERTIES
        COMPILE_OPTIONS "-w;-ffp-contract=off")
    # Console: 48 KB of instruction cache for tens of megabytes of game code, so no -O3 copies of loops and blocks.
    if(NINTENDO_SWITCH OR CMAKE_SYSTEM_NAME MATCHES "Horizon|Switch|Generic")
        set_source_files_properties(${RECOMP_SOURCES} PROPERTIES
            COMPILE_OPTIONS "-w;-ffp-contract=off;-O2")
    endif()
endif()

# PORT_PROFILE_GEN: a PC build that counts what the game code does (LLVM_PROFILE_FILE=, rewritten
# every 10 s). port/switch/pgo.sh merges the counts; the console's compiler lays the code out by them.
option(PORT_PROFILE_GEN "Count executed paths in the lifted code" OFF)
if(PORT_PROFILE_GEN)
    foreach(f IN LISTS RECOMP_SOURCES SPU_SOURCES)
        set_property(SOURCE "${f}" APPEND PROPERTY COMPILE_OPTIONS "-fprofile-instr-generate")
    endforeach()
    if(PORT_RSX_GL)
        set(_hot "")
        foreach(f IN LISTS HOT_LIB)
            list(APPEND _hot "${PS3RECOMP_DIR}/${f}")
        endforeach()
        set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/spu_mixskip.c" APPEND PROPERTY COMPILE_OPTIONS "-fprofile-instr-generate")
        set_property(SOURCE ${_hot} TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY COMPILE_OPTIONS "-fprofile-instr-generate")
        set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/gl/d3d12_gl.c" DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/gl" APPEND PROPERTY COMPILE_OPTIONS "-fprofile-instr-generate")
    endif()
    target_link_options(${PROJECT_NAME} PRIVATE -fprofile-instr-generate)
    target_compile_definitions(${PROJECT_NAME} PRIVATE PORT_PROFILE_GEN)
endif()

# PORT_WINDOWED: the version for players has no console window; it logs to run_story.log / run_battle.log (main.cpp).
option(PORT_WINDOWED "Windows: no console window" OFF)
if(WIN32 AND PORT_WINDOWED)
    target_link_options(${PROJECT_NAME} PRIVATE -mwindows)
endif()

# ---------------------------------------------------------------------------
# Build extensions (optional; see cmake/PortExtensions.cmake)
# ---------------------------------------------------------------------------
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/PortExtensions.cmake")
port_apply_extensions(${PROJECT_NAME})

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION bin)

# ---------------------------------------------------------------------------
# The window launcher (macOS)
# ---------------------------------------------------------------------------
# A title that replaces its executable (sys_game_process_exitspawn, done by a
# port as an exec) loses its window with the old process image. The launcher
# holds the window for the whole session instead: it runs the port with
# PS3RECOMP_HOST_SURFACES set, the Metal backend renders into IOSurfaces it
# shares (libs/video/rsx_host_surface.h), and the image an exec brings up
# attaches to the same window again. One Objective-C file and no runtime
# library, so it builds in seconds:
#
#   ./MyGameRecomp_window [--title T] [--size WxH] -- ./MyGameRecomp <args>
if(APPLE)
    enable_language(OBJC)
    add_executable(${PROJECT_NAME}_window "${PS3RECOMP_DIR}/tools/host_window/host_window.m")
    target_include_directories(${PROJECT_NAME}_window PRIVATE "${PS3RECOMP_DIR}/libs/video")
    target_compile_definitions(${PROJECT_NAME}_window PRIVATE HOST_WINDOW_TITLE="${PROJECT_NAME}")
    target_compile_options(${PROJECT_NAME}_window PRIVATE -fobjc-arc -Wall -Wextra -Wno-unused-parameter)
    target_link_libraries(${PROJECT_NAME}_window PRIVATE
        "-framework AppKit" "-framework Metal" "-framework QuartzCore" "-framework IOSurface")
    install(TARGETS ${PROJECT_NAME}_window RUNTIME DESTINATION bin)
endif()

# llvm-mingw ignores the D3D12 backend's #pragma comment(lib), so link them here.
if(MINGW)
    target_link_libraries(${PROJECT_NAME} PRIVATE d3d12 dxgi d3dcompiler_47 dxguid)
    target_link_options(${PROJECT_NAME} PRIVATE -static)
endif()

# Firmware LLE (libspurs_jq + libsre lifted from the user's own firmware; local only).
set(FIRMWARE_LIFT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../firmware_lift" CACHE PATH "Lifted firmware modules")
target_sources(${PROJECT_NAME} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/firmware_lle.cpp"
    "${FIRMWARE_LIFT_DIR}/recomp_libspurs_jq/ppu_recomp_000.cpp"
    "${FIRMWARE_LIFT_DIR}/recomp_libsre/ppu_recomp_000.cpp")
# Edge zlib on the host: strong definitions of two story EBOOT functions.
option(PORT_EDGE_ZLIB "Replace the story EBOOT's edge zlib queue push with host inflate" ON)
if(PORT_EDGE_ZLIB)
    target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/edge_zlib_host.cpp")
    foreach(f deflate_decompress utils x86/cpu_features arm/cpu_features)    # libdeflate 1.22, unpacking only (MIT)
        target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libdeflate/lib/${f}.c")
        set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/third_party/libdeflate/lib/${f}.c" PROPERTIES COMPILE_OPTIONS "-O3")
    endforeach()
endif()
target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/prof_sampler.cpp")   # PROF_SAMPLE
# Edge MLAA kick of both games: done on the GPU, see the file.
target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/mlaa_host.cpp")
if(PORT_NAME STREQUAL "InvizimalsArena")
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/mlaa_host.cpp" PROPERTIES COMPILE_DEFINITIONS "MLAA_KICK_FUNC=func_0026ADE8")
else()
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/mlaa_host.cpp" PROPERTIES COMPILE_DEFINITIONS "MLAA_KICK_FUNC=func_004121AC")
endif()
# Story EBOOT only: wake the brb client thread at shutdown (exit to Battle Mode).
if(PORT_NAME STREQUAL "InvizimalsStory")
    target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/story_brb_shutdown.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/story_scene.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/story_cull.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/story_movie_wait.cpp")
    set(CULL_ORIG "" CACHE FILEPATH "the lifted culling, for CULL_CHECK")
    if(CULL_ORIG)
        set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/story_cull.cpp" PROPERTIES COMPILE_DEFINITIONS "CULL_ORIG=\"${CULL_ORIG}\"")
    endif()
endif()
if(PORT_NAME STREQUAL "InvizimalsArena")
    target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/arena_frame_rate.cpp")
    target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/arena_pick.cpp")
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp" APPEND PROPERTY COMPILE_DEFINITIONS "GAME_TITLE=\"Invizimals: The Lost Kingdom - Battle Mode\"")
endif()
set_source_files_properties(
    "${FIRMWARE_LIFT_DIR}/recomp_libspurs_jq/ppu_recomp_000.cpp"
    "${FIRMWARE_LIFT_DIR}/recomp_libsre/ppu_recomp_000.cpp"
    PROPERTIES COMPILE_OPTIONS "-w")
