// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ShellEffects.h"

#include <PhosphorWayland/BackgroundEffect.h>

#include <QList>
#include <QMetaObject>
#include <QPoint>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRect>
#include <QRectF>
#include <QRegion>
#include <QTest>
#include <QUrl>
#include <QVariant>
#include <QVariantList>

#include <memory>

class TestShellEffects final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void guardsNullWindowAndZeroSize()
    {
        QVERIFY(!PhosphorShellApp::ShellEffects::setOverviewRegions(nullptr, QRect(0, 0, 100, 32), 8));
        QVERIFY(!PhosphorShellApp::ShellEffects::setOverviewRegions(nullptr, QRect(0, 0, 100, 32),
                                                                    QRect(0, 40, 200, 200), {}, 8));
        QVERIFY(!PhosphorShellApp::ShellEffects::setBlurBehind(nullptr, QRect(0, 0, 100, 32)));

        QQuickItem detachedItem;
        QVERIFY(!PhosphorShellApp::ShellEffects::setOverviewRegions(&detachedItem, QRect(0, 0, 100, 32), 8));
        QVERIFY(!PhosphorShellApp::ShellEffects::setBlurBehind(&detachedItem, QRect(0, 0, 100, 32)));

        QQuickWindow zeroWindow;
        zeroWindow.resize(0, 0);
        QQuickItem zeroItem(zeroWindow.contentItem());
        QVERIFY(!PhosphorShellApp::ShellEffects::setOverviewRegions(&zeroItem, QRect(0, 0, 100, 32), 8));
    }

    void overviewRegionsMasksBarAndIgnoresLegacyWindowApertures()
    {
        auto* bg = PhosphorWayland::BackgroundEffect::instance();
        QVERIFY(bg != nullptr);

        QQuickWindow window;
        window.resize(1280, 720);
        QQuickItem item(window.contentItem());

        const QRect bar(16, 12, 1248, 40);
        QVERIFY(PhosphorShellApp::ShellEffects::setOverviewRegions(&item, bar, 8));
        const QRegion maskThreeArg = window.mask();
        const QRegion blurThreeArg = bg->blurRegion(&window);
        QVERIFY(!maskThreeArg.isEmpty());
        QVERIFY(!maskThreeArg.contains(QPoint(640, 32)));
        QVERIFY(maskThreeArg.contains(QPoint(640, 360)));
        QCOMPARE(blurThreeArg, maskThreeArg);

        // Compatibility 5-arg overload must match the 3-arg mask and blur region and ignore
        // preview/windows aperture inputs.
        const QRect legacyPreview(100, 100, 800, 500);
        const QVariantList legacyWindows{QRectF(150, 150, 300, 200)};
        QVERIFY(PhosphorShellApp::ShellEffects::setOverviewRegions(&item, bar, legacyPreview, legacyWindows, 8));
        const QRegion maskFiveArg = window.mask();
        const QRegion blurFiveArg = bg->blurRegion(&window);
        QCOMPARE(maskFiveArg, maskThreeArg);
        QCOMPARE(blurFiveArg, blurThreeArg);
        QVERIFY(maskFiveArg.contains(QPoint(250, 250)));
        QVERIFY(blurFiveArg.contains(QPoint(250, 250)));

        // Empty bar rect leaves the entire window visible and blurred.
        const QRegion fullBounds(QRect(0, 0, 1280, 720));
        QVERIFY(PhosphorShellApp::ShellEffects::setOverviewRegions(&item, QRect(), 0));
        QCOMPARE(window.mask(), fullBounds);
        QCOMPARE(bg->blurRegion(&window), fullBounds);

        // setBlurBehind sets and clears the blur region cleanly.
        QVERIFY(PhosphorShellApp::ShellEffects::setBlurBehind(&item, bar, QRect(), 8));
        const QRegion blurBar = bg->blurRegion(&window);
        QVERIFY(blurBar.contains(QPoint(640, 32)));
        QVERIFY(!blurBar.contains(QPoint(640, 360)));

        QVERIFY(PhosphorShellApp::ShellEffects::setBlurBehind(&item, QRect()));
        QVERIFY(bg->blurRegion(&window).isEmpty());
    }

    void qmlInvocationsMatchMaskAndBlurWithNoWarnings()
    {
        auto* bg = PhosphorWayland::BackgroundEffect::instance();
        QVERIFY(bg != nullptr);

        QList<QQmlError> warnings;
        PhosphorShellApp::ShellEffects effects;
        QQuickWindow window;
        window.resize(1280, 720);
        QQuickItem item(window.contentItem());

        QQmlEngine engine;
        QObject::connect(&engine, &QQmlEngine::warnings, this, [&warnings](const QList<QQmlError>& list) {
            warnings.append(list);
        });
        engine.rootContext()->setContextProperty(QStringLiteral("ShellEffects"), &effects);
        engine.rootContext()->setContextProperty(QStringLiteral("TestItem"), &item);

        QQmlComponent comp(&engine);
        comp.setData(
            QByteArrayLiteral("import QtQuick\n"
                              "QtObject {\n"
                              "    readonly property rect barRect: Qt.rect(16, 12, 1248, 40)\n"
                              "    function call2() { return ShellEffects.setOverviewRegions(TestItem, barRect); }\n"
                              "    function call3() { return ShellEffects.setOverviewRegions(TestItem, barRect, 8); }\n"
                              "    function call4() { return ShellEffects.setOverviewRegions(TestItem, barRect, "
                              "Qt.rect(0, 0, 0, 0), []); }\n"
                              "    function call5() { return ShellEffects.setOverviewRegions(TestItem, barRect, "
                              "Qt.rect(0, 0, 0, 0), [], 8); }\n"
                              "}\n"),
            QUrl(QStringLiteral("qrc:/test_shell_effects.qml")));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> helper(comp.create());
        QVERIFY(helper != nullptr);

        const QRect bar(16, 12, 1248, 40);
        QVERIFY(PhosphorShellApp::ShellEffects::setOverviewRegions(&item, bar, 0));
        const QRegion expectedRadius0 = window.mask();
        QVERIFY(PhosphorShellApp::ShellEffects::setOverviewRegions(&item, bar, 8));
        const QRegion expectedRadius8 = window.mask();
        QVERIFY(expectedRadius0 != expectedRadius8);

        struct CallCase
        {
            const char* methodName;
            QRegion expectedRegion;
        };
        const CallCase cases[] = {
            {"call2", expectedRadius0},
            {"call3", expectedRadius8},
            {"call4", expectedRadius0},
            {"call5", expectedRadius8},
        };
        for (const CallCase& c : cases) {
            QVariant ret;
            QVERIFY(QMetaObject::invokeMethod(helper.get(), c.methodName, Q_RETURN_ARG(QVariant, ret)));
            QCOMPARE(ret.toBool(), true);
            QCOMPARE(window.mask(), c.expectedRegion);
            QCOMPARE(bg->blurRegion(&window), c.expectedRegion);
        }
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.isEmpty() ? QString() : warnings.first().toString()));
    }
};

QTEST_MAIN(TestShellEffects)
#include "test_shell_effects.moc"
