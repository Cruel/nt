if(NOT DEFINED PLAYER OR NOT EXISTS "${PLAYER}")
    message(FATAL_ERROR "PLAYER must name the built NovelTea player executable")
endif()
if(NOT DEFINED PACKAGE OR NOT EXISTS "${PACKAGE}")
    message(FATAL_ERROR "PACKAGE must name a generated NovelTea runtime package")
endif()
if(NOT DEFINED WORK_DIR OR WORK_DIR STREQUAL "")
    message(FATAL_ERROR "WORK_DIR must name the isolated player smoke directory")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}" "${WORK_DIR}/data")
file(COPY_FILE "${PACKAGE}" "${WORK_DIR}/game.ntpkg" ONLY_IF_DIFFERENT)
file(SHA256 "${WORK_DIR}/game.ntpkg" package_sha256)
file(WRITE "${WORK_DIR}/player.json"
    "{\"format\":\"noveltea.player-config\",\"formatVersion\":1,"
    "\"displayName\":\"NovelTea Player Smoke\","
    "\"applicationId\":\"org.noveltea.player-smoke\","
    "\"saveNamespace\":\"org.noveltea.player-smoke\","
    "\"versionName\":\"1.0.0\","
    "\"package\":{\"path\":\"game.ntpkg\",\"sha256\":\"${package_sha256}\"},\"capabilities\":[],"
    "\"display\":{\"referenceResolution\":{\"width\":1920,\"height\":1080},"
    "\"worldRasterPolicy\":\"capped\",\"barColor\":\"#000000\"},"
    "\"accessibility\":{\"uiScale\":{\"enabled\":true,\"minimum\":1,\"maximum\":2},"
    "\"textScale\":{\"enabled\":true,\"minimum\":1,\"maximum\":2}}}\n")

set(player_command "${PLAYER}" --player-config "${WORK_DIR}/player.json")
if(DEFINED XVFB_RUN AND NOT XVFB_RUN STREQUAL "" AND EXISTS "${XVFB_RUN}")
    list(PREPEND player_command "${XVFB_RUN}" -a)
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
        "XDG_DATA_HOME=${WORK_DIR}/data"
        "NOVELTEA_PLAYER_SMOKE_FRAMES=5"
        ${player_command}
    RESULT_VARIABLE player_result
    OUTPUT_VARIABLE player_stdout
    ERROR_VARIABLE player_stderr
    TIMEOUT 30
)
message("${player_stdout}${player_stderr}")
if(NOT player_result STREQUAL "0")
    message(FATAL_ERROR "NovelTea player runtime package smoke failed: ${player_result}")
endif()

# A fresh packaged player must initialize its own isolated persistence,
# rather than falling back to the legacy project-wide settings/save store.
set(profile_root "${WORK_DIR}/data/NovelTea/org.noveltea.player-smoke")
foreach(document IN ITEMS profiles.json profiles/default/settings.json profiles/default/profile.json)
    if(NOT EXISTS "${profile_root}/${document}")
        message(FATAL_ERROR "Packaged player did not initialize ${document}")
    endif()
    file(READ "${profile_root}/${document}" profile_document)
    string(JSON profile_version GET "${profile_document}" schemaVersion)
    if(NOT profile_version EQUAL 1)
        message(FATAL_ERROR "Unexpected profile storage version in ${document}: ${profile_version}")
    endif()
endforeach()
file(READ "${profile_root}/profiles.json" profile_registry)
string(JSON active_profile GET "${profile_registry}" activeProfileId)
if(NOT active_profile STREQUAL "default")
    message(FATAL_ERROR "First launch did not select the default Player Profile")
endif()
