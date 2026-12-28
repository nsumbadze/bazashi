// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/SqlFile.h"

#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QObject>
#include <QSaveFile>
#include <QStringDecoder>

#include <algorithm>

namespace bazashi::app {
namespace {

constexpr char kBom[] = "\xEF\xBB\xBF";
constexpr qsizetype kBomSize = 3;

} // namespace

SqlFileRead SqlFile::read(const QString& path) {
    SqlFileRead result;
    const QFileInfo info(path);
    if (info.exists() && !info.isFile()) {
        // Before opening it: opening a pipe nobody writes to waits for ever,
        // and a device has no end.
        result.error = QObject::tr("%1 is not a regular file.").arg(path);
        return result;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = QObject::tr("%1 could not be opened: %2").arg(path, file.errorString());
        return result;
    }
    result.bytes = file.size();
    // What the size said, and then what there was: a file can grow while it is
    // read, and one in /proc says it is empty.
    QByteArray bytes;
    if (result.bytes <= kMaxEditorBytes) {
        bytes = file.read(kMaxEditorBytes + 1);
        result.bytes = std::max<qint64>(result.bytes, bytes.size());
    }
    if (result.bytes > kMaxEditorBytes) {
        const QLocale locale;
        result.error = QObject::tr("%1 is %2, more than the editor opens (%3). Run it with "
                                   "Run SQL file instead.")
                           .arg(QFileInfo(path).fileName(),
                                locale.formattedDataSize(result.bytes),
                                locale.formattedDataSize(kMaxEditorBytes));
        return result;
    }
    if (file.error() != QFileDevice::NoError) {
        result.error = QObject::tr("%1 could not be read: %2").arg(path, file.errorString());
        return result;
    }

    if (bytes.startsWith(kBom)) {
        result.format.byteOrderMark = true;
        bytes.remove(0, kBomSize);
    }
    // The first line break decides. A file that mixes them is saved with the
    // one it starts with, which is the most a single setting can promise.
    const qsizetype newline = bytes.indexOf('\n');
    result.format.crlf = newline > 0 && bytes.at(newline - 1) == '\r';

    QStringDecoder decoder(QStringDecoder::Utf8,
                           QStringDecoder::Flag::Stateless |
                               QStringDecoder::Flag::ConvertInitialBom);
    QString text = decoder.decode(bytes);
    if (decoder.hasError()) {
        result.error = QObject::tr("%1 is not UTF-8 text. Convert it to UTF-8 to open it here; "
                                   "saving it as it reads now would replace the characters "
                                   "that do not decode.")
                           .arg(QFileInfo(path).fileName());
        return result;
    }
    if (result.format.crlf) {
        text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    }
    result.text = std::move(text);
    return result;
}

QString SqlFile::write(const QString& path, const QString& text, const SqlFileFormat& format) {
    const bool existed = QFileInfo::exists(path);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return QObject::tr("%1 could not be written: %2").arg(path, file.errorString());
    }
    // QSaveFile carries an existing file's permissions over. A new one starts
    // owner-only, before a byte of it is written.
    if (!existed && !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        const QString why = file.errorString();
        file.cancelWriting();
        return QObject::tr("%1 could not be restricted to you alone: %2").arg(path, why);
    }

    QByteArray bytes;
    if (format.byteOrderMark) {
        bytes.append(kBom, kBomSize);
    }
    if (format.crlf) {
        QString withCrlf = text;
        withCrlf.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
        bytes.append(withCrlf.toUtf8());
    } else {
        bytes.append(text.toUtf8());
    }

    if (file.write(bytes) != bytes.size() || !file.commit()) {
        const QString why = file.errorString();
        file.cancelWriting();
        return QObject::tr("%1 could not be written: %2").arg(path, why);
    }
    return {};
}

} // namespace bazashi::app
