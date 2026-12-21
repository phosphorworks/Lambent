// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "FileChooserPortal.h"

#include <QDBusArgument>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusVirtualObject>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QUrl>

#include <mutex>
#include <utility>

Q_LOGGING_CATEGORY(lcFileChooserPortal, "phosphorshell.filechooser")

namespace {

constexpr int kMaxFilters = 64;
constexpr int kMaxRulesPerFilter = 128;
constexpr int kMaxChoices = 32;
constexpr int kMaxOptionsPerChoice = 128;
constexpr int kMaxSaveFiles = 256;

struct PortalFilterRule
{
    quint32 type = 0;
    QString pattern;
};

struct PortalFilter
{
    QString label;
    QList<PortalFilterRule> rules;
};

using PortalFilterList = QList<PortalFilter>;

struct PortalStringPair
{
    QString first;
    QString second;
};

using PortalStringPairList = QList<PortalStringPair>;

struct PortalChoice
{
    QString id;
    QString label;
    PortalStringPairList options;
    QString initialValue;
};

using PortalChoiceList = QList<PortalChoice>;

} // namespace

Q_DECLARE_METATYPE(PortalFilterRule)
Q_DECLARE_METATYPE(PortalFilter)
Q_DECLARE_METATYPE(PortalFilterList)
Q_DECLARE_METATYPE(PortalStringPair)
Q_DECLARE_METATYPE(PortalStringPairList)
Q_DECLARE_METATYPE(PortalChoice)
Q_DECLARE_METATYPE(PortalChoiceList)

namespace {

QDBusArgument& operator<<(QDBusArgument& argument, const PortalFilterRule& rule)
{
    argument.beginStructure();
    argument << rule.type << rule.pattern;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, PortalFilterRule& rule)
{
    argument.beginStructure();
    argument >> rule.type >> rule.pattern;
    argument.endStructure();
    return argument;
}

QDBusArgument& operator<<(QDBusArgument& argument, const PortalFilter& filter)
{
    argument.beginStructure();
    argument << filter.label << filter.rules;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, PortalFilter& filter)
{
    argument.beginStructure();
    argument >> filter.label >> filter.rules;
    argument.endStructure();
    return argument;
}

QDBusArgument& operator<<(QDBusArgument& argument, const PortalStringPair& pair)
{
    argument.beginStructure();
    argument << pair.first << pair.second;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, PortalStringPair& pair)
{
    argument.beginStructure();
    argument >> pair.first >> pair.second;
    argument.endStructure();
    return argument;
}

QDBusArgument& operator<<(QDBusArgument& argument, const PortalChoice& choice)
{
    argument.beginStructure();
    argument << choice.id << choice.label << choice.options << choice.initialValue;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, PortalChoice& choice)
{
    argument.beginStructure();
    argument >> choice.id >> choice.label >> choice.options >> choice.initialValue;
    argument.endStructure();
    return argument;
}

QString decodePortalPath(const QVariant& raw)
{
    QByteArray bytes;
    if (raw.metaType().id() == QMetaType::QByteArray) {
        bytes = raw.toByteArray();
    } else if (raw.metaType().id() == QMetaType::QString) {
        const QString text = raw.toString();
        if (text.contains(QChar(0)) || !QDir::isAbsolutePath(text)) {
            return {};
        }
        return text;
    } else if (raw.canConvert<QDBusArgument>()) {
        const auto arg = raw.value<QDBusArgument>();
        if (arg.currentSignature() != QLatin1String("ay")) {
            return {};
        }
        arg >> bytes;
    } else {
        return {};
    }
    while (!bytes.isEmpty() && bytes.endsWith('\0')) {
        bytes.chop(1);
    }
    if (bytes.isEmpty() || bytes.contains('\0')) {
        return {};
    }
    const QString decoded = QFile::decodeName(bytes);
    if (!QDir::isAbsolutePath(decoded)) {
        return {};
    }
    return decoded;
}

bool demarshalOptions(const QVariant& raw, QVariantMap* out)
{
    if (!out) {
        return false;
    }
    if (raw.metaType().id() == QMetaType::QVariantMap) {
        *out = raw.toMap();
        return true;
    }
    if (raw.canConvert<QDBusArgument>()) {
        const auto arg = raw.value<QDBusArgument>();
        if (arg.currentSignature() != QLatin1String("a{sv}")) {
            return false;
        }
        *out = qdbus_cast<QVariantMap>(arg);
        return true;
    }
    return false;
}

PhosphorShellFilePicker::FileFilter toModelFilter(const PortalFilter& pf)
{
    PhosphorShellFilePicker::FileFilter out;
    out.label = pf.label;
    const qsizetype limit = std::min<qsizetype>(pf.rules.size(), kMaxRulesPerFilter);
    out.rules.reserve(limit);
    for (qsizetype i = 0; i < limit; ++i) {
        const PortalFilterRule& rule = pf.rules.at(i);
        if (rule.type > 1u) {
            continue;
        }
        const QString trimmed = rule.pattern.trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }
        const auto kind = rule.type == 1u ? PhosphorShellFilePicker::FilterRule::Kind::MimeType
                                          : PhosphorShellFilePicker::FilterRule::Kind::Glob;
        out.rules.append(PhosphorShellFilePicker::FilterRule{kind, trimmed});
    }
    return out;
}

PortalFilter toPortalFilter(const PhosphorShellFilePicker::FileFilter& mf)
{
    PortalFilter out;
    out.label = mf.label;
    out.rules.reserve(mf.rules.size());
    for (const PhosphorShellFilePicker::FilterRule& rule : mf.rules) {
        out.rules.append(PortalFilterRule{static_cast<quint32>(rule.kind), rule.pattern});
    }
    return out;
}

bool parseFiltersOption(const QVariant& raw, QList<PhosphorShellFilePicker::FileFilter>* out)
{
    if (!out) {
        return false;
    }
    out->clear();
    if (!raw.isValid()) {
        return true;
    }
    PortalFilterList list;
    if (raw.canConvert<PortalFilterList>()) {
        list = raw.value<PortalFilterList>();
    } else if (raw.canConvert<QDBusArgument>()) {
        const auto arg = raw.value<QDBusArgument>();
        if (arg.currentSignature() != QLatin1String("a(sa(us))")) {
            return false;
        }
        arg >> list;
    } else {
        return false;
    }
    const qsizetype limit = std::min<qsizetype>(list.size(), kMaxFilters);
    out->reserve(limit);
    for (qsizetype i = 0; i < limit; ++i) {
        PhosphorShellFilePicker::FileFilter converted = toModelFilter(list.at(i));
        if (!converted.label.isEmpty() || !converted.rules.isEmpty()) {
            out->append(std::move(converted));
        }
    }
    return true;
}

bool parseSingleFilterOption(const QVariant& raw, PhosphorShellFilePicker::FileFilter* out)
{
    if (!raw.isValid() || !out) {
        return false;
    }
    PortalFilter pf;
    if (raw.canConvert<PortalFilter>()) {
        pf = raw.value<PortalFilter>();
    } else if (raw.canConvert<QDBusArgument>()) {
        const auto arg = raw.value<QDBusArgument>();
        if (arg.currentSignature() != QLatin1String("(sa(us))")) {
            return false;
        }
        arg >> pf;
    } else {
        return false;
    }
    PhosphorShellFilePicker::FileFilter converted = toModelFilter(pf);
    if (converted.label.isEmpty() && converted.rules.isEmpty()) {
        return false;
    }
    *out = std::move(converted);
    return true;
}

bool parseChoicesOption(const QVariant& raw, QList<PhosphorShellApp::FileChooserPortal::ChoiceItem>* out)
{
    if (!out) {
        return false;
    }
    out->clear();
    if (!raw.isValid()) {
        return true;
    }
    PortalChoiceList list;
    if (raw.canConvert<PortalChoiceList>()) {
        list = raw.value<PortalChoiceList>();
    } else if (raw.canConvert<QDBusArgument>()) {
        const auto arg = raw.value<QDBusArgument>();
        if (arg.currentSignature() != QLatin1String("a(ssa(ss)s)")) {
            return false;
        }
        arg >> list;
    } else {
        return false;
    }

    const qsizetype limit = std::min<qsizetype>(list.size(), kMaxChoices);
    out->reserve(limit);
    QSet<QString> seenIds;
    for (qsizetype i = 0; i < limit; ++i) {
        const PortalChoice& src = list.at(i);
        const QString id = src.id.trimmed();
        if (id.isEmpty() || seenIds.contains(id)) {
            continue;
        }
        seenIds.insert(id);

        PhosphorShellApp::FileChooserPortal::ChoiceItem item;
        item.id = id;
        item.label = src.label.isEmpty() ? id : src.label;

        const qsizetype optLimit = std::min<qsizetype>(src.options.size(), kMaxOptionsPerChoice);
        item.options.reserve(optLimit);
        QSet<QString> seenOptIds;
        for (qsizetype j = 0; j < optLimit; ++j) {
            const PortalStringPair& opt = src.options.at(j);
            const QString optId = opt.first;
            if (optId.isEmpty() || seenOptIds.contains(optId)) {
                continue;
            }
            seenOptIds.insert(optId);
            item.options.append(PhosphorShellApp::FileChooserPortal::ChoiceOption{
                optId,
                opt.second.isEmpty() ? optId : opt.second,
            });
        }

        if (!src.options.isEmpty() && item.options.isEmpty()) {
            // Malformed dropdown choice whose options all had empty ids; skip rather than turning into a checkbox.
            continue;
        }

        if (item.options.isEmpty()) {
            item.selectedValue =
                (src.initialValue == QLatin1String("true")) ? QStringLiteral("true") : QStringLiteral("false");
        } else {
            QString initial = src.initialValue;
            bool matched = false;
            for (const auto& opt : item.options) {
                if (opt.id == initial) {
                    matched = true;
                    break;
                }
            }
            item.selectedValue = matched ? initial : item.options.first().id;
        }
        out->append(std::move(item));
    }
    return true;
}

bool parseSaveFilesOption(const QVariant& raw, QStringList* out)
{
    if (!out) {
        return false;
    }
    out->clear();
    if (!raw.isValid()) {
        return false;
    }

    QList<QByteArray> rawEntries;
    if (raw.metaType().id() == QMetaType::QByteArrayList) {
        rawEntries = raw.value<QByteArrayList>();
        if (rawEntries.size() > kMaxSaveFiles) {
            return false;
        }
    } else if (raw.canConvert<QDBusArgument>()) {
        const auto arg = raw.value<QDBusArgument>();
        if (arg.currentSignature() != QLatin1String("aay")) {
            return false;
        }
        bool overflow = false;
        arg.beginArray();
        while (!arg.atEnd()) {
            if (arg.currentSignature() != QLatin1String("ay")) {
                arg.endArray();
                return false;
            }
            QByteArray bytes;
            arg >> bytes;
            if (rawEntries.size() >= kMaxSaveFiles) {
                overflow = true;
            } else {
                rawEntries.append(std::move(bytes));
            }
        }
        arg.endArray();
        if (overflow) {
            return false;
        }
    } else {
        return false;
    }

    if (rawEntries.isEmpty()) {
        return false;
    }

    QSet<QString> seen;
    out->reserve(rawEntries.size());
    for (qsizetype i = 0; i < rawEntries.size(); ++i) {
        QByteArray bytes = rawEntries.at(i);
        while (!bytes.isEmpty() && bytes.endsWith('\0')) {
            bytes.chop(1);
        }
        if (bytes.isEmpty() || bytes.contains('\0')) {
            out->clear();
            return false;
        }
        const QString name = QFile::decodeName(bytes);
        if (!PhosphorShellFilePicker::FilePickerModel::isValidEntryName(name) || seen.contains(name)) {
            out->clear();
            return false;
        }
        seen.insert(name);
        out->append(name);
    }
    return true;
}

QString extractWaylandParentHandle(const QString& parentWindow)
{
    constexpr QLatin1String kWaylandPrefix("wayland:");
    if (parentWindow.startsWith(kWaylandPrefix)) {
        return parentWindow.mid(kWaylandPrefix.size()).trimmed();
    }
    return {};
}

QString desktopIntrospectionXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.FileChooser\">"
        "  <method name=\"OpenFile\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"title\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <method name=\"SaveFile\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"title\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <method name=\"SaveFiles\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"title\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "</interface>");
}

QString requestIntrospectionXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Request\">"
        "  <method name=\"Close\"/>"
        "</interface>");
}

} // namespace

namespace PhosphorShellApp {

class FileChooserPortal::DesktopVirtualObject final : public QDBusVirtualObject
{
public:
    explicit DesktopVirtualObject(FileChooserPortal* owner)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return desktopIntrospectionXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        return m_owner && m_owner->handleDesktopMessage(message);
    }

private:
    QPointer<FileChooserPortal> m_owner;
};

class FileChooserPortal::RequestVirtualObject final : public QDBusVirtualObject
{
public:
    RequestVirtualObject(FileChooserPortal* owner, QString handlePath)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
        , m_handlePath(std::move(handlePath))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return requestIntrospectionXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        if (message.interface() == QLatin1String(kRequestInterface) && message.member() == QLatin1String("Close")) {
            if (!m_owner) {
                return false;
            }
            const QString handlePath = m_handlePath;
            m_owner->handleRequestClose(handlePath, message);
            return true;
        }
        return false;
    }

private:
    QPointer<FileChooserPortal> m_owner;
    QString m_handlePath;
};

void FileChooserPortal::registerDBusTypes()
{
    static std::once_flag once;
    std::call_once(once, [] {
        qDBusRegisterMetaType<QByteArrayList>();
        qDBusRegisterMetaType<PortalFilterRule>();
        qDBusRegisterMetaType<PortalFilter>();
        qDBusRegisterMetaType<PortalFilterList>();
        qDBusRegisterMetaType<PortalStringPair>();
        qDBusRegisterMetaType<PortalStringPairList>();
        qDBusRegisterMetaType<PortalChoice>();
        qDBusRegisterMetaType<PortalChoiceList>();
    });
}

FileChooserPortal::FileChooserPortal(QObject* parent)
    : FileChooserPortal(QDBusConnection::sessionBus(), QString::fromLatin1(kDefaultServiceName), parent)
{
}

FileChooserPortal::FileChooserPortal(QDBusConnection connection, QString serviceName, QObject* parent)
    : QObject(parent)
    , m_connection(std::move(connection))
    , m_serviceName(std::move(serviceName))
{
    registerDBusTypes();
}

FileChooserPortal::~FileChooserPortal()
{
    abortPortalRequests(true, false);
    unregisterPortalInternal(false);
}

QString FileChooserPortal::desktopIntrospectionXml()
{
    return ::desktopIntrospectionXml();
}

void FileChooserPortal::setExternallyRegistered(bool registered)
{
    if (m_ownsDesktopRegistration || m_registered == registered) {
        return;
    }
    const QPointer<FileChooserPortal> guard(this);
    m_registered = registered;
    if (!registered) {
        abortPortalRequests(false, true);
    }
    if (guard) {
        Q_EMIT registeredChanged();
    }
}

bool FileChooserPortal::registerPortal()
{
    if (m_registered) {
        return true;
    }
    if (!m_connection.isConnected()) {
        qCWarning(lcFileChooserPortal) << "D-Bus connection is not open. FileChooser portal stays inert.";
        return false;
    }
    if (!m_serviceName.isEmpty() && !m_connection.registerService(m_serviceName)) {
        qCWarning(lcFileChooserPortal) << "Could not register D-Bus service" << m_serviceName
                                       << m_connection.lastError().message();
        return false;
    }
    m_desktopObject = std::make_unique<DesktopVirtualObject>(this);
    if (!m_connection.registerVirtualObject(QString::fromLatin1(kDesktopObjectPath), m_desktopObject.get(),
                                            QDBusConnection::SingleNode)) {
        qCWarning(lcFileChooserPortal) << "Could not register D-Bus object" << kDesktopObjectPath
                                       << m_connection.lastError().message();
        m_desktopObject.reset();
        if (!m_serviceName.isEmpty()) {
            m_connection.unregisterService(m_serviceName);
        }
        return false;
    }
    m_ownsDesktopRegistration = true;
    m_registered = true;
    Q_EMIT registeredChanged();
    return true;
}

void FileChooserPortal::unregisterPortal()
{
    abortPortalRequests(false, true);
    unregisterPortalInternal(true);
}

void FileChooserPortal::unregisterPortalInternal(bool emitSignals)
{
    if (!m_registered) {
        return;
    }
    if (m_ownsDesktopRegistration) {
        m_connection.unregisterObject(QString::fromLatin1(kDesktopObjectPath));
        m_desktopObject.reset();
        if (!m_serviceName.isEmpty()) {
            m_connection.unregisterService(m_serviceName);
        }
        m_ownsDesktopRegistration = false;
    }
    m_registered = false;
    if (emitSignals) {
        Q_EMIT registeredChanged();
    }
}

bool FileChooserPortal::isRegistered() const
{
    return m_registered;
}

bool FileChooserPortal::isActive() const
{
    return m_active != nullptr;
}

QString FileChooserPortal::mode() const
{
    return m_active ? m_active->mode : QStringLiteral("open");
}

QString FileChooserPortal::title() const
{
    return m_active ? m_active->title : QString();
}

bool FileChooserPortal::multiple() const
{
    return m_active ? m_active->multiple : false;
}

QString FileChooserPortal::acceptLabel() const
{
    return m_active ? m_active->acceptLabel : QString();
}

QString FileChooserPortal::appId() const
{
    return m_active ? m_active->appId : QString();
}

QString FileChooserPortal::parentWindow() const
{
    return m_active ? m_active->parentWindow : QString();
}

QVariantList FileChooserPortal::choices() const
{
    QVariantList out;
    if (!m_active) {
        return out;
    }
    out.reserve(m_active->choices.size());
    for (const ChoiceItem& choice : m_active->choices) {
        QVariantList options;
        options.reserve(choice.options.size());
        for (const ChoiceOption& opt : choice.options) {
            options.append(QVariantMap{
                {QStringLiteral("id"), opt.id},
                {QStringLiteral("label"), opt.label},
            });
        }
        out.append(QVariantMap{
            {QStringLiteral("id"), choice.id},
            {QStringLiteral("label"), choice.label},
            {QStringLiteral("options"), options},
            {QStringLiteral("value"), choice.selectedValue},
        });
    }
    return out;
}

QStringList FileChooserPortal::saveFiles() const
{
    return m_active ? m_active->saveFiles : QStringList{};
}

PhosphorShellFilePicker::FilePickerModel* FileChooserPortal::model()
{
    return &m_model;
}

const PhosphorShellFilePicker::FilePickerModel* FileChooserPortal::model() const
{
    return &m_model;
}

QString FileChooserPortal::lastOutcome() const
{
    return m_lastOutcome;
}

QStringList FileChooserPortal::lastResultPaths() const
{
    return m_lastResultPaths;
}

bool FileChooserPortal::openInteractive(const QString& mode, const QString& directory, const QString& title,
                                        bool multiple, const QString& initialFileName)
{
    if (m_active && m_active->isPortal) {
        return false;
    }
    if (m_active) {
        m_active.reset();
        Q_EMIT activeChanged();
    }

    auto request = std::make_unique<PendingRequest>();
    request->isPortal = false;
    request->mode = (mode == QLatin1String("save") || mode == QLatin1String("folder")) ? mode : QStringLiteral("open");
    request->title = title;
    request->multiple = (request->mode == QLatin1String("open")) && multiple;
    request->initialFolder = directory;
    request->initialFileName = initialFileName;

    activateRequest(std::move(request));
    return true;
}

bool FileChooserPortal::openInteractiveSaveFiles(const QStringList& fileNames, const QString& directory,
                                                 const QString& title)
{
    if (m_active && m_active->isPortal) {
        return false;
    }
    QStringList validNames;
    QSet<QString> seen;
    for (const QString& name : fileNames) {
        if (PhosphorShellFilePicker::FilePickerModel::isValidEntryName(name) && !seen.contains(name)) {
            seen.insert(name);
            validNames.append(name);
        }
    }
    if (validNames.isEmpty()) {
        return false;
    }
    if (m_active) {
        m_active.reset();
        Q_EMIT activeChanged();
    }

    auto request = std::make_unique<PendingRequest>();
    request->isPortal = false;
    request->mode = QStringLiteral("saveFiles");
    request->title = title;
    request->multiple = false;
    request->initialFolder = directory;
    request->saveFiles = std::move(validNames);

    activateRequest(std::move(request));
    return true;
}

void FileChooserPortal::setChoiceValue(const QString& id, const QString& value)
{
    if (!m_active || id.isEmpty()) {
        return;
    }
    for (ChoiceItem& choice : m_active->choices) {
        if (choice.id != id) {
            continue;
        }
        if (choice.options.isEmpty()) {
            choice.selectedValue = (value == QLatin1String("true")) ? QStringLiteral("true") : QStringLiteral("false");
            return;
        }
        for (const ChoiceOption& opt : choice.options) {
            if (opt.id == value) {
                choice.selectedValue = value;
                return;
            }
        }
        return;
    }
}

void FileChooserPortal::acceptFiles(const QStringList& paths)
{
    if (!m_active || m_active->mode != QLatin1String("open")) {
        return;
    }
    QStringList valid;
    for (const QString& path : paths) {
        if (path.isEmpty() || !QDir::isAbsolutePath(path)) {
            continue;
        }
        const QFileInfo info(path);
        if (!info.exists() || info.isDir()) {
            continue;
        }
        valid.append(path);
        if (!m_active->multiple) {
            break;
        }
    }
    if (valid.isEmpty()) {
        return;
    }
    finishActive(0u, valid, QStringLiteral("accepted"));
}

void FileChooserPortal::acceptSave(const QString& fileName, bool replace)
{
    if (!m_active || m_active->mode != QLatin1String("save")) {
        return;
    }
    const QString resolved = m_model.resolveSavePath(fileName);
    if (resolved.isEmpty()) {
        return;
    }
    const QFileInfo info(resolved);
    if (info.isDir()) {
        return;
    }
    if ((info.exists() || info.isSymLink()) && !replace) {
        return;
    }
    finishActive(0u, QStringList{resolved}, QStringLiteral("accepted"));
}

void FileChooserPortal::acceptSaveFiles(const QString& folderPath, bool replace)
{
    if (!m_active || m_active->mode != QLatin1String("saveFiles") || m_active->saveFiles.isEmpty()) {
        return;
    }
    const QString targetDir = folderPath.trimmed().isEmpty() ? m_model.currentPath() : folderPath.trimmed();
    if (targetDir.isEmpty() || !QDir::isAbsolutePath(targetDir) || !QFileInfo(targetDir).isDir()) {
        return;
    }
    QDir dir(targetDir);
    QStringList resolvedPaths;
    resolvedPaths.reserve(m_active->saveFiles.size());
    for (const QString& name : m_active->saveFiles) {
        if (!PhosphorShellFilePicker::FilePickerModel::isValidEntryName(name)) {
            return;
        }
        const QString fullPath = dir.filePath(name);
        const QFileInfo info(fullPath);
        if (info.isDir()) {
            return;
        }
        if ((info.exists() || info.isSymLink()) && !replace) {
            return;
        }
        resolvedPaths.append(fullPath);
    }
    finishActive(0u, resolvedPaths, QStringLiteral("accepted"));
}

void FileChooserPortal::acceptFolder(const QString& path)
{
    if (!m_active || m_active->mode != QLatin1String("folder")) {
        return;
    }
    const QString target = path.trimmed().isEmpty() ? m_model.currentPath() : path.trimmed();
    if (target.isEmpty() || !QDir::isAbsolutePath(target) || !QFileInfo(target).isDir()) {
        return;
    }
    finishActive(0u, QStringList{target}, QStringLiteral("accepted"));
}

void FileChooserPortal::cancel()
{
    if (!m_active) {
        return;
    }
    finishActive(1u, {}, QStringLiteral("canceled"));
}

void FileChooserPortal::abort()
{
    if (!m_active) {
        return;
    }
    finishActive(2u, {}, QStringLiteral("closed"));
}

void FileChooserPortal::abortAll()
{
    abortPortalRequests(false, true);
}

void FileChooserPortal::abortPortalRequests(bool synchronous, bool emitSignals)
{
    auto queuedList = std::move(m_queue);
    m_queue.clear();
    for (auto& queued : queuedList) {
        if (queued && queued->isPortal) {
            sendPortalReply(*queued, 2u, {});
            unregisterRequestObject(*queued, synchronous);
        }
    }

    if (!m_active) {
        return;
    }
    if (emitSignals) {
        finishActive(2u, {}, QStringLiteral("closed"), false);
    } else {
        auto finished = std::move(m_active);
        if (finished->isPortal) {
            sendPortalReply(*finished, 2u, {});
            unregisterRequestObject(*finished, synchronous);
        }
    }
}

QVariantMap FileChooserPortal::status() const
{
    return QVariantMap{
        {QStringLiteral("active"), isActive()},
        {QStringLiteral("registered"), m_registered},
        {QStringLiteral("mode"), mode()},
        {QStringLiteral("title"), title()},
        {QStringLiteral("multiple"), multiple()},
        {QStringLiteral("parentWindow"), parentWindow()},
        {QStringLiteral("choices"), choices()},
        {QStringLiteral("saveFiles"), saveFiles()},
        {QStringLiteral("conflictingSaveFiles"), m_model.conflictingSaveFiles()},
        {QStringLiteral("currentPath"), m_model.currentPath()},
        {QStringLiteral("fileName"), m_model.fileName()},
        {QStringLiteral("fileExists"), m_model.fileExists()},
        {QStringLiteral("entryCount"), m_model.entries().size()},
        {QStringLiteral("lastOutcome"), m_lastOutcome},
        {QStringLiteral("lastResultPaths"), m_lastResultPaths},
    };
}

bool FileChooserPortal::hasHandlePath(const QString& handlePath) const
{
    if (m_active && m_active->handlePath == handlePath) {
        return true;
    }
    for (const auto& queued : m_queue) {
        if (queued && queued->handlePath == handlePath) {
            return true;
        }
    }
    return false;
}

bool FileChooserPortal::handleDesktopMessage(const QDBusMessage& message)
{
    if (message.interface() != QLatin1String(kFileChooserInterface)) {
        return false;
    }
    const QString member = message.member();
    const bool isOpen = (member == QLatin1String("OpenFile"));
    const bool isSave = (member == QLatin1String("SaveFile"));
    const bool isSaveFiles = (member == QLatin1String("SaveFiles"));
    if (!isOpen && !isSave && !isSaveFiles) {
        return false;
    }

    const QVariantList args = message.arguments();
    if (args.size() != 5) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Expected 5 arguments for FileChooser method")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    if (handlePath.isEmpty() || !handlePath.startsWith(QLatin1Char('/'))
        || handlePath == QLatin1String(kDesktopObjectPath) || hasHandlePath(handlePath)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid request handle")));
        return true;
    }

    QVariantMap options;
    if (!demarshalOptions(args.at(4), &options)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid options map")));
        return true;
    }

    if (m_active && m_active->isPortal && m_queue.size() >= kMaxQueuedRequests) {
        m_connection.send(message.createErrorReply(QDBusError::LimitsExceeded,
                                                   QStringLiteral("Too many pending file chooser requests")));
        return true;
    }

    const QString callerAppId = args.at(1).toString();
    const QString parentWindowId = args.at(2).toString().trimmed();
    const QString dialogTitle = args.at(3).toString();

    auto request = std::make_unique<PendingRequest>();
    request->isPortal = true;
    request->handlePath = handlePath;
    request->appId = callerAppId;
    request->parentWindow = parentWindowId;
    request->parentWindowHandle = extractWaylandParentHandle(parentWindowId);
    request->title = dialogTitle;
    request->acceptLabel = options.value(QStringLiteral("accept_label")).toString();
    request->message = message;
    request->message.setDelayedReply(true);

    if (isSaveFiles) {
        request->mode = QStringLiteral("saveFiles");
        request->multiple = false;
        request->initialFolder = decodePortalPath(options.value(QStringLiteral("current_folder")));
        if (!parseSaveFilesOption(options.value(QStringLiteral("files")), &request->saveFiles)) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or empty files option")));
            return true;
        }
    } else if (isSave) {
        request->mode = QStringLiteral("save");
        request->multiple = false;
        request->initialFolder = decodePortalPath(options.value(QStringLiteral("current_folder")));
        request->initialFileName = options.value(QStringLiteral("current_name")).toString();
        const QString currentFile = decodePortalPath(options.value(QStringLiteral("current_file")));
        if (!currentFile.isEmpty()) {
            const QFileInfo fi(currentFile);
            if (request->initialFolder.isEmpty()) {
                request->initialFolder = fi.absolutePath();
            }
            if (request->initialFileName.isEmpty()) {
                request->initialFileName = fi.fileName();
            }
        }
    } else {
        const bool directory = options.value(QStringLiteral("directory"), false).toBool();
        request->mode = directory ? QStringLiteral("folder") : QStringLiteral("open");
        request->multiple = !directory && options.value(QStringLiteral("multiple"), false).toBool();
        request->initialFolder = decodePortalPath(options.value(QStringLiteral("current_folder")));
    }

    if (!parseChoicesOption(options.value(QStringLiteral("choices")), &request->choices)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid choices option")));
        return true;
    }

    if (!isSaveFiles) {
        if (!parseFiltersOption(options.value(QStringLiteral("filters")), &request->filters)) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid filters option")));
            return true;
        }
        PhosphorShellFilePicker::FileFilter currentFilter;
        if (parseSingleFilterOption(options.value(QStringLiteral("current_filter")), &currentFilter)) {
            const qsizetype found = request->filters.indexOf(currentFilter);
            if (found >= 0) {
                request->activeFilterIndex = static_cast<int>(found);
            } else if (request->filters.size() < kMaxFilters) {
                request->filters.prepend(currentFilter);
                request->activeFilterIndex = 0;
            }
        }
    }

    auto reqObj = std::make_unique<RequestVirtualObject>(this, handlePath);
    if (!m_connection.registerVirtualObject(handlePath, reqObj.get(), QDBusConnection::SingleNode)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Could not register request handle")));
        return true;
    }
    reqObj->setParent(this);
    request->requestObject = reqObj.release();

    // Close any interactive IPC session without a portal caller so application requests take precedence.
    if (m_active && !m_active->isPortal) {
        m_active.reset();
        Q_EMIT activeChanged();
    }

    if (!m_active) {
        activateRequest(std::move(request));
    } else {
        m_queue.push_back(std::move(request));
    }
    return true;
}

void FileChooserPortal::handleRequestClose(const QString& handlePath, const QDBusMessage& message)
{
    if (m_active && m_active->isPortal && m_active->handlePath == handlePath) {
        if (message.service() != m_active->message.service()) {
            m_connection.send(
                message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this request")));
            return;
        }
        m_connection.send(message.createReply());
        finishActive(2u, {}, QStringLiteral("closed"));
        return;
    }
    for (auto it = m_queue.begin(); it != m_queue.end(); ++it) {
        if (*it && (*it)->handlePath == handlePath) {
            if (message.service() != (*it)->message.service()) {
                m_connection.send(message.createErrorReply(QDBusError::AccessDenied,
                                                           QStringLiteral("Caller does not own this request")));
                return;
            }
            m_connection.send(message.createReply());
            auto queued = std::move(*it);
            m_queue.erase(it);
            sendPortalReply(*queued, 2u, {});
            unregisterRequestObject(*queued, false);
            return;
        }
    }
    m_connection.send(message.createReply());
}

void FileChooserPortal::activateRequest(std::unique_ptr<PendingRequest> request)
{
    m_active = std::move(request);
    m_model.setSaveFiles({});
    m_model.configure(m_active->mode, m_active->filters, m_active->activeFilterIndex, m_active->initialFolder,
                      m_active->initialFileName);
    m_model.setSaveFiles(m_active->saveFiles);

    Q_EMIT requestChanged();
    Q_EMIT activeChanged();
}

void FileChooserPortal::activateNext()
{
    if (m_active || m_queue.empty()) {
        return;
    }
    auto next = std::move(m_queue.front());
    m_queue.pop_front();
    activateRequest(std::move(next));
}

void FileChooserPortal::finishActive(quint32 responseCode, const QStringList& paths, const QString& outcome,
                                     bool advanceQueue)
{
    if (!m_active) {
        return;
    }
    const QPointer<FileChooserPortal> guard(this);
    auto finished = std::move(m_active);

    if (finished->isPortal) {
        sendPortalReply(*finished, responseCode, paths);
        unregisterRequestObject(*finished, false);
    }

    m_model.setSaveFiles({});
    m_lastOutcome = outcome;
    m_lastResultPaths = paths;
    Q_EMIT outcomeChanged();
    if (!guard) {
        return;
    }
    Q_EMIT activeChanged();
    if (!guard) {
        return;
    }
    Q_EMIT requestChanged();
    if (!guard) {
        return;
    }

    if (advanceQueue) {
        activateNext();
    }
}

void FileChooserPortal::sendPortalReply(const PendingRequest& request, quint32 responseCode,
                                        const QStringList& paths) const
{
    QVariantMap results;
    if (responseCode == 0u) {
        QStringList uris;
        uris.reserve(paths.size());
        for (const QString& path : paths) {
            uris.append(QString::fromUtf8(QUrl::fromLocalFile(path).toEncoded()));
        }
        results.insert(QStringLiteral("uris"), uris);

        const auto filters = m_model.structuredFilters();
        const int activeIdx = m_model.activeFilterIndex();
        if (request.mode != QLatin1String("saveFiles") && !filters.isEmpty() && activeIdx >= 0
            && activeIdx < filters.size()) {
            results.insert(QStringLiteral("current_filter"),
                           QVariant::fromValue(toPortalFilter(filters.at(activeIdx))));
        }

        if (!request.choices.isEmpty()) {
            PortalStringPairList chosen;
            chosen.reserve(request.choices.size());
            for (const ChoiceItem& choice : request.choices) {
                chosen.append(PortalStringPair{choice.id, choice.selectedValue});
            }
            results.insert(QStringLiteral("choices"), QVariant::fromValue(chosen));
        }
    }
    QDBusMessage reply = request.message.createReply();
    reply << responseCode << results;
    m_connection.send(reply);
}

void FileChooserPortal::unregisterRequestObject(PendingRequest& request, bool synchronous)
{
    if (request.requestObject && !request.handlePath.isEmpty()) {
        m_connection.unregisterObject(request.handlePath);
        RequestVirtualObject* obj = request.requestObject.data();
        request.requestObject = nullptr;
        if (!synchronous) {
            obj->deleteLater();
        }
    }
}

} // namespace PhosphorShellApp
