include_guard(GLOBAL)

# Fingerprint the tools selected by the shell, not the spelling/order of
# unrelated PATH entries. The host package database and explicit compiler
# identities are accounted for by the bootstrap separately.
function(noveltea_local_tool_identity out)
    set(_identity)
    foreach(_name IN ITEMS cc c++ gcc g++ clang clang++ as ld ld.lld ar ranlib nm strip
        objcopy readelf cmake ninja make pkg-config pkgconf python python3 perl git
        autoconf automake libtool libtoolize m4 bash sh tar patch curl unzip bison flex)
        unset(_tool)
        find_program(_tool NAMES "${_name}" PATHS ENV PATH NO_DEFAULT_PATH NO_CACHE)
        if(_tool)
            file(REAL_PATH "${_tool}" _real)
            file(SHA256 "${_real}" _hash)
            list(APPEND _identity "--identity=tool:${_name}=${_real}:${_hash}")
        else()
            list(APPEND _identity "--identity=tool:${_name}=missing")
        endif()
    endforeach()
    set(${out} "${_identity}" PARENT_SCOPE)
endfunction()
