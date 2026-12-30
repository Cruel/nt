include(FetchContent)

# Pure C Unicode case-folding and normalization library used only by the host
# `noveltea` CLI for cross-platform output-folder collision preflight.
if(NOT TARGET noveltea_utf8proc)
    noveltea_fetchcontent_declare(noveltea_utf8proc
        # Pinned utf8proc 2.12.0 (Unicode 18.0, MIT)
        URL https://codeload.github.com/JuliaStrings/utf8proc/tar.gz/refs/tags/v2.12.0
        URL_HASH SHA256=f564011d38b2888d583d510b08e69ffa15aa117155db1b9b49ef1dfe1fa25111
        DOWNLOAD_NAME utf8proc-2.12.0.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR noveltea-no-upstream-build
    )
    FetchContent_MakeAvailable(noveltea_utf8proc)
    # utf8proc.c #includes utf8proc_data.c directly.
    add_library(noveltea_utf8proc STATIC EXCLUDE_FROM_ALL
        "${noveltea_utf8proc_SOURCE_DIR}/utf8proc.c")
    set_target_properties(noveltea_utf8proc PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_include_directories(noveltea_utf8proc SYSTEM PUBLIC
        "${noveltea_utf8proc_SOURCE_DIR}")
    target_compile_definitions(noveltea_utf8proc PUBLIC UTF8PROC_STATIC)
endif()
