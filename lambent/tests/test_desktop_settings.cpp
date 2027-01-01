// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// Each setting of the desktop goes into its file, and comes back from it.

#include "DesktopSettings.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaEnum>
#include <QMetaProperty>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using PhosphorShellApp::DesktopSettings;

class TestDesktopSettings : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_folder;

    [[nodiscard]] QString path() const
    {
        return m_folder->filePath(QStringLiteral("desktop.json"));
    }
    [[nodiscard]] QJsonObject saved() const
    {
        QFile file(path());
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    }

private Q_SLOTS:
    void init()
    {
        m_folder = std::make_unique<QTemporaryDir>();
    }

    void eachSetting_data()
    {
        QTest::addColumn<QByteArray>("property");
        QTest::addColumn<QString>("key");
        QTest::addColumn<QVariant>("before");
        QTest::addColumn<QVariant>("after");
        QTest::addColumn<QJsonValue>("inFile");
        const auto row = [](const char* property, const char* key, const QVariant& before, const QVariant& after,
                            const QJsonValue& inFile) {
            QTest::newRow(property) << QByteArray(property) << QString::fromLatin1(key) << before << after << inFile;
        };
        row("iconSize", "iconSize", int(DesktopSettings::IconSize::Medium), int(DesktopSettings::IconSize::Large),
            QStringLiteral("large"));
        row("sortKey", "sortBy", int(DesktopSettings::SortKey::Name), int(DesktopSettings::SortKey::Date),
            QStringLiteral("date"));
        row("reverseOrder", "reverseOrder", false, true, true);
        row("foldersFirst", "foldersFirst", true, false, false);
        row("arrangeAutomatically", "arrangeAutomatically", false, true, true);
        row("alignToGrid", "alignToGrid", true, false, false);
        row("lockPlaces", "lockPlaces", false, true, true);
        row("previews", "previews", true, false, false);
        row("trashShown", "showTrash", true, false, false);
        row("iconsShown", "showIcons", true, false, false);
    }
    void eachSetting()
    {
        QFETCH(QByteArray, property);
        QFETCH(QString, key);
        QFETCH(QVariant, before);
        QFETCH(QVariant, after);
        QFETCH(QJsonValue, inFile);
        DesktopSettings settings(path());
        QSignalSpy changes(&settings, &DesktopSettings::changed);
        const auto value = [&property](const DesktopSettings& of) {
            const QVariant read = of.property(property.constData());
            return read.typeId() == QMetaType::Bool ? read : QVariant(read.toInt());
        };
        QCOMPARE(value(settings), before);
        QVERIFY(settings.setProperty(property.constData(), before));
        QCOMPARE(changes.size(), 0);
        QVERIFY(!QFile::exists(path()));
        QVERIFY(settings.setProperty(property.constData(), after));
        QCOMPARE(value(settings), after);
        QCOMPARE(changes.size(), 1);
        QCOMPARE(saved(), (QJsonObject{{key, inFile}}));
        QCOMPARE(value(DesktopSettings(path())), after);
    }

    /// The numbers of the enums are the places in the table.
    void eachChoice()
    {
        DesktopSettings settings(path());
        const auto check = [&](const char* property, const QString& key) {
            const QMetaEnum values =
                settings.metaObject()->property(settings.metaObject()->indexOfProperty(property)).enumerator();
            // The last one is no default, so each one of them is written.
            for (int i = values.keyCount() - 1; i >= 0; --i) {
                settings.setProperty(property, values.value(i));
                QCOMPARE(saved()[key].toString(), QString::fromLatin1(values.key(i)).toLower());
            }
        };
        check("sortKey", QStringLiteral("sortBy"));
        check("iconSize", QStringLiteral("iconSize"));
    }

    /// QML can give any number.
    void aNumberThatIsNoChoice()
    {
        DesktopSettings settings(path());
        QSignalSpy failures(&settings, &DesktopSettings::notSaved);
        for (const int number : {-1, 4, 1000}) {
            settings.setSortKey(DesktopSettings::SortKey(number));
            settings.setIconSize(DesktopSettings::IconSize(number));
        }
        QVERIFY(!QFile::exists(path()));
        QCOMPARE(failures.size(), 0);
    }

    /// The value stays as the file has it, and the user hears why.
    void aFileThatCannotBeWritten_data()
    {
        // Qt calls this before init(), so there is no folder yet.
        QTest::addColumn<QString>("suffix");
        QTest::newRow("faulty file") << QString();
        // A folder that root cannot make either.
        QTest::newRow("no folder") << QStringLiteral("/desktop.json");
    }
    void aFileThatCannotBeWritten()
    {
        QFETCH(const QString, suffix);
        const QByteArray content = "{\"showTrash\": false";
        QFile file(path());
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(content) == content.size());
        file.close();
        DesktopSettings settings(path() + suffix);
        QSignalSpy changes(&settings, &DesktopSettings::changed);
        QSignalSpy failures(&settings, &DesktopSettings::notSaved);
        settings.setIconsShown(false);
        QVERIFY(settings.iconsShown());
        QCOMPARE(changes.size(), 0);
        QCOMPARE(failures.size(), 1);
        QVERIFY(!failures.constFirst().constFirst().toString().isEmpty());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), content);
    }
};

QTEST_GUILESS_MAIN(TestDesktopSettings)
#include "test_desktop_settings.moc"
