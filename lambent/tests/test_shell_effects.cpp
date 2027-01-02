// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ShellEffects.h"

#include <PhosphorWayland/BackgroundEffect.h>

#include <QPoint>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRect>
#include <QRegion>
#include <QTest>

class TestShellEffects final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void anItemWithoutAWindowIsRefused()
    {
        QVERIFY(!PhosphorShellApp::ShellEffects::setBlurBehind(nullptr, QRect(0, 0, 100, 32)));

        QQuickItem detachedItem;
        QVERIFY(!PhosphorShellApp::ShellEffects::setBlurBehind(&detachedItem, QRect(0, 0, 100, 32)));
    }

    void theBlurRegionIsSetAndCleared()
    {
        auto* bg = PhosphorWayland::BackgroundEffect::instance();
        QVERIFY(bg != nullptr);

        QQuickWindow window;
        window.resize(1280, 720);
        QQuickItem item(window.contentItem());

        const QRect bar(16, 12, 1248, 40);
        QVERIFY(PhosphorShellApp::ShellEffects::setBlurBehind(&item, bar, QRect(), 8));
        const QRegion blurBar = bg->blurRegion(&window);
        QVERIFY(blurBar.contains(QPoint(640, 32)));
        QVERIFY(!blurBar.contains(QPoint(640, 360)));

        // The second region alone.
        QVERIFY(PhosphorShellApp::ShellEffects::setBlurBehind(&item, QRect(), QRect(400, 200, 460, 300), 8));
        QVERIFY(bg->blurRegion(&window).contains(QPoint(640, 360)));
        QVERIFY(!bg->blurRegion(&window).contains(QPoint(640, 32)));

        QVERIFY(PhosphorShellApp::ShellEffects::setBlurBehind(&item, QRect()));
        QVERIFY(bg->blurRegion(&window).isEmpty());
    }
};

QTEST_MAIN(TestShellEffects)
#include "test_shell_effects.moc"
