cmake_minimum_required(VERSION 3.24)

if(NOT DEFINED BUILD_DIR OR NOT DEFINED PLATFORM_NAME)
    message(FATAL_ERROR "BUILD_DIR and PLATFORM_NAME are required")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/NovelTeaHostNarrativeSources.cmake")

string(TOLOWER "${PLATFORM_NAME}" platform_name)

set(compile_database "${BUILD_DIR}/compile_commands.json")
if(NOT EXISTS "${compile_database}")
    message(FATAL_ERROR "Missing compile database: ${compile_database}")
endif()

set(compile_databases "${compile_database}")
set(_cached_databases "${BUILD_DIR}/reports/local-dependency-databases.txt")
if(EXISTS "${_cached_databases}")
    file(STRINGS "${_cached_databases}" _dependency_databases)
    foreach(_database IN LISTS _dependency_databases)
        if(NOT EXISTS "${_database}")
            message(FATAL_ERROR "Missing shared dependency compile database: ${_database}")
        endif()
        list(APPEND compile_databases "${_database}")
    endforeach()
endif()
list(REMOVE_DUPLICATES compile_databases)

set(required_source_fragments
    "/_deps/bgfx.cmake-src/bx/"
    "/_deps/bgfx.cmake-src/bimg/"
    "/_deps/bgfx.cmake-src/bgfx/src/"
    "/_deps/harfbuzz-src/"
    "/_deps/libwebm-src/"
    "/_deps/imgui-src/"
    "/_deps/rmlui-src/"
    "/_deps/rmlui_bgfx-src/"
    "/_deps/twink-src/")

set(found_dependency_commands 0)
set(found_first_party_commands 0)
set(found_rmlui_commands 0)
set(found_twink_components "")
if(platform_name STREQUAL "windows")
    set(required_compiler_flags
        "/GR-"
        "/EHs-c-"
        "/Zc:__cplusplus"
        "/Zc:preprocessor")
    set(required_policy_include "/FI")
else()
    set(required_compiler_flags "-fno-exceptions" "-fno-rtti")
    set(required_policy_include "-include")
endif()

foreach(database IN LISTS compile_databases)
    file(READ "${database}" commands)
    string(JSON command_count LENGTH "${commands}")
    if(command_count EQUAL 0)
        continue()
    endif()
    math(EXPR last_command "${command_count} - 1")
foreach(index RANGE 0 ${last_command})
    # Parse one record from the large database, then inspect its small fields.
    string(JSON record GET "${commands}" ${index})
    string(JSON source GET "${record}" file)
    if(NOT source MATCHES "\\.(cc|cpp|cxx|C)$")
        continue()
    endif()

    set(is_first_party FALSE)
    foreach(fragment IN ITEMS "/engine/" "/apps/" "/tools/" "/tests/")
        string(FIND "${source}" "${fragment}" fragment_position)
        if(NOT fragment_position EQUAL -1 AND NOT source MATCHES "/_deps/")
            set(is_first_party TRUE)
            break()
        endif()
    endforeach()

    string(JSON command GET "${record}" command)
    string(JSON output GET "${record}" output)

    # The exception-enabled authoring implementation has a private namespace;
    # every other consumer must share the nonthrowing runtime configuration.
    if(command MATCHES "[/-]Djsoncons=noveltea_authoring_jsoncons")
        if(command MATCHES "[/-]DJSONCONS_NO_EXCEPTIONS" OR
           NOT source MATCHES "/tools/project_authoring/|/cmake/jsoncons_authoring_mode_probe\\.cpp$" OR
           NOT output MATCHES "CMakeFiles[/\\\\](noveltea_project_authoring_(contracts|yaml|session)|noveltea-authoring-node|noveltea-(schema|flow|flow-session|dialogue-scene|yaml|room-session|room-map|project-session|semantic-graph|character-archetype|asset-animation|material|interactable-inventory|verb-interaction|test|localization|layout|jsoncons-mode)-certify)\\.dir[/\\\\]")
            message(FATAL_ERROR "Conflicting or leaked private authoring jsoncons configuration: ${source}")
        endif()
    elseif(command MATCHES "noveltea_jsoncons-src[/\\\\]include" AND
           NOT command MATCHES "[/-]DJSONCONS_NO_EXCEPTIONS=1")
        message(FATAL_ERROR "Unconfigured jsoncons consumer: ${source}")
    endif()

    # Host compiler/schema tooling and the PE resource/platform-publication
    # host-tool certifications (including Android Gradle/APK fixtures) are
    # isolated from players and use the host exception/RTTI model. Narrative
    # sources are exempt only when compiled into their host-only CLI target.
    # Focused preparation's JSON/source-staging witness is also host compiler
    # tooling; the separate engine/windowless witness remains under runtime policy.
    # The graphics-free render transport witness exercises the host CLI's
    # exception-based process/IPC error contract, not the shipped engine.
    noveltea_is_host_narrative_source("${source}" host_narrative_source)
    if(source MATCHES "/tools/(editor_tool|project_authoring)/" OR
       (host_narrative_source AND output MATCHES "CMakeFiles[/\\]noveltea_narrative\\.dir[/\\]") OR
       output MATCHES "CMakeFiles[/\\]noveltea-cli-(windows-pe|platform-publication|macos-export|android-export)-certify\\.dir[/\\]" OR
       (source MATCHES "/tests/tooling/focused_preview_preparation_tests\\.cpp$" AND
        output MATCHES "CMakeFiles[/\\]noveltea-focused-preparation-certify\\.dir[/\\]") OR
       (source MATCHES "/tests/tooling/native_cli_render_transport_tests\\.cpp$" AND
        output MATCHES "CMakeFiles[/\\]noveltea-cli-render-transport-certify\\.dir[/\\]"))
        set(is_first_party FALSE)
    endif()
    if(is_first_party)
        if(NOT command MATCHES "[/-]DJSONCONS_NO_EXCEPTIONS=1")
            message(FATAL_ERROR "First-party compile command lacks JSONCONS_NO_EXCEPTIONS=1: ${source}")
        endif()
        math(EXPR found_first_party_commands "${found_first_party_commands} + 1")
        foreach(required IN LISTS required_compiler_flags)
            string(FIND " ${command} " " ${required} " flag_position)
            if(flag_position EQUAL -1)
                message(FATAL_ERROR "First-party compile command lacks ${required}: ${source}")
            endif()
        endforeach()
        if(NOT command MATCHES "${required_policy_include}[^ ]*compiler_policy\\.hpp")
            message(FATAL_ERROR "First-party compile command lacks forced compiler_policy.hpp: ${source}")
        endif()
    endif()

    # bgfx/bimg host tools share sources with shipped runtime targets. Exclude host-only tool
    # compilations by both source location and generated target output so a source such as
    # bgfx/src/shader.cpp remains audited when compiled into bgfx but not when reused by shaderc.
    if(source MATCHES "/_deps/bgfx\\.cmake-src/(bgfx|bimg)/tools/" OR
       output MATCHES "CMakeFiles[/\\\\](shaderc|noveltea_bgfx_shaderc_embedded)\\.dir[/\\\\]")
        continue()
    endif()

    set(is_required FALSE)
    if(output MATCHES "CMakeFiles[/\\\\](ozz_base|ozz_animation|ozz_offline)\\.dir[/\\\\]")
        set(is_required TRUE)
        if(NOT command MATCHES "${required_policy_include}[^ ]*compiler_policy\\.hpp")
            message(FATAL_ERROR "Ozz compile command lacks forced compiler_policy.hpp: ${source}")
        endif()
    endif()
    # Match the actual component object target, also when FetchContent uses a
    # developer-provided source override outside the conventional _deps path.
    if(output MATCHES "CMakeFiles[/\\\\](twink_math|twink_evaluation|twink)\\.dir[/\\\\]")
        list(APPEND found_twink_components "${CMAKE_MATCH_1}")
        set(is_required TRUE)
        if(NOT command MATCHES "${required_policy_include}[^ ]*compiler_policy\\.hpp")
            message(FATAL_ERROR "Twink compile command lacks forced compiler_policy.hpp: ${source}")
        endif()
    endif()
    foreach(fragment IN LISTS required_source_fragments)
        string(FIND "${source}" "${fragment}" fragment_position)
        if(NOT fragment_position EQUAL -1)
            set(is_required TRUE)
            break()
        endif()
    endforeach()
    if(NOT is_required)
        continue()
    endif()

    math(EXPR found_dependency_commands "${found_dependency_commands} + 1")
    if(source MATCHES "/_deps/rmlui-src/")
        math(EXPR found_rmlui_commands "${found_rmlui_commands} + 1")
    endif()
    foreach(required IN LISTS required_compiler_flags)
        string(FIND " ${command} " " ${required} " flag_position)
        if(flag_position EQUAL -1)
            message(FATAL_ERROR "Dependency compile command lacks ${required}: ${source}")
        endif()
    endforeach()
    if(platform_name STREQUAL "darwin" AND command MATCHES "(^| )-ObjC\\+\\+($| )")
        string(FIND " ${command} " " -fno-objc-exceptions " objc_exceptions_position)
        if(objc_exceptions_position EQUAL -1)
            message(FATAL_ERROR
                "Objective-C++ dependency compile command lacks -fno-objc-exceptions: ${source}")
        endif()
    endif()
    if(source MATCHES "/_deps/rmlui(_bgfx)?-src/")
        if(NOT command MATCHES "[/-]DRMLUI_CUSTOM_RTTI")
            message(FATAL_ERROR "RmlUi compile command lacks RMLUI_CUSTOM_RTTI: ${source}")
        endif()
        if(NOT command MATCHES "[/-]DITLIB_FLAT_MAP_NO_THROW")
            message(FATAL_ERROR "RmlUi compile command lacks ITLIB_FLAT_MAP_NO_THROW: ${source}")
        endif()
    endif()
endforeach()
endforeach()

if(found_dependency_commands EQUAL 0)
    message(FATAL_ERROR "No source-built C++ dependency commands were found")
endif()
if(found_first_party_commands EQUAL 0)
    message(FATAL_ERROR "No first-party C++ compile commands were found")
endif()
if(found_rmlui_commands EQUAL 0)
    message(FATAL_ERROR
        "No fetched RmlUi C++ compile commands were found; all production platforms must build "
        "the pinned patched source instead of consuming an unverified binary package")
endif()
foreach(component IN ITEMS twink_math twink_evaluation twink)
    if(NOT component IN_LIST found_twink_components)
        message(FATAL_ERROR "No compile commands for Twink component ${component}")
    endif()
endforeach()

if(platform_name STREQUAL "linux")
    set(link_file "${BUILD_DIR}/apps/player/CMakeFiles/noveltea-player.dir/link.txt")
    if(EXISTS "${link_file}")
        file(READ "${link_file}" link_command)
    elseif(EXISTS "${BUILD_DIR}/build.ninja")
        file(STRINGS "${BUILD_DIR}/build.ninja" player_link_statements
            REGEX "^build apps/player/noveltea-player:")
        list(LENGTH player_link_statements player_link_statement_count)
        if(NOT player_link_statement_count EQUAL 1)
            message(FATAL_ERROR
                "Expected one Linux player link statement in ${BUILD_DIR}/build.ninja, "
                "found ${player_link_statement_count}")
        endif()
        list(GET player_link_statements 0 link_command)
    else()
        message(FATAL_ERROR
            "Could not inspect the Linux player link graph: neither ${link_file} nor "
            "${BUILD_DIR}/build.ninja exists")
    endif()
    if(link_command MATCHES "vcpkg_installed/x64-linux/")
        message(FATAL_ERROR "Runtime link graph contains an ordinary x64-linux vcpkg archive")
    endif()
    # The host-authoring Release preset has its own vcpkg feature closure,
    # but uses the same runtime compiler policy as the standard Linux triplet.
    # Require the configured policy triplet, not merely an arbitrary Linux ABI.
    set(policy_triplet "x64-linux-noveltea")
    if(EXISTS "${BUILD_DIR}/CMakeCache.txt")
        file(STRINGS "${BUILD_DIR}/CMakeCache.txt" configured_triplet
            REGEX "^VCPKG_TARGET_TRIPLET:[^=]+=")
        if(configured_triplet)
            string(REGEX REPLACE "^[^=]+=" "" policy_triplet "${configured_triplet}")
        endif()
    endif()
    if(NOT policy_triplet MATCHES "^x64-linux(-authoring)?-noveltea$")
        message(FATAL_ERROR "Unsupported Linux runtime policy triplet: ${policy_triplet}")
    endif()
    if(NOT link_command MATCHES "vcpkg_installed/${policy_triplet}/")
        message(FATAL_ERROR "Runtime link graph does not contain the NovelTea policy triplet")
    endif()
    if(link_command MATCHES "vcpkg_installed/[^ ]*/[^ ]*rmlui")
        message(FATAL_ERROR "Runtime link graph contains a vcpkg RmlUi archive")
    endif()
    foreach(_rmlui_archive IN ITEMS librmlui.a librmlui_lua.a)
        if(NOT link_command MATCHES "${_rmlui_archive}")
            message(FATAL_ERROR
                "Runtime link graph does not contain fetched RmlUi archive ${_rmlui_archive}")
        endif()
    endforeach()
    if(DEVTOOLS_ENABLED)
        if(NOT link_command MATCHES "librmlui_debugger.a")
            message(FATAL_ERROR
                "Devtools-enabled runtime link graph does not contain fetched RmlUi debugger archive")
        endif()
    elseif(link_command MATCHES "librmlui_debugger.a")
        message(FATAL_ERROR
            "Devtools-disabled runtime link graph contains fetched RmlUi debugger archive")
    endif()
endif()

message(STATUS
    "Verified ${found_first_party_commands} first-party, ${found_dependency_commands} dependency, "
    "and ${found_rmlui_commands} fetched RmlUi C++ compile commands for ${platform_name}")
