// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ConfigFile.h"

#include <PhosphorFsLoader/SettingsFileWatcher.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QPointer>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <utility>

namespace PhosphorShellApp {

using PhosphorFsLoader::SettingsFallback;
using PhosphorFsLoader::SettingsFileMistake;

namespace {

Q_LOGGING_CATEGORY(lcConfigFile, "lambent.config", QtWarningMsg)

constexpr qint64 kMaxFileBytes = 64 * 1024;

/// The group of a path, or an empty text for a key at the top.
[[nodiscard]] QLatin1StringView groupOf(QLatin1StringView path)
{
    const qsizetype dot = path.indexOf(QLatin1Char('.'));
    return dot < 0 ? QLatin1StringView() : path.first(dot);
}

[[nodiscard]] QLatin1StringView keyOf(QLatin1StringView path)
{
    return path.sliced(path.indexOf(QLatin1Char('.')) + 1);
}

[[nodiscard]] QJsonValue rawValue(const QJsonObject& root, QLatin1StringView path)
{
    const QLatin1StringView group = groupOf(path);
    return group.isEmpty() ? root.value(path) : root.value(group).toObject().value(keyOf(path));
}

void setRawValue(QJsonObject& root, QLatin1StringView path, const QJsonValue& value)
{
    const auto put = [&value](QJsonObject& object, QLatin1StringView key) {
        if (value.isUndefined()) {
            object.remove(key);
        } else {
            object.insert(key, value);
        }
    };
    const QLatin1StringView group = groupOf(path);
    if (group.isEmpty()) {
        put(root, path);
        return;
    }
    QJsonObject members = root.value(group).toObject();
    put(members, keyOf(path));
    if (members.isEmpty()) {
        root.remove(group);
    } else {
        root.insert(group, members);
    }
}

[[nodiscard]] bool isInteger(const QJsonValue& value, int minimum, int maximum)
{
    const double number = value.toDouble();
    return value.isDouble() && number >= minimum && number <= maximum && number == std::trunc(number);
}

/// The reason why @p value is not valid for @p rule. @p maximum is the greatest number that it can have now.
[[nodiscard]] std::optional<QString> reasonOf(const ConfigRule& rule, const QJsonValue& value, int maximum)
{
    const QString path = rule.path;
    switch (rule.kind) {
    case ConfigRule::Kind::Boolean:
        if (!value.isBool()) {
            return ConfigFile::tr("%1 must be true or false").arg(path);
        }
        break;
    case ConfigRule::Kind::Integer:
        if (!isInteger(value, rule.minimum, maximum)) {
            return ConfigFile::tr("%1 must be a whole number from %2 to %3").arg(path).arg(rule.minimum).arg(maximum);
        }
        break;
    case ConfigRule::Kind::Choice:
        if (!value.isString() || !std::ranges::contains(rule.choices, value.toString())) {
            QStringList names;
            for (const QLatin1StringView choice : rule.choices) {
                names.append(choice);
            }
            return ConfigFile::tr("%1 must be one of: %2").arg(path, names.join(QLatin1String(", ")));
        }
        break;
    case ConfigRule::Kind::Text:
        if (!value.isString() || value.toString().size() > maximum) {
            return ConfigFile::tr("%1 must be a text with %2 characters at most").arg(path).arg(maximum);
        }
        break;
    }
    return std::nullopt;
}

} // namespace

QJsonValue ConfigRule::defaultValue() const
{
    switch (kind) {
    case Kind::Boolean:
        return fallback != 0;
    case Kind::Integer:
        return fallback;
    case Kind::Choice:
        return QString(choices[std::size_t(fallback)]);
    case Kind::Text:
        break;
    }
    return QString();
}

/// What is on the disk.
struct ConfigFile::Read
{
    enum class State : unsigned char {
        Missing,
        Settings,
        /// It is empty, or it holds only spaces. This is a mistake too, but a save has nothing to lose there.
        Empty,
        /// The text is not JSON, or the file cannot be opened. The watch tells it after a wait.
        Faulty,
        /// The watch does not tell this.
        TooLarge,
    };
    State state = State::Missing;
    std::optional<QByteArray> text = {};
    QJsonObject root = {};
    SettingsFileMistake mistake = {};
};

ConfigFile::ConfigFile(QString path, std::span<const ConfigRule> rules, QObject* parent)
    : QObject(parent)
    , m_path(std::move(path))
    , m_rules(rules)
{
    for (const ConfigRule& rule : m_rules) {
        m_settings.values.insert(rule.path, rule.defaultValue());
    }
    load();
}

ConfigFile::~ConfigFile() = default;

const QString& ConfigFile::path() const
{
    return m_path;
}

std::span<const ConfigRule> ConfigFile::rules() const
{
    return m_rules;
}

const ConfigRule& ConfigFile::ruleOf(QLatin1StringView path) const
{
    const auto rule = std::ranges::find(m_rules, path, &ConfigRule::path);
    Q_ASSERT(rule != m_rules.end());
    return *rule;
}

QJsonValue ConfigFile::value(QLatin1StringView path) const
{
    Q_ASSERT(m_settings.values.contains(path));
    return m_settings.values.value(path);
}

bool ConfigFile::isSaved(QLatin1StringView path) const
{
    return m_settings.saved.contains(path);
}

bool ConfigFile::hasSavedValues() const
{
    return !m_settings.saved.isEmpty() || !m_settings.kept.isEmpty();
}

ConfigFile::Read ConfigFile::readFile() const
{
    const QFileInfo info(m_path);
    if (m_path.isEmpty() || !info.exists()) {
        return {};
    }
    if (info.isFile() && info.size() > kMaxFileBytes) {
        return {.state = Read::State::TooLarge, .mistake = {0, tr("the file has more than 64 KiB")}};
    }
    QFile file(m_path);
    std::optional<QByteArray> text;
    if (info.isFile() && file.open(QIODevice::ReadOnly)) {
        text = file.readAll();
        if (file.error() != QFileDevice::NoError) {
            text.reset();
        }
    }
    const auto root = text ? PhosphorFsLoader::parseSettings(*text) : PhosphorFsLoader::readSettingsFile(m_path);
    if (!root) {
        return {.state = text && text->trimmed().isEmpty() ? Read::State::Empty : Read::State::Faulty,
                .text = text,
                .mistake = root.error()};
    }
    return {.state = Read::State::Settings, .text = text, .root = *root};
}

ConfigFile::Settings ConfigFile::settingsOf(const QJsonObject& root) const
{
    Settings settings;
    QStringList faultyGroups;
    const auto keep = [this, &settings](const ConfigRule& rule, const QJsonValue& value) {
        settings.values.insert(rule.path, value);
        if (m_settings.saved.contains(rule.path) || m_settings.kept.contains(rule.path)) {
            settings.kept.append(rule.path);
        }
    };
    for (const ConfigRule& rule : m_rules) {
        const int maximum =
            rule.below.isEmpty() ? rule.maximum : std::min(rule.maximum, settings.values.value(rule.below).toInt() - 1);
        const auto fit = [&rule, maximum](const QJsonValue& value) {
            return rule.kind == ConfigRule::Kind::Integer ? QJsonValue(std::min(value.toInt(), maximum)) : value;
        };
        const QString group = groupOf(rule.path);
        const QJsonValue raw = rawValue(root, rule.path);
        const bool isGroupFaulty = !group.isEmpty() && root.contains(group) && !root.value(group).isObject();
        if (isGroupFaulty) {
            if (!faultyGroups.contains(group)) {
                faultyGroups.append(group);
                settings.reasons.append(tr("%1 must be an object").arg(group));
            }
            keep(rule, fit(value(rule.path)));
        } else if (raw.isUndefined()) {
            settings.values.insert(rule.path, fit(rule.defaultValue()));
        } else if (const auto reason = reasonOf(rule, raw, maximum)) {
            settings.reasons.append(*reason);
            keep(rule, fit(value(rule.path)));
        } else {
            settings.values.insert(rule.path, raw);
            settings.saved.append(rule.path);
        }
    }
    return settings;
}

std::expected<void, ConfigFile::SaveError> ConfigFile::save(QLatin1StringView path, const QJsonValue& value)
{
    const ConfigRule& rule = ruleOf(path);
    if (const auto reason = reasonOf(rule, value, rule.maximum)) {
        return std::unexpected(SaveError{SaveError::Kind::WrongValue, *reason});
    }
    return write(rule, value);
}

std::expected<void, ConfigFile::SaveError> ConfigFile::reset(QLatin1StringView path)
{
    return write(ruleOf(path), QJsonValue(QJsonValue::Undefined));
}

std::expected<void, ConfigFile::SaveError> ConfigFile::write(const ConfigRule& rule, const QJsonValue& value)
{
    const auto notSaved = [this](const QString& reason) {
        qCWarning(lcConfigFile) << "the settings file" << m_path << "was not written:" << reason;
        return std::unexpected(SaveError{SaveError::Kind::NotSaved, reason});
    };
    const Read read = readFile();
    if (read.state == Read::State::Faulty || read.state == Read::State::TooLarge) {
        const QString name = QFileInfo(m_path).fileName();
        return notSaved(read.mistake.line > 0
                            ? tr("%1, line %2: %3").arg(name).arg(read.mistake.line).arg(read.mistake.reason)
                            : tr("%1: %2").arg(name, read.mistake.reason));
    }
    // The user edited the file, and the watch did not tell it yet. The mistakes of that edit need their message.
    const bool isEdited = m_watcher && read.state == Read::State::Settings && read.text != m_text;

    QJsonObject root = read.root;
    if (m_path.isEmpty()) {
        for (const ConfigRule& other : m_rules) {
            if (isSaved(other.path)) {
                setRawValue(root, other.path, this->value(other.path));
            }
        }
    }
    if (const QLatin1StringView group = groupOf(rule.path);
        !group.isEmpty() && root.contains(group) && !root.value(group).isObject()) {
        return notSaved(tr("%1: %2 must be an object").arg(QFileInfo(m_path).fileName(), group));
    }
    setRawValue(root, rule.path, value);
    const auto numberOf = [this, &root](QLatin1StringView path) {
        const ConfigRule& other = ruleOf(path);
        const QJsonValue raw = rawValue(root, path);
        if (raw.isUndefined()) {
            return other.fallback;
        }
        // Beside a wrong entry, the value in use counts, as in settingsOf().
        return isInteger(raw, other.minimum, other.maximum) ? raw.toInt() : this->value(path).toInt();
    };
    for (const ConfigRule& other : m_rules) {
        if (other.below == rule.path && !other.below.isEmpty()) {
            // The smaller number goes down with this one.
            const int maximum = numberOf(rule.path) - 1;
            const QJsonValue raw = rawValue(root, other.path);
            if (isInteger(raw, other.minimum, other.maximum) && raw.toInt() > maximum) {
                setRawValue(root, other.path, maximum);
            }
        }
    }
    if (!rule.below.isEmpty() && !value.isUndefined()) {
        if (const auto reason = reasonOf(rule, value, std::min(rule.maximum, numberOf(rule.below) - 1))) {
            return std::unexpected(SaveError{SaveError::Kind::WrongValue, *reason});
        }
    }

    if (root != read.root && !m_path.isEmpty()) {
        const QByteArray text = QJsonDocument(root).toJson(QJsonDocument::Indented);
        const QString folder = QFileInfo(m_path).absolutePath();
        if (!QDir().mkpath(folder)) {
            return notSaved(tr("the folder %1 cannot be made").arg(folder));
        }
        QSaveFile file(m_path);
        if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit()) {
            return notSaved(file.errorString());
        }
        m_text = text;
        m_isOwnWrite = true;
    } else {
        m_text = read.text;
        m_isOwnWrite = m_isOwnWrite || isEdited;
    }
    if (isEdited) {
        // In a hold, the message comes later, from the watch.
        m_isUntold = m_isHeld;
    } else if (m_watcher && !m_hasFollowed) {
        // A mistake from the start has no message yet.
        m_isUntold = true;
    }
    m_unreadable.reset();
    m_hasRead = true;
    const QPointer<ConfigFile> self(this);
    take(settingsOf(root));
    if (self && isEdited && !m_isHeld) {
        tellMistakes();
    }
    return {};
}

void ConfigFile::take(Settings settings)
{
    QStringList paths;
    for (const ConfigRule& rule : m_rules) {
        if (settings.values.value(rule.path) != m_settings.values.value(rule.path)
            || settings.saved.contains(rule.path) != m_settings.saved.contains(rule.path)
            || settings.kept.contains(rule.path) != m_settings.kept.contains(rule.path)) {
            paths.append(rule.path);
        }
    }
    m_settings = std::move(settings);
    if (!paths.isEmpty()) {
        Q_EMIT changed(paths);
    }
}

void ConfigFile::takeMistake(const SettingsFileMistake& mistake)
{
    m_unreadable = mistake;
    qCWarning(lcConfigFile) << "a mistake in the settings file" << m_path << "line" << mistake.line << mistake.reason;
}

void ConfigFile::takeRead(const Read& read)
{
    m_text = read.text;
    if (read.state != Read::State::Missing && read.state != Read::State::Settings) {
        takeMistake(read.mistake);
        return;
    }
    m_unreadable.reset();
    m_hasRead = true;
    Settings settings = settingsOf(read.root);
    for (const QString& reason : std::as_const(settings.reasons)) {
        qCWarning(lcConfigFile) << "a mistake in the settings file" << m_path << reason;
    }
    take(std::move(settings));
}

void ConfigFile::load()
{
    takeRead(readFile());
}

void ConfigFile::followFile()
{
    if (m_path.isEmpty() || m_watcher) {
        return;
    }
    using PhosphorFsLoader::SettingsFileWatcher;
    m_watcher = std::make_unique<SettingsFileWatcher>(m_path);
    connect(m_watcher.get(), &SettingsFileWatcher::settingsRead, this, &ConfigFile::onFileRead);
    connect(m_watcher.get(), &SettingsFileWatcher::fileRemoved, this, &ConfigFile::onFileRemoved);
    connect(m_watcher.get(), &SettingsFileWatcher::mistakeFound, this, &ConfigFile::onFileMistake);
    m_watcher->setHeld(m_isHeld);
    // A mistake from the start has no message yet, and the file can have changed since then.
    m_hasFollowed = mistakes().isEmpty();
    m_isOwnWrite = false;
    m_watcher->recheck();
}

void ConfigFile::setFileHeld(bool held)
{
    m_isHeld = held;
    if (m_watcher) {
        m_watcher->setHeld(held);
    }
}

QList<SettingsFileMistake> ConfigFile::mistakes() const
{
    if (m_unreadable) {
        return {*m_unreadable};
    }
    QList<SettingsFileMistake> mistakes;
    for (const QString& reason : m_settings.reasons) {
        mistakes.append({0, reason});
    }
    return mistakes;
}

QList<SettingsFileMistake> ConfigFile::check() const
{
    const Read read = readFile();
    if (read.state != Read::State::Missing && read.state != Read::State::Settings) {
        return {read.mistake};
    }
    QList<SettingsFileMistake> mistakes;
    for (const QString& reason : settingsOf(read.root).reasons) {
        mistakes.append({0, reason});
    }
    return mistakes;
}

void ConfigFile::onFileRead()
{
    const Read read = readFile();
    // The file changed again since the watch read it, and the watch tells that too.
    if (read.state != Read::State::Settings && read.state != Read::State::TooLarge) {
        return;
    }
    const bool isUntold = std::exchange(m_isUntold, false);
    if (std::exchange(m_isOwnWrite, false) && !isUntold && read.text && read.text == m_text) {
        m_hasFollowed = true;
        return;
    }
    const QPointer<ConfigFile> self(this);
    takeRead(read);
    if (self) {
        tellMistakes();
    }
}

void ConfigFile::onFileRemoved()
{
    m_hasFollowed = true;
    m_isOwnWrite = false;
    m_isUntold = false;
    if (const Read read = readFile(); read.state == Read::State::Missing) {
        takeRead(read);
    }
}

void ConfigFile::onFileMistake(const SettingsFileMistake& mistake)
{
    m_isOwnWrite = false;
    m_isUntold = false;
    // The next text is an edit, also when it is the one from before.
    m_text.reset();
    takeMistake(mistake);
    tellMistakes();
}

void ConfigFile::tellMistakes()
{
    const bool isEdit = std::exchange(m_hasFollowed, true);
    if (m_unreadable) {
        Q_EMIT fileMistake(PhosphorFsLoader::settingsFileMessage(
            m_path, *m_unreadable, m_hasRead ? SettingsFallback::Current : SettingsFallback::Defaults));
    } else if (!m_settings.reasons.isEmpty()) {
        Q_EMIT fileMistake(PhosphorFsLoader::settingsFileMessage(
            m_path, m_settings.reasons, isEdit ? SettingsFallback::Current : SettingsFallback::Defaults));
    }
}

} // namespace PhosphorShellApp
