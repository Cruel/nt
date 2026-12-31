include_guard(GLOBAL)

# Also used by the standalone authoring build, which has no package manager.
function(noveltea_provide_fast_float_source)
    include(FetchContent)
    set(FASTFLOAT_INSTALL OFF CACHE BOOL "" FORCE)
    noveltea_fetchcontent_declare(
        fast_float
        URL https://github.com/fastfloat/fast_float/archive/refs/tags/v8.2.8.tar.gz
        URL_HASH SHA512=0e6a7ed5d4fe692718527577bb1214bdd7eb2f6ca5fb8494d4918e0995a50061ae7e5c784053766b94e7ef8b20ba180f756015dda31b39618dc66dc1e779a429
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(fast_float)
endfunction()
