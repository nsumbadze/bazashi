// SPDX-License-Identifier: GPL-3.0-or-later
//
// What cmake/Hardening.cmake asks for, read back from this binary, which is
// compiled and linked with the same flags as the application. A flag that was
// dropped, or that a toolchain ignored, leaves everything else green.

#include <QTest>

#include <elf.h>
#include <link.h>

class TestHardening : public QObject {
    Q_OBJECT

private slots:
    void theCompilerFlagsAreOn();
    void theBinaryIsLinkedReadOnlyAfterRelocation();
    void theStackIsNotExecutable();
};

namespace {

struct Segments {
    bool relro = false;
    bool stackSeen = false;
    bool stackExecutable = false;
};

/// The program headers of the executable itself, which the loader lists first.
Segments ownSegments() {
    Segments found;
    dl_iterate_phdr(
        [](dl_phdr_info* info, size_t, void* data) {
            auto* segments = static_cast<Segments*>(data);
            for (int i = 0; i < info->dlpi_phnum; ++i) {
                const ElfW(Phdr) & header = info->dlpi_phdr[i];
                if (header.p_type == PT_GNU_RELRO) {
                    segments->relro = true;
                } else if (header.p_type == PT_GNU_STACK) {
                    segments->stackSeen = true;
                    segments->stackExecutable = (header.p_flags & PF_X) != 0;
                }
            }
            return 1;
        },
        &found);
    return found;
}

} // namespace

void TestHardening::theCompilerFlagsAreOn() {
#ifndef __SSP_STRONG__
    QFAIL("built without -fstack-protector-strong");
#endif
#ifndef _GLIBCXX_ASSERTIONS
    QFAIL("built without _GLIBCXX_ASSERTIONS");
#endif
#if defined(__x86_64__) && (!defined(__CET__) || __CET__ != 3)
    QFAIL("built without -fcf-protection=full");
#endif
// NDEBUG stands for "not a Debug build"; the sanitizer preset is one.
#if defined(NDEBUG) && (!defined(_FORTIFY_SOURCE) || _FORTIFY_SOURCE < 3)
    QFAIL("an optimised build without _FORTIFY_SOURCE=3");
#endif
}

void TestHardening::theBinaryIsLinkedReadOnlyAfterRelocation() {
    // RELRO protects the whole of the function table only when every symbol
    // is resolved at start, so the two go together.
    bool now = false;
    for (const ElfW(Dyn)* entry = _DYNAMIC; entry->d_tag != DT_NULL; ++entry) {
        now = now || (entry->d_tag == DT_FLAGS_1 && (entry->d_un.d_val & DF_1_NOW) != 0);
    }
    QVERIFY(now);
    QVERIFY(ownSegments().relro);
}

void TestHardening::theStackIsNotExecutable() {
    const Segments segments = ownSegments();
    QVERIFY(segments.stackSeen);
    QVERIFY(!segments.stackExecutable);
}

QTEST_GUILESS_MAIN(TestHardening)
#include "tst_hardening.moc"
