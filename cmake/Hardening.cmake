# SPDX-License-Identifier: GPL-3.0-or-later
#
# What the compiler and the linker can do about a memory bug we have not found.
#
# This process parses whatever a server sends it and holds passwords while it
# does. A distribution's compiler turns some of this on by itself, and which
# part depends on the distribution, so it is all written down here and
# tst_hardening checks it in the binary.
#
# Applied to every target, the tests included: a flag that only the shipped
# build has is one whose breakage nobody sees.

include_guard(GLOBAL)
include(CheckCXXCompilerFlag)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-fstack-protector-strong)
    add_compile_definitions(_GLIBCXX_ASSERTIONS)

    # Not on every architecture, and Clang only says so with a warning, which
    # -Werror would make an error of.
    check_cxx_compiler_flag("-Werror -fstack-clash-protection" BAZASHI_HAS_STACK_CLASH)
    if(BAZASHI_HAS_STACK_CLASH)
        add_compile_options(-fstack-clash-protection)
    endif()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
        add_compile_options(-fcf-protection=full)
    endif()

    # Needs the optimiser, so not in Debug; and the sanitizers intercept the
    # same functions and lose sight of the ones it replaces. Undefined first
    # because Ubuntu's compilers define it themselves, and a second definition
    # is a warning.
    if(NOT BAZASHI_SANITIZE)
        add_compile_options(
            "$<$<NOT:$<CONFIG:Debug>>:-U_FORTIFY_SOURCE>"
            "$<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=3>")
    endif()

    add_link_options(-Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
endif()
