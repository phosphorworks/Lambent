// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// Unit tests for PhosphorShellApp::FileChooserPortal over a private dbus-daemon.
// Covers OpenFile, SaveFile, directory mode, multiple selection, filters,
// queuing, Request.Close ownership, abortAll, validation, and malformed D-Bus calls.

#include "FileChooserPortal.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <memory>

namespace FileChooserTestSupport {

struct TestFilterRule
{
    quint32 type = 0;
    QString pattern;
};

struct TestFilter
{
    QString label;
    QList<TestFilterRule> rules;
};

using TestFilterList = QList<TestFilter>;

QDBusArgument& operator<<(QDBusArgument& argument, const TestFilterRule& rule)
{
    argument.beginStructure();
    argument << rule.type << rule.pattern;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, TestFilterRule& rule)
{
    argument.beginStructure();
    argument >> rule.type >> rule.pattern;
    argument.endStructure();
    return argument;
}

QDBusArgument& operator<<(QDBusArgument& argument, const TestFilter& filter)
{
    argument.beginStructure();
    argument << filter.label << filter.rules;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, TestFilter& filter)
{
    argument.beginStructure();
    argument >> filter.label >> filter.rules;
    argument.endStructure();
    return argument;
}

QByteArray portalBytePath(const QString& path)
{
    QByteArray out = QFile::encodeName(path);
    out.append('\0');
    return out;
}

QVariantMap demarshalMap(const QVariant& raw)
{
    if (raw.metaType().id() == QMetaType::QVariantMap) {
        return raw.toMap();
    }
    if (raw.canConvert<QDBusArgument>()) {
        return qdbus_cast<QVariantMap>(raw.value<QDBusArgument>());
    }
    return {};
}

bool demarshalFilter(const QVariant& raw, TestFilter* out)
{
    if (!out) {
        return false;
    }
    if (raw.canConvert<TestFilter>()) {
        *out = raw.value<TestFilter>();
        return true;
    }
    if (raw.canConvert<QDBusArgument>()) {
        const auto arg = raw.value<QDBusArgument>();
        arg >> *out;
        return true;
    }
    return false;
}

} // namespace FileChooserTestSupport

Q_DECLARE_METATYPE(FileChooserTestSupport::TestFilterRule)
Q_DECLARE_METATYPE(FileChooserTestSupport::TestFilter)
Q_DECLARE_METATYPE(FileChooserTestSupport::TestFilterList)

using namespace FileChooserTestSupport;

class TestFileChooserPortal : public QObject
{
    Q_OBJECT

private:
    QProcess m_daemon;
    QString m_address;
    std::unique_ptr<QDBusConnection> m_service;
    std::unique_ptr<QDBusConnection> m_client;
    std::unique_ptr<QDBusConnection> m_otherClient;
    std::unique_ptr<PhosphorShellApp::FileChooserPortal> m_portal;
    std::unique_ptr<QTemporaryDir> m_tempDir;

    const QString m_serviceName = QStringLiteral("org.freedesktop.impl.portal.desktop.testlambent");

    QDBusPendingCall callPortalMethod(QDBusConnection& conn, const QString& method, const QString& handlePath,
                                      const QString& title, const QVariantMap& options)
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kFileChooserInterface), method);
        msg << QVariant::fromValue(QDBusObjectPath(handlePath)) << QStringLiteral("org.example.App")
            << QStringLiteral("wayland:window-1") << title << options;
        return conn.asyncCall(msg);
    }

    QDBusPendingCall callPortalMethod(const QString& method, const QString& handlePath, const QString& title,
                                      const QVariantMap& options)
    {
        return callPortalMethod(*m_client, method, handlePath, title, options);
    }

    QDBusPendingCall callRequestClose(QDBusConnection& conn, const QString& handlePath)
    {
        QDBusMessage closeCall = QDBusMessage::createMethodCall(
            m_serviceName, handlePath, QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kRequestInterface),
            QStringLiteral("Close"));
        return conn.asyncCall(closeCall);
    }

private Q_SLOTS:
    void initTestCase()
    {
        qDBusRegisterMetaType<TestFilterRule>();
        qDBusRegisterMetaType<TestFilter>();
        qDBusRegisterMetaType<TestFilterList>();

        m_daemon.start(QStringLiteral(LAMBENT_DBUS_DAEMON),
                       {QStringLiteral("--config-file=" LAMBENT_TEST_BUS_CONFIG), QStringLiteral("--nofork"),
                        QStringLiteral("--print-address=1")});
        QVERIFY(m_daemon.waitForReadyRead());
        m_address = QString::fromUtf8(m_daemon.readLine()).trimmed();
        QVERIFY(!m_address.isEmpty());
    }

    void init()
    {
        m_service = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("filechooser-service")));
        m_client = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("filechooser-client")));
        m_otherClient = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("filechooser-other-client")));
        QVERIFY(m_service->isConnected());
        QVERIFY(m_client->isConnected());
        QVERIFY(m_otherClient->isConnected());

        m_tempDir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_tempDir->isValid());
        QVERIFY(QDir(m_tempDir->path()).mkdir(QStringLiteral("sub")));
        QFile f1(m_tempDir->filePath(QStringLiteral("alpha.png")));
        QVERIFY(f1.open(QIODevice::WriteOnly));
        f1.write("\x89PNG\r\n\x1a\n", 8);
        f1.close();
        QFile f2(m_tempDir->filePath(QStringLiteral("notes.txt")));
        QVERIFY(f2.open(QIODevice::WriteOnly));
        f2.write("hello");
        f2.close();

        m_portal = std::make_unique<PhosphorShellApp::FileChooserPortal>(*m_service, m_serviceName);
        QVERIFY(m_portal->registerPortal());
        QVERIFY(m_portal->isRegistered());
    }

    void cleanup()
    {
        m_portal.reset();
        m_otherClient.reset();
        m_client.reset();
        m_service.reset();
        QDBusConnection::disconnectFromBus(QStringLiteral("filechooser-other-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("filechooser-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("filechooser-service"));
        m_tempDir.reset();
    }

    void cleanupTestCase()
    {
        m_daemon.terminate();
        QVERIFY(m_daemon.waitForFinished());
    }

    void openFileMultipleWithFiltersReturnsUrisAndFilter()
    {
        const TestFilterList filters{
            TestFilter{QStringLiteral("PNG images"), {TestFilterRule{0u, QStringLiteral("*.png")}}},
            TestFilter{QStringLiteral("Text files"), {TestFilterRule{1u, QStringLiteral("text/plain")}}},
        };
        const QVariantMap options{
            {QStringLiteral("multiple"), true},
            {QStringLiteral("current_folder"), portalBytePath(m_tempDir->path())},
            {QStringLiteral("filters"), QVariant::fromValue(filters)},
            {QStringLiteral("current_filter"), QVariant::fromValue(filters.at(1))},
        };

        QDBusPendingCall pending = callPortalMethod(QStringLiteral("OpenFile"),
                                                    QStringLiteral("/org/freedesktop/portal/desktop/request/1/open1"),
                                                    QStringLiteral("Open docs"), options);
        QDBusPendingCallWatcher watcher(pending);
        QSignalSpy finishedSpy(&watcher, &QDBusPendingCallWatcher::finished);

        QTRY_VERIFY(m_portal->isActive());
        QCOMPARE(m_portal->mode(), QStringLiteral("open"));
        QCOMPARE(m_portal->title(), QStringLiteral("Open docs"));
        QCOMPARE(m_portal->multiple(), true);
        QCOMPARE(m_portal->model()->currentPath(), QFileInfo(m_tempDir->path()).canonicalFilePath());
        QCOMPARE(m_portal->model()->activeFilterIndex(), 1);
        QCOMPARE(m_portal->model()->filters().size(), 2);

        const QString p1 = m_tempDir->filePath(QStringLiteral("alpha.png"));
        const QString p2 = m_tempDir->filePath(QStringLiteral("notes.txt"));
        m_portal->acceptFiles({p1, p2});

        QTRY_COMPARE(finishedSpy.size(), 1);
        const QDBusMessage reply = pending.reply();
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 0u);

        const QVariantMap results = demarshalMap(reply.arguments().at(1));
        const QStringList expectedUris{
            QString::fromUtf8(QUrl::fromLocalFile(p1).toEncoded()),
            QString::fromUtf8(QUrl::fromLocalFile(p2).toEncoded()),
        };
        QCOMPARE(results.value(QStringLiteral("uris")).toStringList(), expectedUris);
        QVERIFY(results.contains(QStringLiteral("current_filter")));
        TestFilter returnedFilter;
        QVERIFY(demarshalFilter(results.value(QStringLiteral("current_filter")), &returnedFilter));
        QCOMPARE(returnedFilter.label, QStringLiteral("Text files"));
        QCOMPARE(returnedFilter.rules.size(), 1);
        QCOMPARE(returnedFilter.rules.at(0).type, 1u);
        QCOMPARE(returnedFilter.rules.at(0).pattern, QStringLiteral("text/plain"));
        QVERIFY(!m_portal->isActive());
        QCOMPARE(m_portal->lastOutcome(), QStringLiteral("accepted"));
    }

    void openDirectoryModeReturnsSelectedFolder()
    {
        const QVariantMap options{
            {QStringLiteral("directory"), true},
            {QStringLiteral("current_folder"), portalBytePath(m_tempDir->path())},
        };

        QDBusPendingCall pending = callPortalMethod(QStringLiteral("OpenFile"),
                                                    QStringLiteral("/org/freedesktop/portal/desktop/request/1/dir1"),
                                                    QStringLiteral("Pick folder"), options);
        QDBusPendingCallWatcher watcher(pending);
        QSignalSpy finishedSpy(&watcher, &QDBusPendingCallWatcher::finished);

        QTRY_VERIFY(m_portal->isActive());
        QCOMPARE(m_portal->mode(), QStringLiteral("folder"));
        QCOMPARE(m_portal->multiple(), false);

        // Wrong mode or non-directory targets are rejected without dismissing the dialog.
        m_portal->acceptFiles({m_tempDir->filePath(QStringLiteral("alpha.png"))});
        m_portal->acceptFolder(m_tempDir->filePath(QStringLiteral("alpha.png")));
        m_portal->acceptFolder(QStringLiteral("relative/sub"));
        QVERIFY(m_portal->isActive());

        const QString subDir = m_tempDir->filePath(QStringLiteral("sub"));
        m_portal->acceptFolder(subDir);

        QTRY_COMPARE(finishedSpy.size(), 1);
        const QDBusMessage reply = pending.reply();
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
        const QVariantMap results = demarshalMap(reply.arguments().at(1));
        QCOMPARE(results.value(QStringLiteral("uris")).toStringList(),
                 QStringList{QString::fromUtf8(QUrl::fromLocalFile(subDir).toEncoded())});
    }

    void saveFileDetectsExistingFileAndValidatesReplaceAndCollisions()
    {
        const QVariantMap options{
            {QStringLiteral("current_folder"), portalBytePath(m_tempDir->path())},
            {QStringLiteral("current_name"), QStringLiteral("notes.txt")},
        };

        QDBusPendingCall pending = callPortalMethod(QStringLiteral("SaveFile"),
                                                    QStringLiteral("/org/freedesktop/portal/desktop/request/1/save1"),
                                                    QStringLiteral("Save report"), options);
        QDBusPendingCallWatcher watcher(pending);
        QSignalSpy finishedSpy(&watcher, &QDBusPendingCallWatcher::finished);

        QTRY_VERIFY(m_portal->isActive());
        QCOMPARE(m_portal->mode(), QStringLiteral("save"));
        QCOMPARE(m_portal->model()->fileName(), QStringLiteral("notes.txt"));
        QCOMPARE(m_portal->model()->fileExists(), true);

        // Saving over an existing file without replace=true or onto a directory stays active.
        m_portal->acceptSave(QStringLiteral("notes.txt"), false);
        QVERIFY(m_portal->isActive());
        m_portal->acceptSave(QStringLiteral("sub"), true);
        QVERIFY(m_portal->isActive());
        m_portal->acceptFiles({m_tempDir->filePath(QStringLiteral("notes.txt"))});
        QVERIFY(m_portal->isActive());

        m_portal->acceptSave(QStringLiteral("notes.txt"), true);

        QTRY_COMPARE(finishedSpy.size(), 1);
        const QDBusMessage reply = pending.reply();
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
        const QVariantMap results = demarshalMap(reply.arguments().at(1));
        const QString expectedPath = QDir(m_portal->model()->currentPath()).filePath(QStringLiteral("notes.txt"));
        QCOMPARE(results.value(QStringLiteral("uris")).toStringList(),
                 QStringList{QString::fromUtf8(QUrl::fromLocalFile(expectedPath).toEncoded())});
    }

    void acceptFilesEnforcesSingleSelectionAndValidPaths()
    {
        const QVariantMap options{
            {QStringLiteral("multiple"), false},
            {QStringLiteral("current_folder"), portalBytePath(m_tempDir->path())},
        };

        QDBusPendingCall pending = callPortalMethod(QStringLiteral("OpenFile"),
                                                    QStringLiteral("/org/freedesktop/portal/desktop/request/1/single1"),
                                                    QStringLiteral("Single open"), options);
        QDBusPendingCallWatcher watcher(pending);
        QSignalSpy finishedSpy(&watcher, &QDBusPendingCallWatcher::finished);

        QTRY_VERIFY(m_portal->isActive());
        QCOMPARE(m_portal->multiple(), false);

        // Invalid entries alone do not finish the request.
        m_portal->acceptFiles({QStringLiteral("relative.txt"), m_tempDir->filePath(QStringLiteral("sub")),
                               m_tempDir->filePath(QStringLiteral("missing.txt"))});
        QVERIFY(m_portal->isActive());

        // When multiple is false, only the first valid file is returned.
        const QString p1 = m_tempDir->filePath(QStringLiteral("alpha.png"));
        const QString p2 = m_tempDir->filePath(QStringLiteral("notes.txt"));
        m_portal->acceptFiles({m_tempDir->filePath(QStringLiteral("sub")), p1, p2});

        QTRY_COMPARE(finishedSpy.size(), 1);
        const QDBusMessage reply = pending.reply();
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
        const QVariantMap results = demarshalMap(reply.arguments().at(1));
        QCOMPARE(results.value(QStringLiteral("uris")).toStringList(),
                 QStringList{QString::fromUtf8(QUrl::fromLocalFile(p1).toEncoded())});
    }

    void cancelReturnsResponseOne()
    {
        QDBusPendingCall pending = callPortalMethod(QStringLiteral("OpenFile"),
                                                    QStringLiteral("/org/freedesktop/portal/desktop/request/1/cancel1"),
                                                    QStringLiteral("Cancel me"), {});
        QDBusPendingCallWatcher watcher(pending);
        QSignalSpy finishedSpy(&watcher, &QDBusPendingCallWatcher::finished);

        QTRY_VERIFY(m_portal->isActive());
        m_portal->cancel();

        QTRY_COMPARE(finishedSpy.size(), 1);
        const QDBusMessage reply = pending.reply();
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 1u);
        QVERIFY(demarshalMap(reply.arguments().at(1)).isEmpty());
        QCOMPARE(m_portal->lastOutcome(), QStringLiteral("canceled"));
    }

    void requestCloseChecksCallerOwnershipAndReturnsResponseTwo()
    {
        const QString handle = QStringLiteral("/org/freedesktop/portal/desktop/request/1/close1");
        QDBusPendingCall pending = callPortalMethod(QStringLiteral("OpenFile"), handle, QStringLiteral("Close me"), {});
        QDBusPendingCallWatcher watcher(pending);
        QSignalSpy finishedSpy(&watcher, &QDBusPendingCallWatcher::finished);

        QTRY_VERIFY(m_portal->isActive());

        // Another client on the same bus cannot close someone else's request.
        QDBusPendingCall unauthorizedPending = callRequestClose(*m_otherClient, handle);
        QDBusPendingCallWatcher unauthorizedWatcher(unauthorizedPending);
        QSignalSpy unauthorizedSpy(&unauthorizedWatcher, &QDBusPendingCallWatcher::finished);
        QTRY_COMPARE(unauthorizedSpy.size(), 1);
        const QDBusMessage unauthorizedReply = unauthorizedPending.reply();
        QCOMPARE(unauthorizedReply.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(unauthorizedReply.errorName(), QDBusError::errorString(QDBusError::AccessDenied));
        QVERIFY(m_portal->isActive());
        QCOMPARE(finishedSpy.size(), 0);

        // The owning client can close the active request.
        QDBusPendingCall closePending = callRequestClose(*m_client, handle);
        QDBusPendingCallWatcher closeWatcher(closePending);
        QSignalSpy closeSpy(&closeWatcher, &QDBusPendingCallWatcher::finished);
        QTRY_COMPARE(closeSpy.size(), 1);
        QCOMPARE(closePending.reply().type(), QDBusMessage::ReplyMessage);

        QTRY_COMPARE(finishedSpy.size(), 1);
        const QDBusMessage reply = pending.reply();
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 2u);
        QVERIFY(demarshalMap(reply.arguments().at(1)).isEmpty());
        QVERIFY(!m_portal->isActive());
        QCOMPARE(m_portal->lastOutcome(), QStringLiteral("closed"));
    }

    void queuedRequestsActivateInOrderAndSupportQueuedClose()
    {
        const QString h1 = QStringLiteral("/org/freedesktop/portal/desktop/request/1/q1");
        const QString h2 = QStringLiteral("/org/freedesktop/portal/desktop/request/1/q2");
        const QString h3 = QStringLiteral("/org/freedesktop/portal/desktop/request/1/q3");
        const QVariantMap opts{{QStringLiteral("current_folder"), portalBytePath(m_tempDir->path())}};

        QDBusPendingCall p1 = callPortalMethod(QStringLiteral("OpenFile"), h1, QStringLiteral("First"), opts);
        QDBusPendingCallWatcher w1(p1);
        QSignalSpy s1(&w1, &QDBusPendingCallWatcher::finished);
        QTRY_VERIFY(m_portal->isActive());
        QCOMPARE(m_portal->title(), QStringLiteral("First"));

        QDBusPendingCall p2 = callPortalMethod(QStringLiteral("OpenFile"), h2, QStringLiteral("Second"), opts);
        QDBusPendingCallWatcher w2(p2);
        QSignalSpy s2(&w2, &QDBusPendingCallWatcher::finished);

        QDBusPendingCall p3 = callPortalMethod(QStringLiteral("OpenFile"), h3, QStringLiteral("Third"), opts);
        QDBusPendingCallWatcher w3(p3);
        QSignalSpy s3(&w3, &QDBusPendingCallWatcher::finished);

        // Allow queued calls to arrive on the service side.
        QTest::qWait(50);
        QCOMPARE(m_portal->title(), QStringLiteral("First"));

        // Unauthorized close of queued request h2 fails.
        QDBusPendingCall badClose = callRequestClose(*m_otherClient, h2);
        QDBusPendingCallWatcher badWatcher(badClose);
        QSignalSpy badSpy(&badWatcher, &QDBusPendingCallWatcher::finished);
        QTRY_COMPARE(badSpy.size(), 1);
        QCOMPARE(badClose.reply().type(), QDBusMessage::ErrorMessage);
        QCOMPARE(badClose.reply().errorName(), QDBusError::errorString(QDBusError::AccessDenied));

        // Owner closes queued request h2 without disturbing active request h1.
        QDBusPendingCall closeQ2 = callRequestClose(*m_client, h2);
        QDBusPendingCallWatcher closeQ2Watcher(closeQ2);
        QSignalSpy closeQ2Spy(&closeQ2Watcher, &QDBusPendingCallWatcher::finished);
        QTRY_COMPARE(closeQ2Spy.size(), 1);
        QCOMPARE(closeQ2.reply().type(), QDBusMessage::ReplyMessage);

        QTRY_COMPARE(s2.size(), 1);
        const QDBusMessage r2 = p2.reply();
        QCOMPARE(r2.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(r2.arguments().size(), 2);
        QCOMPARE(r2.arguments().at(0).toUInt(), 2u);
        QCOMPARE(m_portal->title(), QStringLiteral("First"));

        // Completing h1 activates h3.
        const QString alpha = m_tempDir->filePath(QStringLiteral("alpha.png"));
        m_portal->acceptFiles({alpha});
        QTRY_COMPARE(s1.size(), 1);
        QCOMPARE(p1.reply().type(), QDBusMessage::ReplyMessage);
        QCOMPARE(p1.reply().arguments().size(), 2);
        QCOMPARE(p1.reply().arguments().at(0).toUInt(), 0u);

        QTRY_COMPARE(m_portal->title(), QStringLiteral("Third"));
        m_portal->cancel();
        QTRY_COMPARE(s3.size(), 1);
        QCOMPARE(p3.reply().type(), QDBusMessage::ReplyMessage);
        QCOMPARE(p3.reply().arguments().size(), 2);
        QCOMPARE(p3.reply().arguments().at(0).toUInt(), 1u);
        QVERIFY(!m_portal->isActive());
    }

    void abortAllAndDestructorAbortActiveAndQueuedRequests()
    {
        const QString h1 = QStringLiteral("/org/freedesktop/portal/desktop/request/1/a1");
        const QString h2 = QStringLiteral("/org/freedesktop/portal/desktop/request/1/a2");

        QDBusPendingCall p1 = callPortalMethod(QStringLiteral("OpenFile"), h1, QStringLiteral("Active"), {});
        QDBusPendingCallWatcher w1(p1);
        QSignalSpy s1(&w1, &QDBusPendingCallWatcher::finished);
        QTRY_VERIFY(m_portal->isActive());

        QDBusPendingCall p2 = callPortalMethod(QStringLiteral("OpenFile"), h2, QStringLiteral("Queued"), {});
        QDBusPendingCallWatcher w2(p2);
        QSignalSpy s2(&w2, &QDBusPendingCallWatcher::finished);
        QTest::qWait(50);

        m_portal->abortAll();

        QTRY_COMPARE(s1.size(), 1);
        QTRY_COMPARE(s2.size(), 1);
        QCOMPARE(p1.reply().type(), QDBusMessage::ReplyMessage);
        QCOMPARE(p1.reply().arguments().size(), 2);
        QCOMPARE(p1.reply().arguments().at(0).toUInt(), 2u);
        QCOMPARE(p2.reply().type(), QDBusMessage::ReplyMessage);
        QCOMPARE(p2.reply().arguments().size(), 2);
        QCOMPARE(p2.reply().arguments().at(0).toUInt(), 2u);
        QVERIFY(!m_portal->isActive());

        // Destroying the portal also aborts pending active and queued requests cleanly.
        const QString h3 = QStringLiteral("/org/freedesktop/portal/desktop/request/1/d1");
        const QString h4 = QStringLiteral("/org/freedesktop/portal/desktop/request/1/d2");
        QDBusPendingCall p3 = callPortalMethod(QStringLiteral("OpenFile"), h3, QStringLiteral("ActiveDtor"), {});
        QDBusPendingCallWatcher w3(p3);
        QSignalSpy s3(&w3, &QDBusPendingCallWatcher::finished);
        QTRY_VERIFY(m_portal->isActive());

        QDBusPendingCall p4 = callPortalMethod(QStringLiteral("OpenFile"), h4, QStringLiteral("QueuedDtor"), {});
        QDBusPendingCallWatcher w4(p4);
        QSignalSpy s4(&w4, &QDBusPendingCallWatcher::finished);
        QTest::qWait(50);

        m_portal.reset();
        QTRY_COMPARE(s3.size(), 1);
        QTRY_COMPARE(s4.size(), 1);
        QCOMPARE(p3.reply().type(), QDBusMessage::ReplyMessage);
        QCOMPARE(p3.reply().arguments().size(), 2);
        QCOMPARE(p3.reply().arguments().at(0).toUInt(), 2u);
        QCOMPARE(p4.reply().type(), QDBusMessage::ReplyMessage);
        QCOMPARE(p4.reply().arguments().size(), 2);
        QCOMPARE(p4.reply().arguments().at(0).toUInt(), 2u);
    }

    void malformedDBusCallsAreRejectedSafely()
    {
        // Wrong argument count.
        {
            QDBusMessage badCount = QDBusMessage::createMethodCall(
                m_serviceName, QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kDesktopObjectPath),
                QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kFileChooserInterface),
                QStringLiteral("OpenFile"));
            badCount << QVariant::fromValue(QDBusObjectPath(QStringLiteral("/org/freedesktop/portal/desktop/req/bad")));
            QDBusPendingCall p = m_client->asyncCall(badCount);
            QDBusPendingCallWatcher w(p);
            QSignalSpy spy(&w, &QDBusPendingCallWatcher::finished);
            QTRY_COMPARE(spy.size(), 1);
            QCOMPARE(p.reply().type(), QDBusMessage::ErrorMessage);
            QCOMPARE(p.reply().errorName(), QDBusError::errorString(QDBusError::InvalidArgs));
        }

        // Handle path colliding with desktop object path.
        {
            QDBusPendingCall p =
                callPortalMethod(QStringLiteral("OpenFile"),
                                 QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kDesktopObjectPath),
                                 QStringLiteral("Bad"), {});
            QDBusPendingCallWatcher w(p);
            QSignalSpy spy(&w, &QDBusPendingCallWatcher::finished);
            QTRY_COMPARE(spy.size(), 1);
            QCOMPARE(p.reply().type(), QDBusMessage::ErrorMessage);
            QCOMPARE(p.reply().errorName(), QDBusError::errorString(QDBusError::InvalidArgs));
        }

        // Invalid filters option signature.
        {
            const QVariantMap badFilterOpts{{QStringLiteral("filters"), QStringLiteral("not-a-filter-list")}};
            QDBusPendingCall p = callPortalMethod(QStringLiteral("OpenFile"),
                                                  QStringLiteral("/org/freedesktop/portal/desktop/request/1/badf"),
                                                  QStringLiteral("Bad filter"), badFilterOpts);
            QDBusPendingCallWatcher w(p);
            QSignalSpy spy(&w, &QDBusPendingCallWatcher::finished);
            QTRY_COMPARE(spy.size(), 1);
            QCOMPARE(p.reply().type(), QDBusMessage::ErrorMessage);
            QCOMPARE(p.reply().errorName(), QDBusError::errorString(QDBusError::InvalidArgs));
        }

        // Duplicate handle path rejected while first request is active.
        const QString dupHandle = QStringLiteral("/org/freedesktop/portal/desktop/request/1/dup");
        QByteArray embeddedNul = QFile::encodeName(m_tempDir->path());
        embeddedNul.append('\0');
        embeddedNul.append("ignored");
        embeddedNul.append('\0');
        const QVariantMap nulOpts{{QStringLiteral("current_folder"), embeddedNul}};

        QDBusPendingCall p1 =
            callPortalMethod(QStringLiteral("OpenFile"), dupHandle, QStringLiteral("Nul path"), nulOpts);
        QDBusPendingCallWatcher w1(p1);
        QSignalSpy s1(&w1, &QDBusPendingCallWatcher::finished);
        QTRY_VERIFY(m_portal->isActive());
        // Embedded NUL current_folder is ignored safely (falls back to home or root).
        QVERIFY(m_portal->model()->currentPath() != QFileInfo(m_tempDir->path()).canonicalFilePath());

        QDBusPendingCall pDup =
            callPortalMethod(QStringLiteral("OpenFile"), dupHandle, QStringLiteral("Duplicate"), {});
        QDBusPendingCallWatcher wDup(pDup);
        QSignalSpy sDup(&wDup, &QDBusPendingCallWatcher::finished);
        QTRY_COMPARE(sDup.size(), 1);
        QCOMPARE(pDup.reply().type(), QDBusMessage::ErrorMessage);
        QCOMPARE(pDup.reply().errorName(), QDBusError::errorString(QDBusError::InvalidArgs));

        m_portal->cancel();
        QTRY_COMPARE(s1.size(), 1);
        QCOMPARE(p1.reply().type(), QDBusMessage::ReplyMessage);
        QCOMPARE(p1.reply().arguments().size(), 2);
        QCOMPARE(p1.reply().arguments().at(0).toUInt(), 1u);
    }

    void interactiveOpenAndStatusWorkWithoutPortalCaller()
    {
        QVERIFY(m_portal->openInteractive(QStringLiteral("save"), m_tempDir->path(), QStringLiteral("Save copy"), false,
                                          QStringLiteral("notes.txt")));
        QVERIFY(m_portal->isActive());
        const QVariantMap st = m_portal->status();
        QCOMPARE(st.value(QStringLiteral("active")).toBool(), true);
        QCOMPARE(st.value(QStringLiteral("mode")).toString(), QStringLiteral("save"));
        QCOMPARE(st.value(QStringLiteral("fileExists")).toBool(), true);
        m_portal->cancel();
        QVERIFY(!m_portal->isActive());
    }
};

QTEST_MAIN(TestFileChooserPortal)
#include "test_file_chooser_portal.moc"
