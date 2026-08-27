# SPDX-License-Identifier: GPL-3.0-or-later
#
# Warning flags shared by every bazashi target.
#
# -Werror is deliberately off by default and on in CI: a developer mid-refactor
# should not be blocked by an unused variable, but nothing unclean gets merged.

function(bazashi_set_warnings target)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wnon-virtual-dtor
            -Woverloaded-virtual
            -Wcast-align
            -Wunused
            -Wdouble-promotion
            -Wformat=2
            -Wimplicit-fallthrough)

        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${target} PRIVATE -Wduplicated-cond -Wlogical-op)
        endif()

        if(BAZASHI_WERROR)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()
