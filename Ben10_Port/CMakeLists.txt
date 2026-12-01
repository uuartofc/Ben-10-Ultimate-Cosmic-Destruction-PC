cmake_minimum_required(VERSION 3.20)
project(Ben10Port LANGUAGES C CXX)

get_filename_component(PS3RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../ps3recomp" ABSOLUTE)
set(RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/recompiled" CACHE PATH "Ben 10 lifted PPU sources")
set(BEN10_EBOOT "${CMAKE_CURRENT_SOURCE_DIR}/../EBOOT.elf" CACHE FILEPATH "Decrypted Ben 10 PPU ELF")
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(SDK_TOOLS "${PS3RECOMP_DIR}/tools")
set(MATRIX_DIR "${CMAKE_CURRENT_BINARY_DIR}/matrix-spu")
set(MATRIX_LIFT "${MATRIX_DIR}/lifted/ben10_matrix_job/spu_recomp.c")
set(MATRIX_REGISTRATION "${MATRIX_DIR}/ben10_matrix_job_register.c")
if(WIN32 AND CMAKE_C_COMPILER_ID MATCHES "Clang|GNU" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64)$")
    set(MATRIX_AVX2_DIR "${MATRIX_DIR}/avx2")
    set(MATRIX_AVX2_LIFT "${MATRIX_AVX2_DIR}/spu_recomp.c")
    set(MATRIX_AVX2_REGISTRATION "${MATRIX_AVX2_DIR}/ben10_matrix_job_avx2_register.c")
    set(MATRIX_AVX2_ARGUMENTS --avx2-output "${MATRIX_AVX2_DIR}")
    set(MATRIX_AVX2_HEADER "${MATRIX_AVX2_DIR}/spu_recomp.h")
endif()

add_custom_command(
    OUTPUT "${MATRIX_LIFT}" "${MATRIX_REGISTRATION}" ${MATRIX_AVX2_LIFT} ${MATRIX_AVX2_REGISTRATION}
    BYPRODUCTS "${MATRIX_DIR}/lifted/ben10_matrix_job/spu_recomp.h" ${MATRIX_AVX2_HEADER}
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/spu/prepare_matrix_job.py"
            "${BEN10_EBOOT}" "${SDK_TOOLS}" "${MATRIX_DIR}" ${MATRIX_AVX2_ARGUMENTS}
    DEPENDS "${BEN10_EBOOT}" "${CMAKE_CURRENT_SOURCE_DIR}/spu/prepare_matrix_job.py"
            "${SDK_TOOLS}/elf_parser.py" "${SDK_TOOLS}/find_spu_functions.py"
            "${SDK_TOOLS}/wrap_spu_elf.py" "${SDK_TOOLS}/spu_lifter.py"
            "${SDK_TOOLS}/build_spu_workloads.py"
    COMMENT "Lifting Ben 10's matrix SPU workload"
    VERBATIM
)
add_custom_target(ben10_matrix_spu DEPENDS "${MATRIX_LIFT}" "${MATRIX_REGISTRATION}"
    ${MATRIX_AVX2_LIFT} ${MATRIX_AVX2_REGISTRATION})

add_subdirectory("${PS3RECOMP_DIR}/templates/project" runner)

option(BEN10_FMOD_BLOCKS "Build optional native FMOD audio blocks from the local PPU ELF" OFF)
if(BEN10_FMOD_BLOCKS AND WIN32 AND PS3RECOMP_HAS_MAVX2)
    set(FMOD_BLOCK_DIR "${CMAKE_CURRENT_BINARY_DIR}/fmod-blocks")
    set(FMOD_BLOCKS "${FMOD_BLOCK_DIR}/ben10_fmod_blocks.inc")
    set(FMOD_PREPARE "${CMAKE_CURRENT_SOURCE_DIR}/spu/prepare_fmod_blocks.py")
    add_custom_command(
        OUTPUT "${FMOD_BLOCKS}"
        COMMAND "${Python3_EXECUTABLE}" "${FMOD_PREPARE}" "${BEN10_EBOOT}" "${SDK_TOOLS}" "${FMOD_BLOCKS}"
        DEPENDS "${FMOD_PREPARE}" "${BEN10_EBOOT}"
                "${SDK_TOOLS}/find_spu_functions.py" "${SDK_TOOLS}/spu_disasm.py"
                "${SDK_TOOLS}/spu_lifter.py"
        VERBATIM
    )
    add_custom_target(ben10_fmod_blocks DEPENDS "${FMOD_BLOCKS}")
    add_dependencies(ps3recomp_runtime ben10_fmod_blocks)
    set_property(SOURCE "${PS3RECOMP_DIR}/runtime/spu/spu_interp_avx2.c"
        TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY INCLUDE_DIRECTORIES
        "${FMOD_BLOCK_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/spu")
    set_property(SOURCE "${PS3RECOMP_DIR}/runtime/spu/spu_interp_avx2.c"
        TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY COMPILE_DEFINITIONS
        BEN10_FMOD_BLOCKS BEN10_FMOD_ADPCM)
endif()

set(BEN10_BINK_ELF "" CACHE FILEPATH "Local Ben 10 Bink SPU ELF for optional AOT")
if(BEN10_BINK_ELF)
    set(BINK_DIR "${CMAKE_CURRENT_BINARY_DIR}/bink-spu")
    set(BINK_LIFT "${BINK_DIR}/ben10_bink/spu_recomp.c")
    set(BINK_REGISTRY "${BINK_DIR}/ben10_bink_register.c")
    add_custom_command(
        OUTPUT "${BINK_LIFT}" "${BINK_REGISTRY}"
        BYPRODUCTS "${BINK_DIR}/ben10_bink/spu_recomp.h"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/spu/prepare_bink_task.py"
                "${BEN10_BINK_ELF}" "${SDK_TOOLS}" "${BINK_DIR}"
        DEPENDS "${BEN10_BINK_ELF}" "${CMAKE_CURRENT_SOURCE_DIR}/spu/prepare_bink_task.py"
                "${SDK_TOOLS}/spu_lifter.py" "${SDK_TOOLS}/build_spu_workloads.py"
                "${SDK_TOOLS}/find_spu_functions.py"
        VERBATIM
    )
    add_custom_target(ben10_bink_spu DEPENDS "${BINK_LIFT}" "${BINK_REGISTRY}")
    add_dependencies(MyGameRecomp ben10_bink_spu)
    target_sources(MyGameRecomp PRIVATE "${BINK_LIFT}" "${BINK_REGISTRY}")
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/spu/ben10_job_queue.cpp"
        TARGET_DIRECTORY MyGameRecomp APPEND PROPERTY COMPILE_DEFINITIONS BEN10_HAS_BINK_AOT)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64)$")
        set_property(SOURCE "${BINK_LIFT}" TARGET_DIRECTORY MyGameRecomp
            APPEND PROPERTY COMPILE_OPTIONS -msse4.1)
    endif()
endif()
add_dependencies(MyGameRecomp ben10_matrix_spu)
set_source_files_properties("${PS3RECOMP_DIR}/templates/project/stubs.cpp"
    TARGET_DIRECTORY MyGameRecomp PROPERTIES HEADER_FILE_ONLY TRUE)
target_sources(MyGameRecomp PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/spu/ben10_job_queue.cpp"
    "${MATRIX_LIFT}"
    "${MATRIX_REGISTRATION}"
)
if(MATRIX_AVX2_LIFT)
    target_sources(MyGameRecomp PRIVATE "${MATRIX_AVX2_LIFT}" "${MATRIX_AVX2_REGISTRATION}")
    set_property(SOURCE "${MATRIX_AVX2_LIFT}" TARGET_DIRECTORY MyGameRecomp
        APPEND PROPERTY COMPILE_OPTIONS -mavx2 -ffp-contract=off)
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/spu/ben10_job_queue.cpp"
        TARGET_DIRECTORY MyGameRecomp APPEND PROPERTY COMPILE_DEFINITIONS BEN10_HAS_MATRIX_AVX2)
endif()

target_sources(MyGameRecomp PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/gameplay/ultimate_runtime.cpp")

set(BEN10_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" CACHE PATH "Ben 10 executable output")
option(USE_VIEWPORT "Test immediate viewport updates in the D3D12 backend" OFF)
option(USE_PSO_CACHE "Test the legacy triangle depth/stencil PSO cache" OFF)
set_property(SOURCE "${PS3RECOMP_DIR}/libs/video/rsx_d3d12_backend.c"
    TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY COMPILE_DEFINITIONS
    USE_VIEWPORT=$<BOOL:${USE_VIEWPORT}>
    USE_PSO_CACHE=$<BOOL:${USE_PSO_CACHE}>
)
set_target_properties(MyGameRecomp PROPERTIES
    OUTPUT_NAME Ben10Candidate
    RUNTIME_OUTPUT_DIRECTORY "${BEN10_RUNTIME_OUTPUT_DIRECTORY}"
)
if(MSVC)
    # The lifted Windows PPU executes nested guest calls on the native stack.
    target_link_options(MyGameRecomp PRIVATE /STACK:268435456)
endif()
if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # Optimize the VM accessors and HLE callers without rebuilding the much
    # larger generated PPU translation units with the same compiler flags.
    set_property(SOURCE
        "${PS3RECOMP_DIR}/runtime/ppu/ppu_loader.cpp"
        "${PS3RECOMP_DIR}/runtime/ppu/ppu_hle.cpp"
        "${PS3RECOMP_DIR}/runtime/ppu/ppu_sysprx.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/spu/ben10_job_queue.cpp"
        TARGET_DIRECTORY MyGameRecomp APPEND PROPERTY COMPILE_OPTIONS
        "$<$<CONFIG:Release>:/O1>")

    # These four chunks account for most of the game thread's CPU samples in
    # Paris. Optimize them without changing the rest of the generated build.
    foreach(chunk IN ITEMS 000 001 002 003)
        set_property(SOURCE "${RECOMP_DIR}/ppu_recomp_${chunk}.cpp"
            TARGET_DIRECTORY MyGameRecomp APPEND PROPERTY COMPILE_OPTIONS
            "$<$<CONFIG:Release>:/O1>")
    endforeach()
endif()
