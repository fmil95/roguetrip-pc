cmake_minimum_required(VERSION 3.20)
# Two builds: Release is optimized, Debug is not at all (/Od, MSVC's -O0)
set(CMAKE_CONFIGURATION_TYPES "Release;Debug" CACHE STRING "Builds" FORCE)
project(roguetrip_pc C CXX ASM_MASM)
# What the launcher shows. A release on GitHub with another tag is an update to it
# ("Beta 2" is the tag beta-2, "Beta (hotfix 1)" is beta-hotfix-1): change this for each one.
set(PORT_VERSION "Beta (hotfix 2)")

# The port is 32-bit: the game code stores pointers in s32/u32 fields.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Configure a 32-bit build: cmake -A Win32 (Visual Studio) or an x86 toolchain")
endif()
if(NOT MSVC)
    message(FATAL_ERROR "Only MSVC is set up for now")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(DECOMP ${CMAKE_SOURCE_DIR}/decomp)
set(PORT ${CMAKE_SOURCE_DIR}/port)
if(NOT EXISTS ${DECOMP}/src/main)
    message(FATAL_ERROR "The decompilation is missing: run git submodule update --init")
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

foreach(lang C CXX)
    set(CMAKE_${lang}_FLAGS_RELEASE "/O2 /Ob2 /DNDEBUG")
    # without /RTC1, whose checks stop at things the game's code does on purpose
    set(CMAKE_${lang}_FLAGS_DEBUG "/Od /Ob0")
endforeach()
set(CMAKE_ASM_MASM_FLAGS_RELEASE "")
set(CMAKE_EXE_LINKER_FLAGS_RELEASE "")
set(CMAKE_SHARED_LINKER_FLAGS_RELEASE "")
set(CMAKE_EXE_LINKER_FLAGS_DEBUG "")
set(CMAKE_SHARED_LINKER_FLAGS_DEBUG "")
# the ordinary C runtime in both: the debugging one is only on machines with Visual Studio
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)

# For finding reads and writes past the ends of the game's arrays: many were
# harmless with the PS1's memory layout. Configure with -DGAME_ASAN=ON.
option(GAME_ASAN "Build the game's code with AddressSanitizer" OFF)

add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/utf-8> $<$<COMPILE_LANGUAGE:C,CXX>:/Oy->)
# .pdb and .map files: not in Release, but AddressSanitizer's reports need them
set(SYMBOLS $<OR:$<CONFIG:Debug>,$<BOOL:${GAME_ASAN}>>)
add_compile_options($<$<AND:${SYMBOLS},$<COMPILE_LANGUAGE:C,CXX>>:/Zi>)
add_link_options($<${SYMBOLS}:/DEBUG> $<${SYMBOLS}:/MAP>)
# pointers below 2 GB: the game compares them as signed numbers in places
add_link_options(/INCREMENTAL:NO /OPT:REF $<IF:$<CONFIG:Debug>,/OPT:NOICF,/OPT:ICF> /LARGEADDRESSAWARE:NO)
add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)

# ---- psx.dll: the native PsyQ replacement and platform layer -------------
# Only spu.c (behind spu.h) and the frame layer of card.c are emulation.
add_library(psx SHARED
    ${PORT}/src/psx/platform.c
    ${PORT}/src/psx/libapi.c
    ${PORT}/src/psx/libetc.c
    ${PORT}/src/psx/libgpu.c
    ${PORT}/src/psx/libgs.c
    ${PORT}/src/psx/render.c
    ${PORT}/src/psx/render_soft.c
    ${PORT}/src/psx/render_d3d11.c
    ${PORT}/src/psx/shot.c
    ${PORT}/src/psx/trace.c
    ${PORT}/src/psx/nullread.c
    ${PORT}/src/psx/vsync.c
    ${PORT}/src/psx/gte.c
    ${PORT}/src/psx/exact.c
    ${PORT}/src/psx/move.c
    ${PORT}/src/psx/behind.c
    ${PORT}/src/psx/libgte.c
    ${PORT}/src/psx/cd.c
    ${PORT}/src/psx/disc.c
    ${PORT}/src/psx/mdec.c
    ${PORT}/src/psx/pad.c
    ${PORT}/src/psx/binds.c
    ${PORT}/src/psx/libsnd.c
    ${PORT}/src/psx/spu.c
    ${PORT}/src/psx/audio_out.c
    ${PORT}/src/psx/card.c
    ${PORT}/src/psx/libmcrd.c
    ${PORT}/src/psx/comb.c
    ${PORT}/src/psx/libc.c
)
target_compile_options(psx PRIVATE /W3 $<$<CONFIG:Release>:/GS->)
target_include_directories(psx PUBLIC ${PORT}/include)
target_compile_definitions(psx PRIVATE PSX_BUILDING_DLL PSX_BUILD="$<CONFIG>")
target_link_libraries(psx PRIVATE user32 gdi32 winmm xinput dbghelp d3d11 dxgi d3dcompiler dxguid psapi ole32 windowscodecs)

# ---- roguetrip.exe: the game ------------------------------------------------
# The decomp's sources as they are: PLATFORM_PC selects the PC paths,
# NON_MATCHING the C for the functions that are assembly on the PS1.
file(GLOB GAME_MAIN CONFIGURE_DEPENDS ${DECOMP}/src/main/*.cpp)
# the PS1 linker's constructor table, and the overlay address
list(REMOVE_ITEM GAME_MAIN ${DECOMP}/src/main/ctors.cpp ${DECOMP}/src/main/overlay.cpp)

set(OVERLAYS a51 airport dc fun ghost greek memc nuke park sanfran shell socal vegas)
set(GEN ${CMAKE_BINARY_DIR}/gen)
set(GAME_OVERLAYS)
set(OVERLAY_HEADERS)
foreach(ov ${OVERLAYS})
    list(APPEND GAME_OVERLAYS ${DECOMP}/src/${ov}/${ov}.cpp)
    list(APPEND OVERLAY_HEADERS ${GEN}/ov_${ov}.h)
endforeach()
add_custom_command(
    OUTPUT ${GEN}/overlay.stamp
    BYPRODUCTS ${GEN}/overlay_calls.asm ${GEN}/overlay_table.inc ${OVERLAY_HEADERS}
    COMMAND Python3::Interpreter ${PORT}/tools/gen_overlays.py ${DECOMP} ${GEN}
    COMMAND ${CMAKE_COMMAND} -E touch ${GEN}/overlay.stamp
    DEPENDS ${PORT}/tools/gen_overlays.py ${DECOMP}/src/main/overlay.h ${GAME_OVERLAYS}
    COMMENT "Giving the overlays' functions names of their own")
add_custom_target(overlay_names DEPENDS ${GEN}/overlay.stamp)

# the game's code
add_library(game OBJECT ${GAME_MAIN} ${GAME_OVERLAYS} ${PORT}/src/game/tween.cpp ${PORT}/src/game/upgraders.cpp
    ${PORT}/src/game/order.cpp)
add_dependencies(game overlay_names)
target_include_directories(game PRIVATE ${PORT}/include/game ${PORT}/include ${DECOMP}/include ${DECOMP}/src/main)
target_compile_definitions(game PRIVATE PLATFORM_PC NON_MATCHING main=game_main)
target_compile_options(game PRIVATE
    /FI${PORT}/include/rt_pc.h
    /permissive /Zc:strictStrings- /Zc:implicitNoexcept- /EHs-c- /GR- /GS- /GF- /Oi- /W3
    # the code mixes pointers and integers, and falls off the end of
    # functions whose callers ignore the result
    /we4700 /w14715 /w14716 /wd4244 /wd4311 /wd4312 /wd4302 /wd4018 /wd4146 /wd4101 /wd4102 /wd4305 /wd4309 /wd4838 /wd4554 /wd4390)
foreach(ov ${OVERLAYS})
    set_source_files_properties(${DECOMP}/src/${ov}/${ov}.cpp PROPERTIES
        COMPILE_OPTIONS "/FI${GEN}/ov_${ov}.h" OBJECT_DEPENDS ${GEN}/ov_${ov}.h)
endforeach()

add_executable(roguetrip WIN32
    ${PORT}/src/game/main.cpp
    ${PORT}/src/game/overlay_glue.cpp
    ${PORT}/src/game/sdk_names.cpp
    ${PORT}/src/game/model_file.cpp ${PORT}/src/game/stinger.cpp
    ${GEN}/overlay_calls.asm
    $<TARGET_OBJECTS:game>)
add_dependencies(roguetrip overlay_names)
target_include_directories(roguetrip PRIVATE ${GEN})
target_link_libraries(roguetrip PRIVATE psx)
set_target_properties(roguetrip PROPERTIES LINK_FLAGS "/ENTRY:mainCRTStartup /SAFESEH:NO")
set_target_properties(psx roguetrip PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT roguetrip)

# picks the video settings and the disc image, and starts the game
add_executable(launcher WIN32 ${PORT}/src/launcher/main.c ${PORT}/src/launcher/controls.c
    ${PORT}/src/launcher/update.c ${PORT}/src/psx/binds.c ${PORT}/src/psx/disc.c)
target_link_libraries(launcher PRIVATE comctl32 comdlg32 gdi32 shell32 user32 winhttp xinput)
target_compile_definitions(launcher PRIVATE _CRT_SECURE_NO_WARNINGS PORT_VERSION="${PORT_VERSION}"
    PORT_BUILD="$<CONFIG>")
set_target_properties(launcher PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# where the player puts the disc image (disc.c)
add_custom_command(TARGET launcher POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:launcher>/disk)

if(GAME_ASAN)
    target_compile_options(game PRIVATE /fsanitize=address /fsanitize-recover=address)
    target_link_options(roguetrip PRIVATE /WHOLEARCHIVE:clang_rt.asan_dynamic_runtime_thunk-i386.lib)
    target_link_libraries(roguetrip PRIVATE clang_rt.asan_dynamic-i386.lib)
endif()

# the .pdb is looked for next to the program, not where it was built
foreach(program psx roguetrip launcher)
    target_link_options(${program} PRIVATE $<${SYMBOLS}:/PDBALTPATH:${program}.pdb>)
endforeach()
