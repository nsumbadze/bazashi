// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/DumpDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <utility>

#include "ui/PlainText.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

QString suggestedPath(const db::ConnectionConfig& config, app::DumpFormat format) {
    QString directory = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (directory.isEmpty()) {
        directory = QDir::homePath();
    }
    const QString extension =
        format == app::DumpFormat::Plain ? QStringLiteral("sql") : QStringLiteral("dump");
    return QDir(directory).filePath(
        QStringLiteral("%1-%2.%3")
            .arg(config.database,
                 QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmm")),
                 extension));
}

/// An argument as a POSIX shell would need it written. The conninfo holds
/// spaces, and a preview that cannot be pasted is not the command that ran.
QString shellQuoted(const QString& argument) {
    static const QRegularExpression plain(QStringLiteral("\\A[A-Za-z0-9_@%+=:,./-]+\\z"));
    if (plain.match(argument).hasMatch()) {
        return argument;
    }
    QString quoted = argument;
    quoted.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + quoted + QLatin1Char('\'');
}

} // namespace

DumpDialog::DumpDialog(const db::ConnectionConfig& config,
                       QString password,
                       Mode mode,
                       QWidget* parent)
    : QDialog(parent),
      m_config(config),
      m_password(std::move(password)),
      m_mode(mode) {
    setWindowTitle(mode == Mode::Dump ? tr("Dump %1").arg(config.database)
                                      : tr("Restore into %1").arg(config.database));

    m_path = new QLineEdit(this);
    auto* browse = new QPushButton(tr("Browse…"), this);
    browse->setAutoDefault(false);
    connect(browse, &QPushButton::clicked, this, &DumpDialog::browse);

    auto* pathRow = new QWidget(this);
    auto* pathLayout = new QHBoxLayout(pathRow);
    pathLayout->setContentsMargins(0, 0, 0, 0);
    pathLayout->setSpacing(6);
    pathLayout->addWidget(m_path, 1);
    pathLayout->addWidget(browse);

    m_format = new QComboBox(this);
    m_format->addItem(tr("SQL script — readable, restored with psql"),
                      static_cast<int>(app::DumpFormat::Plain));
    m_format->addItem(tr("Archive — compressed, restored with pg_restore"),
                      static_cast<int>(app::DumpFormat::Custom));

    m_contents = new QComboBox(this);
    m_contents->addItem(tr("Schema and data"), static_cast<int>(app::DumpContents::SchemaAndData));
    m_contents->addItem(tr("Schema only"), static_cast<int>(app::DumpContents::SchemaOnly));
    m_contents->addItem(tr("Data only"), static_cast<int>(app::DumpContents::DataOnly));

    m_clean = new QCheckBox(tr("Drop each object before creating it"), this);
    m_clean->setToolTip(tr("Makes the dump replace what is already there when it is restored, "
                           "instead of failing on the first object that exists."));

    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(7);
    form->addRow(tr("File"), pathRow);
    if (mode == Mode::Dump) {
        form->addRow(tr("Format"), m_format);
        form->addRow(tr("Contents"), m_contents);
    }
    form->addRow(QString(), m_clean);

    // The command, in full. A dump is a long operation against a real
    // database, and someone who can read what is about to run can tell at a
    // glance whether it is what they meant -- and can repeat it from a shell.
    // The password is not in it, which is the point of the PGPASSFILE.
    m_command = new QLabel(this);
    makePlain(m_command);
    m_command->setWordWrap(true);
    m_command->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_command->setObjectName(QStringLiteral("commandPreview"));

    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    m_log->setMinimumHeight(120);
    m_log->setPlaceholderText(tr("pg_dump writes its progress here."));

    m_status = new QLabel(this);
    makePlain(m_status);
    m_status->setWordWrap(true);

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    QPushButton* go = m_buttons->addButton(mode == Mode::Dump ? tr("Dump") : tr("Restore"),
                                           QDialogButtonBox::AcceptRole);
    go->setProperty("primary", true);
    go->setDefault(true);
    m_buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);
    connect(go, &QPushButton::clicked, this, &DumpDialog::run);
    connect(m_buttons, &QDialogButtonBox::rejected, this, [this] {
        if (m_runner.isRunning()) {
            // Cancel means cancel the dump, not close the window on top of one
            // that is still writing a half-finished file.
            m_runner.cancel();
            return;
        }
        reject();
    });

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(9);
    layout->addLayout(form);
    layout->addWidget(m_command);
    layout->addWidget(m_log, 1);
    layout->addWidget(m_status);
    layout->addWidget(m_buttons);

    connect(m_path, &QLineEdit::textChanged, this, [this](const QString&) { refreshPreview(); });
    connect(m_format, &QComboBox::currentIndexChanged, this, [this](int) {
        m_path->setText(
            suggestedPath(m_config, static_cast<app::DumpFormat>(m_format->currentData().toInt())));
    });
    connect(m_contents, &QComboBox::currentIndexChanged, this, [this](int) { refreshPreview(); });
    connect(m_clean, &QCheckBox::toggled, this, [this](bool) { refreshPreview(); });

    connect(&m_runner, &app::DumpRunner::progress, this, [this](const QString& line) {
        m_log->appendPlainText(line);
    });
    connect(&m_runner, &app::DumpRunner::finished, this, [this](const QString& path) {
        m_status->setText(tr("Done — %1").arg(path));
        m_buttons->button(QDialogButtonBox::Cancel)->setText(tr("Close"));
    });
    connect(&m_runner, &app::DumpRunner::failed, this, [this](const QString& message) {
        m_status->setText(message);
        m_buttons->button(QDialogButtonBox::Cancel)->setText(tr("Close"));
    });

    if (mode == Mode::Dump) {
        m_path->setText(suggestedPath(m_config, app::DumpFormat::Plain));
    }
    refreshPreview();
    resize(660, 520);
}

app::DumpRequest DumpDialog::request() const {
    app::DumpRequest request;
    request.connection = m_config;
    request.password = m_password;
    request.outputPath = m_path->text().trimmed();
    request.format = static_cast<app::DumpFormat>(m_format->currentData().toInt());
    request.contents = static_cast<app::DumpContents>(m_contents->currentData().toInt());
    request.cleanFirst = m_clean->isChecked();
    return request;
}

void DumpDialog::refreshPreview() {
    const QString tool =
        m_mode == Mode::Dump ? QStringLiteral("pg_dump") : QStringLiteral("pg_restore / psql");
    if (app::DumpRunner::findTool(m_mode == Mode::Dump ? QStringLiteral("pg_dump")
                                                       : QStringLiteral("psql"))
            .isEmpty()) {
        m_status->setText(tr("The PostgreSQL client tools are not on your PATH. Install "
                             "postgresql-client (Debian, Ubuntu) or postgresql (Arch, Fedora)."));
    }

    QStringList words;
    for (const QString& argument : app::DumpRunner::argumentsFor(request())) {
        words.append(shellQuoted(argument));
    }
    m_command->setText(QStringLiteral("%1 %2").arg(tool, words.join(QLatin1Char(' '))));
}

QString DumpDialog::commandPreview() const {
    return m_command->text();
}

void DumpDialog::browse() {
    const QString chosen =
        m_mode == Mode::Dump
            ? QFileDialog::getSaveFileName(
                  this,
                  tr("Dump to"),
                  m_path->text(),
                  tr("SQL scripts (*.sql);;Archives (*.dump);;All files (*)"))
            : QFileDialog::getOpenFileName(this,
                                           tr("Restore from"),
                                           m_path->text(),
                                           tr("Dumps (*.sql *.dump *.backup);;All files (*)"));
    if (!chosen.isEmpty()) {
        m_path->setText(chosen);
    }
}

void DumpDialog::run() {
    if (m_runner.isRunning()) {
        return;
    }
    m_log->clear();
    m_status->setText(m_mode == Mode::Dump ? tr("Dumping…") : tr("Restoring…"));

    const bool started =
        m_mode == Mode::Dump ? m_runner.dump(request()) : m_runner.restore(request(), filePath());
    if (!started) {
        m_status->setText(m_status->text().isEmpty() ? tr("It could not be started.")
                                                     : m_status->text());
    }
}

void DumpDialog::setFilePath(const QString& path) {
    m_path->setText(path);
}

QString DumpDialog::filePath() const {
    return m_path->text().trimmed();
}

} // namespace bazashi::ui
