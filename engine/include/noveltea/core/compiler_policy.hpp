#pragma once
#ifndef NOVELTEA_CORE_COMPILER_POLICY_HPP
#define NOVELTEA_CORE_COMPILER_POLICY_HPP
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
#error "NovelTea shipped C++ targets must be compiled without exception support"
#endif
#if defined(__GXX_RTTI) || defined(_CPPRTTI)
#error "NovelTea shipped C++ targets must be compiled without compiler RTTI"
#endif

#endif // NOVELTEA_CORE_COMPILER_POLICY_HPP
