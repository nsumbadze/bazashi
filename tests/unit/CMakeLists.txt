# SPDX-License-Identifier: GPL-3.0-or-later

bazashi_add_test(NAME tst_error LABEL unit
    SOURCES tst_error.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_connectionconfig LABEL unit
    SOURCES tst_connectionconfig.cpp
    LIBS bazashi_db bazashi_core)
