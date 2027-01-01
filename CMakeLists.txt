cmake_minimum_required(VERSION 3.16)

if(NINTENDO_3DS)
    project(kotor3ds LANGUAGES C CXX ASM)
else()
    project(kotor3ds LANGUAGES C CXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Shared portable Odyssey library (compiles on both Host PC and ARMv6K New 3DS)
add_library(odyssey_core STATIC
    src/core/binary_reader.cpp
    src/core/archive.cpp
    src/core/tpc.cpp
    src/core/mdl.cpp
    src/core/cooked.cpp
    src/core/gff.cpp
    src/core/walkmesh.cpp
    src/core/twoda.cpp
    src/core/tlk.cpp
    src/core/entities.cpp
)

target_include_directories(odyssey_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(NINTENDO_3DS)
    target_compile_options(odyssey_core PRIVATE
        -O2 -Wall -Wextra -Wno-unused-parameter -ffast-math
    )

    # Assemble PICA200 vertex shader (.v.pica -> .shbin) and embed symbol table
    ctr_add_shader_library(odyssey_shbin
        src/3ds/shaders/odyssey.v.pica
    )
    dkp_add_embedded_binary_library(odyssey_shaders odyssey_shbin)

    add_executable(kotor3ds
        src/3ds/main_3ds.cpp
        src/3ds/renderer_3ds.cpp
        src/3ds/hud_3ds.cpp
    )

    target_compile_options(kotor3ds PRIVATE
        -O2 -Wall -Wextra -Wno-unused-parameter -ffast-math
    )

    target_link_libraries(kotor3ds PRIVATE
        odyssey_core
        odyssey_shaders
        citro2d
        citro3d
        ctru
        m
    )

    ctr_generate_smdh(
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/kotor3ds.smdh"
        NAME "KotOR N3DS (Odyssey)"
        DESCRIPTION "Knights of the Old Republic Hybrid Engine Port"
        AUTHOR "kotor3ds contributors"
    )

    set(KOTOR3DS_ROMFS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/romfs")
    if(EXISTS "${KOTOR3DS_ROMFS_DIR}")
        ctr_create_3dsx(kotor3ds
            SMDH "${CMAKE_CURRENT_BINARY_DIR}/kotor3ds.smdh"
            ROMFS "${KOTOR3DS_ROMFS_DIR}"
        )
    else()
        ctr_create_3dsx(kotor3ds
            SMDH "${CMAKE_CURRENT_BINARY_DIR}/kotor3ds.smdh"
        )
    endif()
else()
    target_compile_options(odyssey_core PRIVATE
        -O2 -Wall -Wextra -Wpedantic
    )

    # Host CLI asset extractor & PICA200 cooker
    add_executable(kotor3ds_cook
        src/tools/kotor3ds_cook.cpp
    )
    target_compile_options(kotor3ds_cook PRIVATE -O2 -Wall -Wextra)
    target_link_libraries(kotor3ds_cook PRIVATE odyssey_core)

    # Unit & integration test suite
    enable_testing()
    add_executable(test_odyssey_pipeline
        tests/test_odyssey_pipeline.cpp
    )
    target_compile_options(test_odyssey_pipeline PRIVATE -O2 -Wall -Wextra)
    target_link_libraries(test_odyssey_pipeline PRIVATE odyssey_core)
    add_test(NAME OdysseyPipelineTests COMMAND test_odyssey_pipeline)
endif()
