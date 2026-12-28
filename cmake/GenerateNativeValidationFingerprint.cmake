# Generate the deterministic native validation semantic fingerprint at build time
# so editing engine/tool C++ files does not force a CMake reconfigure.
foreach(_required IN ITEMS
    AUTHORING_SOURCE_DIR
    REPO_ROOT
    CONTRACTS_JSON
    MATERIAL_REGISTRY
    SYSTEM_NAME
    SYSTEM_PROCESSOR
    OUTPUT_HEADER)
    if(NOT DEFINED ${_required})
        message(FATAL_ERROR "${_required} is required")
    endif()
endforeach()

file(GLOB NOVELTEA_NATIVE_VALIDATION_SOURCES
    "${AUTHORING_SOURCE_DIR}/*.cpp"
    "${AUTHORING_SOURCE_DIR}/*.hpp")
list(FILTER NOVELTEA_NATIVE_VALIDATION_SOURCES EXCLUDE REGEX "(_certify|authoring_node_addon)\\.cpp$")

file(REAL_PATH "${REPO_ROOT}/VERSION" _noveltea_repository_version)
list(APPEND NOVELTEA_NATIVE_VALIDATION_SOURCES
    "${CONTRACTS_JSON}"
    "${MATERIAL_REGISTRY}"
    "${_noveltea_repository_version}")

file(GLOB_RECURSE _ledger_native_inputs
    "${REPO_ROOT}/engine/src/*.cpp"
    "${REPO_ROOT}/engine/include/*.hpp")
file(GLOB _ledger_tool_inputs
    "${REPO_ROOT}/tools/editor_tool/*.cpp"
    "${REPO_ROOT}/tools/editor_tool/*.hpp"
    "${REPO_ROOT}/cmake/*.cmake")
file(GLOB _ledger_embedded_shader_inputs
    "${REPO_ROOT}/engine/shaders/bgfx/*.sc"
    "${REPO_ROOT}/engine/shaders/bgfx/*.sh")
foreach(input IN LISTS _ledger_native_inputs _ledger_tool_inputs _ledger_embedded_shader_inputs)
    file(REAL_PATH "${input}" canonical_input)
    list(APPEND NOVELTEA_NATIVE_VALIDATION_SOURCES "${canonical_input}")
endforeach()

list(REMOVE_DUPLICATES NOVELTEA_NATIVE_VALIDATION_SOURCES)
list(SORT NOVELTEA_NATIVE_VALIDATION_SOURCES)

# Normalize host processor aliases (e.g. MSVC AMD64 vs MinGW x86_64) and omit
# compiler ID/version so the production CLI and Electron addon share saved
# validation evidence even when built with distinct ABI-floor toolchains.
string(TOLOWER "${SYSTEM_PROCESSOR}" _noveltea_validation_arch)
if(_noveltea_validation_arch STREQUAL "amd64")
    set(_noveltea_validation_arch "x86_64")
elseif(_noveltea_validation_arch STREQUAL "aarch64")
    set(_noveltea_validation_arch "arm64")
endif()

set(NOVELTEA_NATIVE_VALIDATION_SOURCE_IDENTITIES
    "${SYSTEM_NAME};${_noveltea_validation_arch};")
foreach(input IN LISTS NOVELTEA_NATIVE_VALIDATION_SOURCES)
    file(SHA256 "${input}" digest)
    if(input STREQUAL "${CONTRACTS_JSON}")
        set(relative_input "generated/contracts.json")
    else()
        file(RELATIVE_PATH relative_input "${AUTHORING_SOURCE_DIR}" "${input}")
    endif()
    string(APPEND NOVELTEA_NATIVE_VALIDATION_SOURCE_IDENTITIES "${relative_input}:${digest};")
endforeach()

foreach(input IN ITEMS "vcpkg.json" "vcpkg-configuration.json" "CMakePresets.json")
    file(SHA256 "${REPO_ROOT}/${input}" digest)
    string(APPEND NOVELTEA_NATIVE_VALIDATION_SOURCE_IDENTITIES "${input}:${digest};")
endforeach()

string(SHA256 NOVELTEA_NATIVE_VALIDATION_FINGERPRINT "${NOVELTEA_NATIVE_VALIDATION_SOURCE_IDENTITIES}")

set(contents
    "#pragma once\n#define NOVELTEA_NATIVE_VALIDATION_FINGERPRINT \"${NOVELTEA_NATIVE_VALIDATION_FINGERPRINT}\"\n")

get_filename_component(output_directory "${OUTPUT_HEADER}" DIRECTORY)
file(MAKE_DIRECTORY "${output_directory}")
set(temp_header "${OUTPUT_HEADER}.tmp")
file(WRITE "${temp_header}" "${contents}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${temp_header}" "${OUTPUT_HEADER}"
    RESULT_VARIABLE write_status)
file(REMOVE "${temp_header}")
if(NOT write_status EQUAL 0)
    message(FATAL_ERROR "Cannot update native validation fingerprint header")
endif()
