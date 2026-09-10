// SPDX-License-Identifier: GPL-3.0-or-later
//
// Preferences. The interesting cases are all about what happens when the
// stored value is not what this build expects: written by a newer release,
// corrupted, or out of range. None of those is a reason to fail, and none of
// them should silently produce a nonsensical setting either.

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "app/Settings.h"
#include "app/WorkspaceStore.h"
#include "support/TestSupport.h"

using namespace bazashi;
using bazashi::app::Settings;
using bazashi::app::ThemeSource;

class TestSettings : public QObject {
    Q_OBJECT

private slots:
    void init();

    void defaultsApplyToAFreshWorkspace();
    void everySettingSurvivesAReopen();
    void anUnrecognisedThemeFallsBackToFollowingTheSystem();
    void anUnparsableNumberFallsBackToTheDefault();
    void valuesOutOfRangeAreClamped();
    void changingSomethingAnnouncesItOnceAndOnlyWhenItChanged();
    void editorPersistenceIsIndependentAndAnnouncesChanges();
    void invalidEditorPersistenceDoesNotEnableSaving();
    void failedEditorPersistenceWriteAnnouncesSessionOnlyChoice();
    void anUnusableWorkspaceStillGivesWorkingSettings();

private:
    QTemporaryDir m_dir;
    [[nodiscard]] QString path() const;
};

void TestSettings::init() {
    QVERIFY(m_dir.isValid());
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

QString TestSettings::path() const {
    return QStringLiteral("%1/%2.db")
        .arg(m_dir.path(), QString::fromUtf8(QTest::currentTestFunction()));
}

void TestSettings::defaultsApplyToAFreshWorkspace() {
    app::WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());
    const Settings settings(store);

    QCOMPARE(settings.themeSource(), ThemeSource::System);
    // 0 means "use whatever the typography resolved", which is what most
    // people should be on.
    QCOMPARE(settings.fontPointSize(), 0);
    QCOMPARE(settings.browsePageSize(), 200);
    // Off by default: a prompt people see constantly is one they stop reading.
    QVERIFY(!settings.confirmEveryWrite());
    QVERIFY(settings.restoreTabs());
    QVERIFY(settings.rememberSqlEditorContents());
    QVERIFY(settings.keepHistory());
}

void TestSettings::everySettingSurvivesAReopen() {
    const QString file = path();
    {
        app::WorkspaceStore store;
        QVERIFY(store.open(file).isUsable());
        Settings settings(store);
        settings.setThemeSource(ThemeSource::Light);
        settings.setFontPointSize(13);
        settings.setBrowsePageSize(500);
        settings.setConfirmEveryWrite(true);
        settings.setRestoreTabs(false);
        settings.setRememberSqlEditorContents(false);
        settings.setKeepHistory(false);
    }

    app::WorkspaceStore store;
    QVERIFY(store.open(file).isUsable());
    const Settings settings(store);

    QCOMPARE(settings.themeSource(), ThemeSource::Light);
    QCOMPARE(settings.fontPointSize(), 13);
    QCOMPARE(settings.browsePageSize(), 500);
    QVERIFY(settings.confirmEveryWrite());
    // The one most likely to be got wrong: false has to survive, and a
    // "missing means true" default would quietly undo it.
    QVERIFY(!settings.restoreTabs());
    QVERIFY(!settings.rememberSqlEditorContents());
    QVERIFY(!settings.keepHistory());
}

void TestSettings::anUnrecognisedThemeFallsBackToFollowingTheSystem() {
    // A workspace written by a newer release can name a theme this build has
    // never heard of. Following the system is the answer that is never wrong.
    app::WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());
    QVERIFY(store.setSetting(QStringLiteral("appearance.themeSource"),
                             QStringLiteral("solarized-from-the-future")));

    const Settings settings(store);
    QCOMPARE(settings.themeSource(), ThemeSource::System);
}

void TestSettings::anUnparsableNumberFallsBackToTheDefault() {
    app::WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());
    QVERIFY(store.setSetting(QStringLiteral("appearance.fontPointSize"),
                             QStringLiteral("quite large")));
    QVERIFY(store.setSetting(QStringLiteral("data.browsePageSize"), QString()));

    const Settings settings(store);
    QCOMPARE(settings.fontPointSize(), 0);
    QCOMPARE(settings.browsePageSize(), 200);
}

void TestSettings::valuesOutOfRangeAreClamped() {
    app::WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());
    Settings settings(store);

    // A 200pt interface font and a million-row page are both ways to make the
    // application unusable through a preference.
    settings.setFontPointSize(200);
    QCOMPARE(settings.fontPointSize(), Settings::kMaxFontPointSize);
    settings.setFontPointSize(1);
    QCOMPARE(settings.fontPointSize(), Settings::kMinFontPointSize);

    settings.setBrowsePageSize(1000000);
    QCOMPARE(settings.browsePageSize(), Settings::kMaxBrowsePageSize);
    settings.setBrowsePageSize(0);
    QCOMPARE(settings.browsePageSize(), Settings::kMinBrowsePageSize);

    // And the clamped value is what gets stored, not the value that was asked
    // for -- otherwise the next launch would read the unclamped one back.
    QCOMPARE(store.setting(QStringLiteral("data.browsePageSize")),
             QString::number(Settings::kMinBrowsePageSize));
}

void TestSettings::changingSomethingAnnouncesItOnceAndOnlyWhenItChanged() {
    app::WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());
    Settings settings(store);

    QSignalSpy changed(&settings, &Settings::changed);
    QVERIFY(changed.isValid());

    settings.setBrowsePageSize(300);
    QCOMPARE(changed.count(), 1);

    // Setting it to what it already is is not a change, and announcing one
    // would re-theme the whole interface for nothing.
    settings.setBrowsePageSize(300);
    QCOMPARE(changed.count(), 1);

    // Including after clamping: 1000000 and 5000 are the same setting.
    settings.setBrowsePageSize(Settings::kMaxBrowsePageSize);
    QCOMPARE(changed.count(), 2);
    settings.setBrowsePageSize(1000000);
    QCOMPARE(changed.count(), 2);
}

void TestSettings::anUnusableWorkspaceStillGivesWorkingSettings() {
    // The workspace can be unopenable -- a full disk, a permissions problem.
    // The application still has to run; it just will not remember.
    app::WorkspaceStore store;
    const Settings settings(store);
    QCOMPARE(settings.themeSource(), ThemeSource::System);
    QCOMPARE(settings.browsePageSize(), 200);

    Settings writable(store);
    writable.setBrowsePageSize(400);
    QCOMPARE(writable.browsePageSize(), 400);
}

void TestSettings::editorPersistenceIsIndependentAndAnnouncesChanges() {
    app::WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());
    Settings settings(store);
    QSignalSpy changed(&settings, &Settings::changed);

    settings.setRememberSqlEditorContents(false);
    QCOMPARE(changed.count(), 1);
    QVERIFY(!settings.rememberSqlEditorContents());
    QVERIFY(settings.restoreTabs());
    QVERIFY(settings.keepHistory());

    settings.setRememberSqlEditorContents(false);
    QCOMPARE(changed.count(), 1);
    settings.setRememberSqlEditorContents(true);
    QCOMPARE(changed.count(), 2);
    QVERIFY(settings.rememberSqlEditorContents());
}

void TestSettings::invalidEditorPersistenceDoesNotEnableSaving() {
    app::WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());
    QVERIFY(store.setSetting(QStringLiteral("workspace.rememberSqlEditorContents"),
                             QStringLiteral("invalid")));
    const Settings settings(store);
    QVERIFY(!settings.rememberSqlEditorContents());
}

void TestSettings::failedEditorPersistenceWriteAnnouncesSessionOnlyChoice() {
    app::WorkspaceStore unavailable;
    Settings settings(unavailable);
    QSignalSpy changed(&settings, &Settings::changed);
    QSignalSpy failed(&settings, &Settings::editorPersistenceSaveFailed);
    QVERIFY(changed.isValid());
    QVERIFY(failed.isValid());

    settings.setRememberSqlEditorContents(false);
    QVERIFY(!settings.rememberSqlEditorContents());
    QCOMPARE(changed.count(), 1);
    QCOMPARE(failed.count(), 1);
}

QTEST_GUILESS_MAIN(TestSettings)
#include "tst_settings.moc"
