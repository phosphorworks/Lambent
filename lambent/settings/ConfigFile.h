// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorFsLoader/SettingsFile.h>

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1StringView>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <utility>

namespace PhosphorFsLoader {
class SettingsFileWatcher;
}

namespace PhosphorShellApp {

/// One setting of a file: its place, what it can be, and its default.
struct ConfigRule
{
    enum class Kind : unsigned char {
        Boolean,
        /// A whole number from minimum to maximum.
        Integer,
        /// One of choices.
        Choice,
        /// Text with at most maximum characters.
        Text,
        /// A number from minimum to maximum. It has no default: without one in the file, its value is null.
        Number,
        /// A time of the day as text, for example "21:30".
        Time,
    };
    /// The key. In a group, the group comes first: "battery.lockTimeoutSec".
    QLatin1StringView path;
    Kind kind = Kind::Boolean;
    /// The default as a number: 0 or 1 for a Boolean, the index in choices for a Choice, and the minutes after midnight
    /// for a Time. A Text is empty.
    int fallback = 0;
    int minimum = 0;
    int maximum = 0;
    std::span<const QLatin1StringView> choices = {};
    /// The path of a number that this one must be less than. Its rule comes first in the table.
    QLatin1StringView below = {};
    /// The path of a value that this one must differ from. Its rule comes first in the table.
    QLatin1StringView unlike = {};

    [[nodiscard]] QJsonValue defaultValue() const;
};

/// A JSON file with settings that the user can edit by hand, and the values that the shell takes from it.
///
/// The table of rules tells what the file can hold. A value that is not valid keeps the one from before, and every
/// other change counts. A file that cannot be read changes nothing. Without a value in the file, a setting has its
/// default. A save keeps what the user wrote beside its setting, also a mistake.
class ConfigFile final : public QObject
{
    Q_OBJECT
public:
    /// Why a save failed. Nothing changed then, in the file or in the shell.
    struct SaveError
    {
        enum class Kind : unsigned char {
            WrongValue,
            NotSaved
        };
        Kind kind = Kind::NotSaved;
        QString reason;
        /// The file has a mistake that only the user can remove.
        bool isFileFaulty = false;
    };

    /// Reads the file. @p rules must outlive this object. An empty @p path keeps the settings only in memory.
    ConfigFile(QString path, std::span<const ConfigRule> rules, QObject* parent = nullptr);
    ~ConfigFile() override;

    [[nodiscard]] const QString& path() const;
    [[nodiscard]] std::span<const ConfigRule> rules() const;

    /// The value in use. @p path must be the path of a rule.
    [[nodiscard]] QJsonValue value(QLatin1StringView path) const;
    /// True when the value in use comes from the file.
    [[nodiscard]] bool isSaved(QLatin1StringView path) const;
    /// True when the user has a value for one setting or more. A value from the file still counts after a wrong edit.
    [[nodiscard]] bool hasSavedValues() const;

    /// Writes one setting. A number that must be less than it goes down with it.
    [[nodiscard]] std::expected<void, SaveError> save(QLatin1StringView path, const QJsonValue& value);
    /// Writes several settings with one write, or none of them. An undefined value takes its setting out of the file.
    using Change = std::pair<QLatin1StringView, QJsonValue>;
    [[nodiscard]] std::expected<void, SaveError> save(const QList<Change>& changes);
    /// Takes one setting out of the file, so it has its default.
    [[nodiscard]] std::expected<void, SaveError> reset(QLatin1StringView path);

    /// Reads the file now. It sends no message to the user.
    void load();

    /// Follows the edits of the user from now on, with one fileMistake() for each save with a mistake. Connect to it
    /// first: a mistake that is in the file now is told too.
    void followFile();
    /// While the file is held, for example because the session is locked, its changes and their messages wait.
    /// A save() in that time takes the other values of the file too, and only their message still waits.
    void setFileHeld(bool held);

    /// What was wrong in the file at the last read.
    [[nodiscard]] QList<PhosphorFsLoader::SettingsFileMistake> mistakes() const;
    /// What is wrong in the file now. It changes no setting.
    [[nodiscard]] QList<PhosphorFsLoader::SettingsFileMistake> check() const;

Q_SIGNALS:
    /// These settings have another value, or they went into the file or out of it.
    void changed(const QStringList& paths);
    /// The shell took an edit or a removal of the file by the user. The values can be the same as before.
    void editTaken();
    /// mistakes() has another content.
    void mistakesChanged();
    /// A translated text for the user, with the name of the file and the reason.
    void fileMistake(const QString& message);

private:
    struct Read;
    /// The settings of one file, as the rules see them.
    struct Settings
    {
        /// The value of each path.
        QJsonObject values;
        QStringList saved;
        /// The entry in the file is wrong now, and the value in use is the one that the file had before.
        QStringList kept;
        /// One reason for each value that is not valid.
        QStringList reasons;
    };

    [[nodiscard]] const ConfigRule& ruleOf(QLatin1StringView path) const;
    [[nodiscard]] Read readFile() const;
    /// The settings in @p root. A value that is not valid is the one in use.
    [[nodiscard]] Settings settingsOf(const QJsonObject& root) const;
    /// An undefined value takes its setting out of the file.
    [[nodiscard]] std::expected<void, SaveError> write(const QList<Change>& changes);
    void take(Settings settings);
    void takeMistake(const PhosphorFsLoader::SettingsFileMistake& mistake);
    void takeRead(const Read& read);
    void onFileRead();
    void onFileRemoved();
    void onFileMistake(const PhosphorFsLoader::SettingsFileMistake& mistake);
    void tellMistakes();
    void compareMistakes();

    QString m_path;
    std::span<const ConfigRule> m_rules;
    Settings m_settings;
    /// The bytes of the file at the last read or write. No value: there was none, or it was not readable.
    std::optional<QByteArray> m_text;
    /// What mistakesChanged() told last.
    QList<PhosphorFsLoader::SettingsFileMistake> m_knownMistakes;
    /// Why the file cannot be read.
    std::optional<PhosphorFsLoader::SettingsFileMistake> m_unreadable;
    std::unique_ptr<PhosphorFsLoader::SettingsFileWatcher> m_watcher;
    /// The settings come from a file, or from a file that was not there.
    bool m_hasRead = false;
    /// The first read of the watch is over, so a mistake is an edit.
    bool m_hasFollowed = false;
    /// The watch did not tell the last write of this object yet.
    bool m_isOwnWrite = false;
    /// A save took an edit of the user during a hold, so the mistakes of that edit have no message yet.
    bool m_isUntold = false;
    bool m_isHeld = false;
};

} // namespace PhosphorShellApp
