// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "BarController.h"
#include "ControlCenterController.h"
#include "FocusedScreenProvider.h"
#include "WindowEntries.h"

#include <QGuiApplication>
#include <QScreen>
#include <QTest>

using namespace PhosphorShellApp;

class TestFocusedScreen : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void theCompositorNamesTheScreen()
    {
        QVERIFY(QGuiApplication::screens().size() >= 2);
        QScreen* other = QGuiApplication::screens().constLast();
        QVERIFY(other != QGuiApplication::primaryScreen());

        FocusedScreenProvider provider;
        QCOMPARE(provider.focused(), QGuiApplication::primaryScreen());
        QString output = other->name();
        provider.setFocusedOutput([&output] {
            return output;
        });
        QCOMPARE(provider.focused(), other);

        // The bar opens a panel without a chip there.
        BarController bar;
        QCOMPARE(bar.screenOf(nullptr), QGuiApplication::primaryScreen());
        bar.setFallbackScreen([&provider] {
            return provider.focused();
        });
        QCOMPARE(bar.screenOf(nullptr), other);

        ControlCenterController controlCenter;
        QCOMPARE(controlCenter.screenOf(nullptr), QGuiApplication::primaryScreen());
        controlCenter.setFallbackScreen([&provider] {
            return provider.focused();
        });
        QCOMPARE(controlCenter.screenOf(nullptr), other);

        // No answer, and a monitor that is gone.
        output.clear();
        QCOMPARE(provider.focused(), QGuiApplication::primaryScreen());
        output = QStringLiteral("GONE-1");
        QCOMPARE(provider.focused(), QGuiApplication::primaryScreen());
        output = other->name();
        provider.setFocusedOutput({});
        QCOMPARE(provider.focused(), QGuiApplication::primaryScreen());
    }

    // An empty workspace has no focused window.
    void theLastFocusCounts()
    {
        QScreen* other = QGuiApplication::screens().constLast();
        QString output = other->name();
        FocusedScreenProvider provider;
        provider.setFocusedOutput([&output] {
            return output;
        });
        provider.remember();
        output.clear();
        QCOMPARE(provider.focused(), other);
        // No focus does not take its place, and a new focus does.
        provider.remember();
        QCOMPARE(provider.focused(), other);
        output = QGuiApplication::primaryScreen()->name();
        provider.remember();
        output.clear();
        QCOMPARE(provider.focused(), QGuiApplication::primaryScreen());
        // The monitor goes.
        output = QStringLiteral("GONE-1");
        provider.remember();
        output.clear();
        QCOMPARE(provider.focused(), QGuiApplication::primaryScreen());
    }

    void theFocusedWindowTellsTheOutput()
    {
        const QString output = QStringLiteral("output");
        const QString outputs = QStringLiteral("outputs");
        const QString focused = QStringLiteral("focused");
        const QVariantMap first{{output, QStringLiteral("A")}, {focused, false}};
        QCOMPARE(WindowEntries::focusedOutput({}), QString());
        QCOMPARE(WindowEntries::focusedOutput({first}), QString());
        QCOMPARE(WindowEntries::focusedOutput({first, QVariantMap{{output, QStringLiteral("B")}, {focused, true}}}),
                 QStringLiteral("B"));
        QCOMPARE(WindowEntries::focusedOutput({QVariantMap{{outputs, QStringList{QString(), QStringLiteral("C")}},
                                                           {QStringLiteral("activated"), true}}}),
                 QStringLiteral("C"));
        // A window that closes does not count.
        QCOMPARE(WindowEntries::focusedOutput(
                     {QVariantMap{{output, QStringLiteral("B")}, {focused, true}, {QStringLiteral("closed"), true}}}),
                 QString());
    }
};

QTEST_MAIN(TestFocusedScreen)
#include "test_focused_screen.moc"
