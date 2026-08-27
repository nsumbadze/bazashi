# SPDX-License-Identifier: GPL-3.0-or-later

bazashi_add_test(NAME tst_mainwindow LABEL gui
    SOURCES tst_mainwindow.cpp
    LIBS bazashi_ui bazashi_branding)

bazashi_add_test(NAME tst_resulttablemodel LABEL gui
    SOURCES tst_resulttablemodel.cpp
    LIBS bazashi_ui bazashi_db bazashi_core)
