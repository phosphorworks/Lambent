// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The plugin `lambent`, loaded as a settings app loads it. CTest runs each test in a process of its own: each one loads
// a copy of the plugin, and Qt ends a process that registers a QML module two times.

#include <PhosphorControl/ApplicationController.h>
#include <PhosphorControl/ModuleHost.h>
#include <PhosphorControl/ModuleMetadata.h>
#include <PhosphorControl/ModuleTestHost.h>
#include <PhosphorControl/PageRegistry.h>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <optional>

using PhosphorControl::ModuleHost;

class TestLambentModule : public QObject
{
    Q_OBJECT

    /// The address of each page, in the order of the sidebar.
    const QStringList m_pages{QStringLiteral("lambent:bar"), QStringLiteral("lambent:dock"),
                              QStringLiteral("lambent:notifications"), QStringLiteral("lambent:lock-screen"),
                              QStringLiteral("lambent:night-light")};

    /// The host takes no module that others can write.
    [[nodiscard]] static bool stage(const QTemporaryDir& staging, const QString& module, const QString& name)
    {
        const QString folder = staging.filePath(QStringLiteral("control"));
        const auto mode = QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner;
        const QString target = folder + QLatin1Char('/') + name + QStringLiteral(".so");
        return QDir().mkpath(folder) && QFile::setPermissions(folder, mode) && QFile::copy(module, target)
            && QFile::setPermissions(target, mode);
    }
    static void start(ModuleHost& host, const QTemporaryDir& staging)
    {
        host.setSearchPaths(
            {{staging.filePath(QStringLiteral("control")), PhosphorRegistry::PluginOrigin::Development}});
        host.setSentinelPath(staging.filePath(QStringLiteral("loading")));
        host.setConfigRedirect(staging.filePath(QStringLiteral("config")));
        host.start();
    }

private Q_SLOTS:
    void theHostTakesTheModule()
    {
        QTemporaryDir staging;
        QVERIFY(staging.isValid());
        PhosphorControl::ModuleTestHost host(QStringLiteral(LAMBENT_CONTROL_MODULE));
        host.setStagingDirectory(staging.path());
        const QStringList problems = host.run();
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
    }

    void thePagesAreBelowDesktop()
    {
        QTemporaryDir staging;
        QVERIFY(staging.isValid());
        QVERIFY(stage(staging, QStringLiteral(LAMBENT_CONTROL_MODULE), QStringLiteral("lambent")));
        PhosphorControl::ApplicationController app;
        ModuleHost host(&app);
        start(host, staging);
        QStringList below;
        for (const auto& page : app.registry()->childPages(ModuleHost::categoryNodeId(QStringLiteral("desktop")))) {
            below.append(page.id);
        }
        QCOMPARE(below, m_pages);
        // The place of each page among the pages that other modules have below Desktop.
        const auto metadata = host.metadata(QStringLiteral("lambent"));
        QVERIFY(metadata.has_value());
        QList<std::optional<int>> places;
        for (const auto& page : metadata->pages) {
            places.append(page.order);
        }
        QCOMPARE(places, (QList<std::optional<int>>{10, 20, 30, 40, 50}));
        // The heading Apps has nothing of Lambent to show.
        QCOMPARE(app.registry()->firstVisibleLeafId(ModuleHost::categoryNodeId(QStringLiteral("apps"))), QString());
        // Each address opens its page, and the module gives all of them.
        for (const QString& page : m_pages) {
            app.setCurrentPageId(page);
            QCOMPARE(app.currentPageId(), page);
            QVERIFY(app.registry()->entry(page).qmlSource != host.placeholderPageUrl());
        }
        QCOMPARE(host.state(QStringLiteral("lambent")), std::optional(ModuleHost::ModuleState::Loaded));
    }

    void thePageOfPhosphorHasItsParts()
    {
        QTemporaryDir staging;
        QVERIFY(staging.isValid());
        QVERIFY(stage(staging, QStringLiteral(LAMBENT_CONTROL_MODULE), QStringLiteral("lambent")));
        QVERIFY(stage(staging, QStringLiteral(LAMBENT_SESSION_MODULE), QStringLiteral("phosphor")));
        PhosphorControl::ApplicationController app;
        ModuleHost host(&app);
        start(host, staging);
        const QString session = QStringLiteral("phosphor:session");
        QCOMPARE(host.extensionsOn(session),
                 (QStringList{QStringLiteral("lambent:idle"), QStringLiteral("lambent:battery")}));
        // The page loads the module that fills it.
        app.setCurrentPageId(session);
        QCOMPARE(host.state(QStringLiteral("lambent")), std::optional(ModuleHost::ModuleState::Loaded));
        QCOMPARE(app.extensionsFor(session, QStringLiteral("idle-lock")).size(), 1);
        QCOMPARE(app.extensionsFor(session, QStringLiteral("tabs")).size(), 1);
    }
};

QTEST_GUILESS_MAIN(TestLambentModule)
#include "test_lambent_module.moc"
