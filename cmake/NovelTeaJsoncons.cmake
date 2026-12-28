include(FetchContent)

# Header-only JSON library pinned from upstream source and shared across runtime
# and host authoring/tooling targets without adding sub-project targets.
if(NOT TARGET noveltea_jsoncons)
    noveltea_fetchcontent_declare(noveltea_jsoncons
        # Pinned jsoncons 1.10.0
        URL https://codeload.github.com/danielaparker/jsoncons/tar.gz/d273865feb0d7e35a757c805dc4d1d9320eb6b72
        URL_HASH SHA256=698f41f9f3bd1bdb3127c0548139bb3b68c379fae452c514aec9f0cf92e82b5b
        DOWNLOAD_NAME jsoncons-1.10.0.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR noveltea-no-upstream-build
    )
    FetchContent_MakeAvailable(noveltea_jsoncons)
    add_library(noveltea_jsoncons INTERFACE)
    target_include_directories(noveltea_jsoncons SYSTEM INTERFACE
        "${noveltea_jsoncons_SOURCE_DIR}/include")
    target_compile_definitions(noveltea_jsoncons INTERFACE JSONCONS_NO_EXCEPTIONS=1)

    # The existing schema/YAML/session implementation uses recoverable jsoncons
    # exceptions. It exchanges strings and typed results with the rest of the
    # CLI, not DOM values. Isolate its header-only instantiations at that
    # existing boundary: a single pinned source, two disjoint C++ namespaces.
    # PRIVATE linkage only; never propagate this definition to consumers.
    add_library(noveltea_authoring_jsoncons INTERFACE)
    target_include_directories(noveltea_authoring_jsoncons SYSTEM INTERFACE
        "${noveltea_jsoncons_SOURCE_DIR}/include")
    target_compile_definitions(noveltea_authoring_jsoncons INTERFACE
        jsoncons=noveltea_authoring_jsoncons)

    # jsoncons looks for GCC 11, but Clang reports GCC 4. Its strtod fallback reads an underflowing
    # number as zero, where from_chars rejects it.
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        include(CheckCXXSourceCompiles)
        check_cxx_source_compiles("
            #include <charconv>
            #if !defined(__GLIBCXX__) || !defined(__cpp_lib_to_chars)
            #error Floating-point from_chars is not known to be available
            #endif
            int main() { double value = 0; const char text[] = {'1'};
                return std::from_chars(text, text + 1, value).ptr == text; }"
            NOVELTEA_CLANG_HAS_LIBSTDCXX_FROM_CHARS)
        if(NOVELTEA_CLANG_HAS_LIBSTDCXX_FROM_CHARS)
            target_compile_definitions(noveltea_jsoncons INTERFACE JSONCONS_HAS_STD_FROM_CHARS=1)
            target_compile_definitions(noveltea_authoring_jsoncons INTERFACE
                JSONCONS_HAS_STD_FROM_CHARS=1)
        endif()
    endif()
endif()
