// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "LauncherController.h"

#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorShellLauncher/EmojiProvider.h>
#include <PhosphorShellLauncher/LauncherModel.h>

#include <QByteArray>
#include <QClipboard>
#include <QFile>
#include <QGuiApplication>
#include <QObject>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

using PhosphorShellApp::LauncherController;
using PhosphorShellLauncher::EmojiProvider;
using PhosphorShellLauncher::LauncherModel;

class LauncherControllerTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void registersEmojiProviderWithPersistenceAndClipboard();
};

void LauncherControllerTest::initTestCase()
{
    PhosphorPaths::setAppDirectoryName(QStringLiteral("lambent"));
}

void LauncherControllerTest::registersEmojiProviderWithPersistenceAndClipboard()
{
    QTemporaryDir configDir;
    QVERIFY(configDir.isValid());
    const bool hadXdgConfig = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
    const QByteArray previousXdgConfig = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", configDir.path().toUtf8());
    auto restoreEnv = qScopeGuard([hadXdgConfig, previousXdgConfig] {
        if (hadXdgConfig) {
            qputenv("XDG_CONFIG_HOME", previousXdgConfig);
        } else {
            qunsetenv("XDG_CONFIG_HOME");
        }
    });

    LauncherController controller;
    LauncherModel* model = controller.model();
    QVERIFY(model != nullptr);

    EmojiProvider* emoji = controller.emojiProvider();
    QVERIFY(emoji != nullptr);
    QCOMPARE(model->emojiProvider(), emoji);
    QCOMPARE(emoji->stateFilePath(), PhosphorPaths::appConfigDir() + QStringLiteral("/emoji-state.json"));
    QVERIFY(!QFile::exists(emoji->stateFilePath()));

    // Copying via EmojiProvider writes to QGuiApplication::clipboard() when
    // Wayland data-control is unavailable (offscreen QPA) and persists state.
    emoji->setTone(2);
    QVERIFY(emoji->copyEmoji(QStringLiteral(":wave:")));
    QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("👋🏼"));
    QVERIFY(QFile::exists(emoji->stateFilePath()));

    // Inline query finds emoji results through LauncherModel.
    model->setQuery(QStringLiteral(":fire"));
    QVERIFY(model->rowCount() > 0);
    QCOMPARE(model->data(model->index(0), LauncherModel::ProviderIdRole).toString(), QStringLiteral("emoji"));
    QCOMPARE(model->data(model->index(0), LauncherModel::TitleRole).toString(), QStringLiteral("Fire"));
}

QTEST_MAIN(LauncherControllerTest)
#include "test_launcher_controller.moc"
