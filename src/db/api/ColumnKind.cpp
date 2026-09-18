// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/ColumnKind.h"

namespace bazashi::db {

ColumnKind columnKind(unsigned int typeOid) noexcept {
    switch (typeOid) {
    case 16: // bool
        return ColumnKind::Boolean;

    case 20:   // int8
    case 21:   // int2
    case 23:   // int4
    case 26:   // oid
    case 700:  // float4
    case 701:  // float8
    case 790:  // money
    case 1700: // numeric
        return ColumnKind::Number;

    case 18:   // char
    case 19:   // name
    case 25:   // text
    case 1042: // bpchar
    case 1043: // varchar
    case 2950: // uuid
        return ColumnKind::Text;

    case 1082: // date
    case 1083: // time
    case 1114: // timestamp
    case 1184: // timestamptz
    case 1186: // interval
    case 1266: // timetz
        return ColumnKind::Temporal;

    default:
        return ColumnKind::Other;
    }
}

} // namespace bazashi::db
