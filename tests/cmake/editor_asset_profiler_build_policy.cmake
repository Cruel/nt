if(NOT DEFINED BINARY_DIR OR NOT DEFINED EXPECTED_ENABLED)
    message(FATAL_ERROR "BINARY_DIR and EXPECTED_ENABLED are required")
endif()

if(EXPECTED_ENABLED)
    set(expected_numeric 1)
    set(expected_cache_value ON)
else()
    set(expected_numeric 0)
    set(expected_cache_value OFF)
endif()

file(READ "${BINARY_DIR}/CMakeCache.txt" cache_text)
if(NOT cache_text MATCHES
        "NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER:BOOL=${expected_cache_value}([\n\r]|$)")
    message(FATAL_ERROR
        "Configured profiler option does not match expected value ${expected_cache_value}")
endif()

file(READ "${BINARY_DIR}/compile_commands.json" compile_commands_json)

string(REGEX MATCHALL "\"file\": \"[^\"]*/engine/src/core/editor_asset_profiler_service\\.cpp\""
    profiler_source_matches "${compile_commands_json}")
list(LENGTH profiler_source_matches profiler_source_count)

string(REGEX MATCHALL "\"file\": \"[^\"]*/engine/src/core/editor_asset_profiler_json\\.cpp\""
    profiler_json_matches "${compile_commands_json}")
list(LENGTH profiler_json_matches profiler_json_source_count)

string(REGEX MATCHALL
    "\"file\": \"[^\"]*/engine/src/render/bgfx/editor_asset_profiler_renderer_memory\\.cpp\""
    renderer_adapter_matches "${compile_commands_json}")
list(LENGTH renderer_adapter_matches renderer_adapter_source_count)

set(engine_definition_verified FALSE)
string(FIND "${compile_commands_json}" "/engine/src/engine.cpp\"" engine_file_pos)
if(NOT engine_file_pos EQUAL -1)
    string(SUBSTRING "${compile_commands_json}" 0 ${engine_file_pos} prefix_text)
    string(FIND "${prefix_text}" "{" entry_start REVERSE)
    string(SUBSTRING "${compile_commands_json}" ${entry_start} -1 tail_text)
    string(FIND "${tail_text}" "}" entry_end)
    math(EXPR entry_len "${entry_end} + 1")
    string(SUBSTRING "${tail_text}" 0 ${entry_len} engine_entry_json)
    string(JSON source_file GET "${engine_entry_json}" file)
    string(JSON command GET "${engine_entry_json}" command)
    if(source_file MATCHES "/engine/src/engine\\.cpp$")
        if(NOT command MATCHES
                "NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER=${expected_numeric}([ \"]|$)")
            message(FATAL_ERROR
                "noveltea_engine does not compile with numeric profiler definition ${expected_numeric}")
        endif()
        set(engine_definition_verified TRUE)
    endif()
endif()

if(NOT engine_definition_verified)
    message(FATAL_ERROR "Could not find engine/src/engine.cpp in compile_commands.json")
endif()
if(EXPECTED_ENABLED)
    if(NOT profiler_source_count EQUAL 1)
        message(FATAL_ERROR
            "Profiler-enabled build must compile editor_asset_profiler_service.cpp exactly once")
    endif()
    if(NOT profiler_json_source_count EQUAL 1)
        message(FATAL_ERROR
            "Profiler-enabled build must compile editor_asset_profiler_json.cpp exactly once")
    endif()
    if(NOT renderer_adapter_source_count EQUAL 1)
        message(FATAL_ERROR
            "Profiler-enabled build must compile the renderer-memory adapter exactly once")
    endif()
elseif(NOT profiler_source_count EQUAL 0)
    message(FATAL_ERROR
        "Profiler-disabled build must not compile editor_asset_profiler_service.cpp")
elseif(NOT profiler_json_source_count EQUAL 0)
    message(FATAL_ERROR
        "Profiler-disabled build must not compile editor_asset_profiler_json.cpp")
elseif(NOT renderer_adapter_source_count EQUAL 0)
    message(FATAL_ERROR
        "Profiler-disabled build must not compile the renderer-memory adapter")
endif()

message(STATUS
    "Editor asset profiler build isolation verified (${expected_cache_value}, definition=${expected_numeric})")
