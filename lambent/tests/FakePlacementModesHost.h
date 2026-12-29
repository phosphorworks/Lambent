// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorIpc/IpcRouter.h>

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

/// Stand-in for the `placement` IPC target in tests that exercise placement mode discovery.
class MockPlacementRootTarget final : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    Q_INVOKABLE QJsonObject status() const
    {
        return {{QStringLiteral("focusedWindow"), focusedWindow}};
    }

    Q_INVOKABLE QJsonArray windows() const
    {
        return {};
    }

    Q_INVOKABLE QJsonArray tiles(const QString& /*screen*/) const
    {
        return {};
    }

    Q_INVOKABLE QJsonArray shortcuts() const
    {
        return shortcutRows;
    }

Q_SIGNALS:
    void windowsChanged(const QJsonObject& change);
    void focusChanged(const QJsonObject& change);
    void tilesChanged(const QJsonObject& change);
    void shortcutsChanged();

public:
    QString focusedWindow;
    QJsonArray shortcutRows;
};

class MockPlacementScreensTarget final : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    Q_INVOKABLE QJsonArray list() const
    {
        return screens;
    }

Q_SIGNALS:
    void changed();

public:
    QJsonArray screens;
};

class MockPlacementAssignmentsTarget final : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    Q_INVOKABLE QJsonArray states() const
    {
        return stateRows;
    }

Q_SIGNALS:
    void changed(const QJsonObject& change);

public:
    QJsonArray stateRows;
};

class MockPlacementLayoutsTarget final : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    Q_INVOKABLE QJsonArray list() const
    {
        return {};
    }

Q_SIGNALS:
    void changed(const QJsonObject& change);
};

class MockPlacementStripTarget final : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    Q_INVOKABLE QJsonObject state(const QString& /*screen*/) const
    {
        return {};
    }

Q_SIGNALS:
    void changed(const QJsonObject& change);
};

class MockPlacementModesTarget final : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    Q_INVOKABLE QJsonObject list() const
    {
        return {{QStringLiteral("modes"), modes},
                {QStringLiteral("fallbackModeId"), QStringLiteral("snapping")},
                {QStringLiteral("hostCapabilities"), QJsonArray{}},
                {QStringLiteral("rejectedPlugins"), QJsonArray{}}};
    }

    Q_INVOKABLE QJsonObject state(const QString& screen, const QString& modeId) const
    {
        return {{QStringLiteral("modeId"), modeId},
                {QStringLiteral("screen"), screen},
                {QStringLiteral("active"), true},
                {QStringLiteral("enabled"), true},
                {QStringLiteral("state"), QJsonObject{}},
                {QStringLiteral("presets"), QJsonArray{}},
                {QStringLiteral("overviewActions"), QJsonArray{}}};
    }

Q_SIGNALS:
    void changed();
    void stateChanged(const QJsonObject& change);

public:
    QJsonArray modes;
};

/// Build a placement mode descriptor matching `modes.list()` wire format.
inline QJsonObject placementModeObject(const QString& id, const QString& name, const QString& icon, int order,
                                       const QStringList& activeScreens)
{
    return QJsonObject{{QStringLiteral("id"), id},
                       {QStringLiteral("name"), name},
                       {QStringLiteral("icon"), icon},
                       {QStringLiteral("order"), order},
                       {QStringLiteral("layoutSupport"), QStringLiteral("placement")},
                       {QStringLiteral("dragModel"), QStringLiteral("dragInsert")},
                       {QStringLiteral("shortcutScope"), id},
                       {QStringLiteral("enabled"), true},
                       {QStringLiteral("activeScreens"), QJsonArray::fromStringList(activeScreens)}};
}

/// Bundles all six placement IPC targets and an IpcRouter so the router stops before targets destroy.
struct FakePlacementModesHost
{
    MockPlacementRootTarget root;
    MockPlacementScreensTarget screens;
    MockPlacementAssignmentsTarget assignments;
    MockPlacementLayoutsTarget layouts;
    MockPlacementStripTarget strip;
    MockPlacementModesTarget modes;
    PhosphorIpc::IpcRouter router;

    ~FakePlacementModesHost()
    {
        stop();
    }

    [[nodiscard]] bool start(const QString& socketPath)
    {
        return router.registerTarget(QStringLiteral("placement"), &root)
            && router.registerTarget(QStringLiteral("screens"), &screens)
            && router.registerTarget(QStringLiteral("assignments"), &assignments)
            && router.registerTarget(QStringLiteral("layouts"), &layouts)
            && router.registerTarget(QStringLiteral("strip"), &strip)
            && router.registerTarget(QStringLiteral("modes"), &modes) && router.start(socketPath);
    }

    void stop()
    {
        router.stop();
    }
};
