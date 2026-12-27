if(NOVELTEA_ENABLE_EDITOR_VIEWPORT AND
   CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$")
    message(FATAL_ERROR "Release player builds must disable NOVELTEA_ENABLE_EDITOR_VIEWPORT")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Android")
    add_library(noveltea-player SHARED main.cpp)
elseif(WIN32)
    add_executable(noveltea-player WIN32 main.cpp)
else()
    add_executable(noveltea-player main.cpp)
endif()

target_link_libraries(noveltea-player PRIVATE
    noveltea_engine
    SDL3::SDL3
)
noveltea_attach_runtime_assets(noveltea-player)
target_compile_definitions(noveltea-player PRIVATE NOVELTEA_PLAYER_BUILD=1)
if(MSVC)
    # Release templates publish a build-matched PDB alongside the player archive.
    # Keep optimizations while asking MSVC/link.exe to retain program-database symbols.
    target_compile_options(noveltea-player PRIVATE "$<$<CONFIG:Release>:/Zi>")
    target_link_options(noveltea-player PRIVATE "$<$<CONFIG:Release>:/DEBUG>")
    set_target_properties(noveltea-player PROPERTIES
        PDB_NAME "noveltea-player"
        PDB_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    )
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Android")
    target_link_options(noveltea-player PRIVATE
        "LINKER:-z,max-page-size=16384"
    )
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Keep the packaged player dependency closure independent of distro linker defaults.
    # Debian/Ubuntu GCC enables --as-needed by default, while RHEL-family GCC does not.
    target_link_options(noveltea-player PRIVATE "LINKER:--as-needed")
endif()
if(EMSCRIPTEN)
    set(NOVELTEA_PLAYER_BUILD_ASSETS "${CMAKE_BINARY_DIR}/runtime-assets")
    set(NOVELTEA_PLAYER_RUNTIME_ASSET_STAMP
        "${CMAKE_BINARY_DIR}/generated-assets/runtime-assets.stamp")
    set_target_properties(noveltea-player PROPERTIES OUTPUT_NAME "player" SUFFIX ".html")
    target_link_options(noveltea-player PRIVATE
        -sUSE_WEBGL2=1
        -sALLOW_MEMORY_GROWTH=1
        # Runtime replacement and LayoutSurface rendering can synchronously traverse presentation,
        # Layout, RmlUi, FreeType/HarfBuzz, Lua, and asset paths. Keep 1 MiB of stack headroom
        # above Emscripten's 64 KiB default.
        -sSTACK_SIZE=1048576
        -sEXIT_RUNTIME=0
        -sFORCE_FILESYSTEM=1
        -sEXPORTED_FUNCTIONS=['_main','_noveltea_player_resize','_noveltea_player_backbuffer_width','_noveltea_player_backbuffer_height','_noveltea_player_prepare_package','_noveltea_player_commit_package','_noveltea_player_retained_package_bytes']
        -sEXPORTED_RUNTIME_METHODS=['FS','addRunDependency','removeRunDependency']
        -lidbfs.js
        "SHELL:--shell-file ${CMAKE_SOURCE_DIR}/web/player_shell.html"
        "SHELL:--pre-js ${CMAKE_SOURCE_DIR}/web/player_bootstrap.js"
        "SHELL:--pre-js ${CMAKE_SOURCE_DIR}/web/player_pre.js"
        "SHELL:--js-library ${CMAKE_SOURCE_DIR}/web/player_bridge.js"
        "SHELL:--js-library ${CMAKE_SOURCE_DIR}/web/persistent_fs.js"
        "SHELL:--preload-file ${NOVELTEA_PLAYER_BUILD_ASSETS}@/assets"
    )
    if(NOVELTEA_ENABLE_WEB_STACK_OVERFLOW_CHECK)
        target_link_options(noveltea-player PRIVATE -sSTACK_OVERFLOW_CHECK=2)
    endif()
    if(NOVELTEA_ENABLE_THREADS)
        target_link_options(noveltea-player PRIVATE
            "SHELL:--pre-js ${CMAKE_SOURCE_DIR}/web/threading_pre.js"
        )
        set_property(TARGET noveltea-player APPEND PROPERTY LINK_DEPENDS
            "${CMAKE_SOURCE_DIR}/web/threading_pre.js")
    endif()
    set_property(TARGET noveltea-player APPEND PROPERTY LINK_DEPENDS
        "${CMAKE_SOURCE_DIR}/web/player_shell.html;${CMAKE_SOURCE_DIR}/web/player_bootstrap.js;${CMAKE_SOURCE_DIR}/web/player_pre.js;${CMAKE_SOURCE_DIR}/web/player_bridge.js;${CMAKE_SOURCE_DIR}/web/persistent_fs.js;${NOVELTEA_PLAYER_RUNTIME_ASSET_STAMP}")
    if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo" OR CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
        set(NOVELTEA_PLAYER_DWARF_SYMBOLS
            "${CMAKE_CURRENT_BINARY_DIR}/player.wasm.debug.wasm")
        target_link_options(noveltea-player PRIVATE
            "SHELL:-gseparate-dwarf=${NOVELTEA_PLAYER_DWARF_SYMBOLS}"
        )

        # Emscripten's -gseparate-dwarf implies debug level 3, which leaves the
        # WebAssembly name section in the distributable binary even after DWARF
        # is moved aside. For NovelTea this section is tens of MiB of C++ symbol
        # names and is not needed at runtime. Keep the separate DWARF artifact,
        # but remove only the name section from the shipped player.
        get_filename_component(NOVELTEA_EMSCRIPTEN_DRIVER_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
        get_filename_component(NOVELTEA_EMSCRIPTEN_UPSTREAM_DIR "${NOVELTEA_EMSCRIPTEN_DRIVER_DIR}" DIRECTORY)
        find_program(NOVELTEA_WASM_OBJCOPY
            NAMES llvm-objcopy
            HINTS
                "$ENV{EMSDK}/upstream/bin"
                "${NOVELTEA_EMSCRIPTEN_UPSTREAM_DIR}/bin"
            REQUIRED
        )
        add_custom_command(TARGET noveltea-player POST_BUILD
            COMMAND "${NOVELTEA_WASM_OBJCOPY}"
                --remove-section=name
                "$<TARGET_FILE_DIR:noveltea-player>/player.wasm"
                "$<TARGET_FILE_DIR:noveltea-player>/player.wasm.stripped"
            COMMAND "${CMAKE_COMMAND}" -E rename
                "$<TARGET_FILE_DIR:noveltea-player>/player.wasm.stripped"
                "$<TARGET_FILE_DIR:noveltea-player>/player.wasm"
            VERBATIM
        )
    endif()
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(noveltea-player PRIVATE -Wall -Wextra -Wpedantic)
endif()
noveltea_apply_runtime_compiler_policy(noveltea-player)
noveltea_apply_policy_warnings(noveltea-player)

set(NOVELTEA_PLAYER_BUILD_CONFIGURATION "$<CONFIG>")
set(NOVELTEA_PLAYER_BUILD_FLAVOR "$<IF:$<CONFIG:Debug>,debug,release>")
set(NOVELTEA_PLAYER_BUILD_ID "${NOVELTEA_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}-${NOVELTEA_PLAYER_BUILD_CONFIGURATION}")
set(NOVELTEA_PLAYER_BUILD_METADATA "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/player-build.json")
file(GENERATE OUTPUT "${NOVELTEA_PLAYER_BUILD_METADATA}" CONTENT
"{\n  \"format\": \"noveltea.player-template-build\",\n  \"formatVersion\": 1,\n  \"engineVersion\": \"${NOVELTEA_VERSION}\",\n  \"buildId\": \"${NOVELTEA_PLAYER_BUILD_ID}\",\n  \"buildFlavor\": \"${NOVELTEA_PLAYER_BUILD_FLAVOR}\"\n}\n")
add_custom_command(TARGET noveltea-player POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${NOVELTEA_PLAYER_BUILD_METADATA}"
        "$<TARGET_FILE_DIR:noveltea-player>/player-build.json")
