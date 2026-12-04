include("${CMAKE_CURRENT_LIST_DIR}/NovelTeaShaders.cmake")

# Copy only programs declared by the selected manifest. In particular a
# previously editor-enabled source tree cannot contaminate player staging.
function(noveltea_stage_shader_programs source destination)
    noveltea_collect_shader_outputs(VARIANTS ${NOVELTEA_SHADER_VARIANTS}
        OUTPUT_ROOT "${source}" OUT_VAR _programs)
    file(REMOVE_RECURSE "${destination}/shaders")
    foreach(_program IN LISTS _programs)
        file(RELATIVE_PATH _relative "${source}" "${_program}")
        get_filename_component(_directory "${destination}/${_relative}" DIRECTORY)
        file(MAKE_DIRECTORY "${_directory}")
        file(COPY_FILE "${_program}" "${destination}/${_relative}")
    endforeach()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    noveltea_stage_shader_programs("${NOVELTEA_SHADER_ASSET_SOURCE}" "${NOVELTEA_SHADER_ASSET_DESTINATION}")
endif()
