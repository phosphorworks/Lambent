// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "WhatsNewController.h"
#include "version.h"

#include <PhosphorFsLoader/ReleaseNotes.h>
#include <PhosphorPaths/SuiteDirectories.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

using PhosphorShellApp::WhatsNewController;

namespace {

bool writeFile(const QString& path, const QByteArray& contents)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(contents) == contents.size();
}

QByteArray sampleReleasesJson()
{
    return QByteArrayLiteral(R"json({
    "releases": [
        {
            "version": "0.3.0",
            "date": "2026-12-23",
            "highlights": [
                "New: What is new panel shows release highlights (#42)",
                "Fixed: Drawer sizing stays inside short displays"
            ]
        },
        {
            "version": "0.2.0",
            "date": "2026-12-10",
            "highlights": [
                "Changed: Unified drawer anchors panels under bar chips"
            ]
        },
        {
            "version": "0.1.0",
            "date": "2026-12-01",
            "highlights": [
                "New: First Lambent release"
            ]
        }
    ]
})json");
}

} // namespace

class TestWhatsNewController final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        PhosphorPaths::setAppDirectoryName(Lambent::APP_DIRECTORY_NAME);
    }

    void bundledDataValidatesAgainstSchema()
    {
        const QString sourcePath = QStringLiteral(LAMBENT_WHATSNEW_FILE);
        QVERIFY2(QFileInfo::exists(sourcePath), qPrintable(sourcePath));

        const auto diskResult = PhosphorFsLoader::loadReleaseNotes(sourcePath, Lambent::VERSION_STRING);
        QVERIFY(!diskResult.failed);
        QVERIFY(!diskResult.releases.isEmpty());
        QCOMPARE(diskResult.releases.first().version, Lambent::VERSION_STRING);
        for (const auto& entry : diskResult.releases) {
            QVERIFY(!entry.version.isEmpty());
            QVERIFY(!entry.date.isEmpty());
            QVERIFY(!entry.highlights.isEmpty());
        }

        const auto qrcResult =
            PhosphorFsLoader::loadReleaseNotes(QStringLiteral(":/whatsnew.json"), Lambent::VERSION_STRING);
        QVERIFY(!qrcResult.failed);
        QCOMPARE(qrcResult.releases.size(), diskResult.releases.size());
        QCOMPARE(qrcResult.releases.first().version, Lambent::VERSION_STRING);
    }

    void freshInstallSeedsSilently()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString statePath = dir.filePath(QStringLiteral("state/whatsnew.json"));

        WhatsNewController controller(statePath, QStringLiteral(":/whatsnew.json"), Lambent::VERSION_STRING);
        QVERIFY(!controller.failed());
        QCOMPARE(controller.currentVersion(), Lambent::VERSION_STRING);
        QVERIFY(!controller.hasUnseen());
        QCOMPARE(controller.unseenCount(), 0);
        QVERIFY(controller.takeStartupToast().isEmpty());
        QVERIFY(QFileInfo::exists(statePath));

        const QVariantList releases = controller.releases();
        QVERIFY(!releases.isEmpty());
        for (const QVariant& item : releases) {
            QCOMPARE(item.toMap().value(QStringLiteral("unseen")).toBool(), false);
        }
    }

    void upgradeShowsStartupToastOnceAndTracksUnseen()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString releasePath = dir.filePath(QStringLiteral("releases.json"));
        const QString statePath = dir.filePath(QStringLiteral("state.json"));
        QVERIFY(writeFile(releasePath, sampleReleasesJson()));
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.1.0","lastNotifiedVersion":"0.1.0"})json"));

        WhatsNewController controller(statePath, releasePath, QStringLiteral("0.3.0"));
        QVERIFY(!controller.failed());
        QVERIFY(controller.hasUnseen());
        QCOMPARE(controller.unseenCount(), 2);

        const QVariantList releases = controller.releases();
        QCOMPARE(releases.size(), 3);
        QCOMPARE(releases.at(0).toMap().value(QStringLiteral("version")).toString(), QStringLiteral("0.3.0"));
        QCOMPARE(releases.at(0).toMap().value(QStringLiteral("unseen")).toBool(), true);
        QCOMPARE(releases.at(1).toMap().value(QStringLiteral("version")).toString(), QStringLiteral("0.2.0"));
        QCOMPARE(releases.at(1).toMap().value(QStringLiteral("unseen")).toBool(), true);
        QCOMPARE(releases.at(2).toMap().value(QStringLiteral("version")).toString(), QStringLiteral("0.1.0"));
        QCOMPARE(releases.at(2).toMap().value(QStringLiteral("unseen")).toBool(), false);

        QCOMPARE(controller.takeStartupToast(), QStringLiteral("0.3.0"));
        QVERIFY(controller.takeStartupToast().isEmpty());
        QVERIFY(controller.hasUnseen());
        QCOMPARE(controller.unseenCount(), 2);
    }

    void takeStartupToastReloadsDiskStateAndSuppressesDuplicates()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString releasePath = dir.filePath(QStringLiteral("releases.json"));
        const QString statePath = dir.filePath(QStringLiteral("state.json"));
        QVERIFY(writeFile(releasePath, sampleReleasesJson()));
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.1.0","lastNotifiedVersion":"0.1.0"})json"));

        WhatsNewController controller(statePath, releasePath, QStringLiteral("0.3.0"));
        QVERIFY(controller.hasUnseen());

        // Another process already notified 0.3.0 without marking it seen.
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.1.0","lastNotifiedVersion":"0.3.0"})json"));
        QVERIFY(controller.takeStartupToast().isEmpty());
        QVERIFY(controller.hasUnseen());
        QCOMPARE(controller.unseenCount(), 2);

        // Verify disk state was not overwritten with stale values.
        QFile stateFile(statePath);
        QVERIFY(stateFile.open(QIODevice::ReadOnly));
        const QJsonObject saved = QJsonDocument::fromJson(stateFile.readAll()).object();
        QCOMPARE(saved.value(QStringLiteral("lastSeenVersion")).toString(), QStringLiteral("0.1.0"));
        QCOMPARE(saved.value(QStringLiteral("lastNotifiedVersion")).toString(), QStringLiteral("0.3.0"));

        // Another process marks 0.3.0 seen before another toast check.
        QSignalSpy unseenSpy(&controller, &WhatsNewController::hasUnseenChanged);
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.3.0","lastNotifiedVersion":"0.3.0"})json"));
        QVERIFY(controller.takeStartupToast().isEmpty());
        QVERIFY(!controller.hasUnseen());
        QCOMPARE(controller.unseenCount(), 0);
        QCOMPARE(unseenSpy.count(), 1);
    }

    void prepareForOpenSnapshotsUnseenBeforeMarkSeen()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString releasePath = dir.filePath(QStringLiteral("releases.json"));
        const QString statePath = dir.filePath(QStringLiteral("state.json"));
        QVERIFY(writeFile(releasePath, sampleReleasesJson()));
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.1.0","lastNotifiedVersion":"0.1.0"})json"));

        QStringList signalOrder;
        WhatsNewController controller(statePath, releasePath, QStringLiteral("0.3.0"));
        QSignalSpy unseenSpy(&controller, &WhatsNewController::hasUnseenChanged);
        QSignalSpy releasesSpy(&controller, &WhatsNewController::releasesChanged);
        connect(&controller, &WhatsNewController::releasesChanged, this, [&signalOrder] {
            signalOrder.append(QStringLiteral("releasesChanged"));
        });
        connect(&controller, &WhatsNewController::hasUnseenChanged, this, [&signalOrder] {
            signalOrder.append(QStringLiteral("hasUnseenChanged"));
        });

        // External process advanced to 0.2.0 before prepareForOpen(): reloadState
        // + markSeen must emit releasesChanged first and hasUnseenChanged once.
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.2.0","lastNotifiedVersion":"0.2.0"})json"));
        controller.prepareForOpen();

        // Badges clear immediately while snapshotted releases retain unseen: true for 0.3.0.
        QVERIFY(!controller.hasUnseen());
        QCOMPARE(controller.unseenCount(), 0);
        QCOMPARE(unseenSpy.count(), 1);
        QCOMPARE(releasesSpy.count(), 1);
        QCOMPARE(signalOrder, (QStringList{QStringLiteral("releasesChanged"), QStringLiteral("hasUnseenChanged")}));

        const QVariantList opened = controller.releases();
        QCOMPARE(opened.size(), 3);
        QCOMPARE(opened.at(0).toMap().value(QStringLiteral("unseen")).toBool(), true);
        QCOMPARE(opened.at(1).toMap().value(QStringLiteral("unseen")).toBool(), false);
        QCOMPARE(opened.at(2).toMap().value(QStringLiteral("unseen")).toBool(), false);

        // Reloading state after panel close clears unseen markers in releases.
        releasesSpy.clear();
        controller.reloadState();
        QCOMPARE(releasesSpy.count(), 1);
        const QVariantList afterClose = controller.releases();
        QCOMPARE(afterClose.size(), 3);
        for (const QVariant& item : afterClose) {
            QCOMPARE(item.toMap().value(QStringLiteral("unseen")).toBool(), false);
        }
        QVERIFY(controller.takeStartupToast().isEmpty());
    }

    void defaultConstructorUsesXdgStateHomeAndBundledResource()
    {
        QTemporaryDir stateHome;
        QVERIFY(stateHome.isValid());
        const bool hadXdgState = qEnvironmentVariableIsSet("XDG_STATE_HOME");
        const QByteArray previousXdgState = qgetenv("XDG_STATE_HOME");
        qputenv("XDG_STATE_HOME", QFile::encodeName(stateHome.path()));
        const auto restoreEnv = qScopeGuard([hadXdgState, previousXdgState] {
            if (hadXdgState) {
                qputenv("XDG_STATE_HOME", previousXdgState);
            } else {
                qunsetenv("XDG_STATE_HOME");
            }
        });

        WhatsNewController controller;
        QVERIFY(!controller.failed());
        QCOMPARE(controller.currentVersion(), Lambent::VERSION_STRING);
        QVERIFY(!controller.hasUnseen());
        QCOMPARE(controller.unseenCount(), 0);
        QVERIFY(controller.takeStartupToast().isEmpty());

        const QVariantList releases = controller.releases();
        QVERIFY(!releases.isEmpty());
        QCOMPARE(releases.first().toMap().value(QStringLiteral("version")).toString(), Lambent::VERSION_STRING);

        const QString expectedStatePath = stateHome.filePath(QStringLiteral("phosphor-works/lambent/whatsnew.json"));
        QVERIFY2(QFileInfo::exists(expectedStatePath), qPrintable(expectedStatePath));
    }

    void crossProcessReloadUpdatesUnseenAndReleases()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString releasePath = dir.filePath(QStringLiteral("releases.json"));
        const QString statePath = dir.filePath(QStringLiteral("state.json"));
        QVERIFY(writeFile(releasePath, sampleReleasesJson()));
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.1.0","lastNotifiedVersion":"0.1.0"})json"));

        WhatsNewController controller(statePath, releasePath, QStringLiteral("0.3.0"));
        QCOMPARE(controller.unseenCount(), 2);

        QSignalSpy unseenSpy(&controller, &WhatsNewController::hasUnseenChanged);
        QSignalSpy releasesSpy(&controller, &WhatsNewController::releasesChanged);

        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.2.0","lastNotifiedVersion":"0.2.0"})json"));
        controller.reloadState();
        QVERIFY(controller.hasUnseen());
        QCOMPARE(controller.unseenCount(), 1);
        QCOMPARE(unseenSpy.count(), 1);
        QCOMPARE(releasesSpy.count(), 1);
        const QVariantList updatedReleases = controller.releases();
        QCOMPARE(updatedReleases.size(), 3);
        QCOMPARE(updatedReleases.at(0).toMap().value(QStringLiteral("unseen")).toBool(), true);
        QCOMPARE(updatedReleases.at(1).toMap().value(QStringLiteral("unseen")).toBool(), false);

        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.3.0","lastNotifiedVersion":"0.3.0"})json"));
        controller.reloadState();
        QVERIFY(!controller.hasUnseen());
        QCOMPARE(controller.unseenCount(), 0);
        QCOMPARE(unseenSpy.count(), 2);
        QCOMPARE(releasesSpy.count(), 2);
    }

    void missingReleaseFileReportsFailed()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        WhatsNewController controller(dir.filePath(QStringLiteral("state.json")),
                                      dir.filePath(QStringLiteral("missing.json")), QStringLiteral("0.1.0"));
        QVERIFY(controller.failed());
        QVERIFY(controller.releases().isEmpty());
        QVERIFY(!controller.hasUnseen());
        QCOMPARE(controller.unseenCount(), 0);
        QVERIFY(controller.takeStartupToast().isEmpty());
    }

    void issueUrlAndOpenIssueValidatePositiveAsciiDigits()
    {
        QCOMPARE(WhatsNewController::issueUrl(QStringLiteral("1")),
                 QUrl(QStringLiteral("https://github.com/phosphorworks/Lambent/issues/1")));
        QCOMPARE(WhatsNewController::issueUrl(QStringLiteral("42")),
                 QUrl(QStringLiteral("https://github.com/phosphorworks/Lambent/issues/42")));
        QCOMPARE(WhatsNewController::issueUrl(QStringLiteral("1234567890")),
                 QUrl(QStringLiteral("https://github.com/phosphorworks/Lambent/issues/1234567890")));

        const QStringList invalid = {
            QString(),
            QStringLiteral("0"),
            QStringLiteral("01"),
            QStringLiteral("-5"),
            QStringLiteral("+5"),
            QStringLiteral(" 42"),
            QStringLiteral("42 "),
            QStringLiteral("42a"),
            QStringLiteral("12345678901"),
            QString::fromUtf8("\u0664\u0662"),
            QStringLiteral("1/../2"),
            QStringLiteral("1?x=1"),
            QStringLiteral("1#frag"),
        };
        for (const QString& bad : invalid) {
            QVERIFY2(!WhatsNewController::issueUrl(bad).isValid(), qPrintable(bad));
        }

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QList<QUrl> opened;
        WhatsNewController controller(dir.filePath(QStringLiteral("state.json")), QStringLiteral(":/whatsnew.json"),
                                      Lambent::VERSION_STRING);
        controller.setUrlOpener([&opened](const QUrl& url) {
            opened.append(url);
        });

        controller.openIssue(QStringLiteral("42"));
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.first(), QUrl(QStringLiteral("https://github.com/phosphorworks/Lambent/issues/42")));

        for (const QString& bad : invalid) {
            controller.openIssue(bad);
        }
        QCOMPARE(opened.size(), 1);
    }
};

QTEST_GUILESS_MAIN(TestWhatsNewController)

#include "test_whatsnew_controller.moc"
