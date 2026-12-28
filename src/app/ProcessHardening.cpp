// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/ProcessHardening.h"

#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>

namespace bazashi::app {

void hardenProcess() noexcept {
    ::umask(S_IRWXG | S_IRWXO);

    // Both, because they cover different cases: the limit is ignored when
    // cores are piped to a program, and the flag is reset for the children
    // this process executes while the limit is inherited by them.
    static_cast<void>(::prctl(PR_SET_DUMPABLE, 0, 0, 0, 0));
    const rlimit none{.rlim_cur = 0, .rlim_max = 0};
    static_cast<void>(::setrlimit(RLIMIT_CORE, &none));
}

} // namespace bazashi::app
