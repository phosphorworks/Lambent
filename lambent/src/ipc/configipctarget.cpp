// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/ConfigIpcTarget.h"

#include "AppearanceTemplateFanout.h"
#include "ConfigFile.h"
#include "DesktopSettings.h"
#include "IdleController.h"
#include "PowerPolicyController.h"
#include "QuickSettingsController.h"
#include "SystemBellController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorShellNotifications/NotificationRulesModel.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QTimer>

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcEffect;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;
using PhosphorIpc::IpcResultInfo;

namespace {

const QString kIdle = QStringLiteral("idle");

QJsonObject entryOf(const QString& section, const QString& file, int line, const QString& reason)
{
    return {{QStringLiteral("section"), section},
            {QStringLiteral("file"), file},
            {QStringLiteral("line"), line},
            {QStringLiteral("reason"), reason}};
}

void append(QJsonArray& entries, const QString& section, const QString& file,
            const QList<PhosphorFsLoader::SettingsFileMistake>& mistakes)
{
    for (const auto& mistake : mistakes) {
        entries.append(entryOf(section, file, mistake.line, mistake.reason));
    }
}

/// The setting of Phosphor that has the effect of an idle time of the shell.
QString compositorSetting(QLatin1StringView path)
{
    if (path.endsWith(QLatin1StringView("lockTimeoutSec"))) {
        return QStringLiteral("session.idleLockTimeoutSec");
    }
    if (path.endsWith(QLatin1StringView("dpmsTimeoutSec"))) {
        return QStringLiteral("session.idleDpmsTimeoutSec");
    }
    return {};
}

} // namespace

std::vector<ConfigIpcTarget::Section> ConfigIpcTarget::sectionsOf(const ShellIpcContext& context)
{
    return {{.name = kIdle, .file = &context.idle->config()},
            {.name = QStringLiteral("power"), .file = &context.power->config()},
            {.name = QStringLiteral("bell"), .file = &context.bell->config()},
            {.name = QStringLiteral("desktop"), .file = &context.desktop->config()}};
}

QStringList ConfigIpcTarget::pathsOf(const std::vector<Section>& sections)
{
    QStringList paths;
    for (const Section& section : sections) {
        for (const ConfigRule& rule : section.file->rules()) {
            paths.append(section.name + u'.' + rule.path);
        }
    }
    return paths;
}

QList<IpcFunctionInfo> ConfigIpcTarget::functionTable(const std::vector<Section>& sections)
{
    const IpcArgumentInfo path{.name = QStringLiteral("path"),
                               .description = QStringLiteral("The section and the setting."),
                               .allowedValues = QJsonArray::fromStringList(pathsOf(sections))};
    const IpcErrorInfo writeFailed{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::WriteFailed),
                                   .description = QStringLiteral("The file was not written, or it has a mistake that "
                                                                 "the shell cannot read over.")};
    const IpcResultInfo mistakes{
        .description = QStringLiteral("The list is empty when nothing is wrong."),
        .fields = {{.name = QStringLiteral("section"),
                    .description = QStringLiteral("The settings that the file has."),
                    .type = QStringLiteral("string")},
                   {.name = QStringLiteral("file"),
                    .description = QStringLiteral("The path of the file."),
                    .type = QStringLiteral("string")},
                   {.name = QStringLiteral("line"),
                    .description = QStringLiteral("The line of the mistake, or 0 when it has none."),
                    .type = QStringLiteral("integer")},
                   {.name = QStringLiteral("reason"),
                    .description = QStringLiteral("What is wrong."),
                    .type = QStringLiteral("string")}}};
    QJsonArray names{QString()};
    for (const Section& section : sections) {
        names.append(section.name);
    }
    return {
        {.name = QStringLiteral("list"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("Lists the settings of the idle times, the battery, the bell and the desktop."),
         .result = {.description = QStringLiteral("One object for each section, with the value of each setting.")}},
        {.name = QStringLiteral("get"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("Gives one setting. The event changed names the settings that changed."),
         .arguments = {path},
         .result = {.fields = {{.name = QStringLiteral("value"),
                                .description = QStringLiteral("The value in use: a number, true, false or a text.")},
                               {.name = QStringLiteral("default"),
                                .description = QStringLiteral("The value without a setting in the file.")},
                               {.name = QStringLiteral("saved"),
                                .description = QStringLiteral("The value comes from the file."),
                                .type = QStringLiteral("boolean")},
                               {.name = QStringLiteral("owner"),
                                .description = QStringLiteral(
                                    "The program that uses such a setting now, lambent or phosphor. With phosphor, "
                                    "the idle times of Phosphor count, and this value has no effect."),
                                .type = QStringLiteral("string")}}}},
        {.name = QStringLiteral("set"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("Changes one setting and saves it."),
         .arguments = {path,
                       {.name = QStringLiteral("value"),
                        .description =
                            QStringLiteral("The value. The error of a wrong one names those that are possible.")}},
         .errors = {writeFailed,
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
                     .description = QStringLiteral("Phosphor runs the idle times.")}},
         .effect = IpcEffect::Saved},
        {.name = QStringLiteral("unset"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("Takes one setting out of the file, so it has its default."),
         .arguments = {path},
         .errors = {writeFailed},
         .effect = IpcEffect::Saved},
        {.name = QStringLiteral("validate"),
         .lockClass = IpcLockClass::Refused,
         .description =
             QStringLiteral("Reads the files and gives their mistakes. It changes no setting. No event tells "
                            "another answer, because the shell reads the files only for this call."),
         .arguments = {{.name = QStringLiteral("section"),
                        .description = QStringLiteral("One section. An empty text means each one."),
                        .defaultValue = QString(),
                        .allowedValues = names}},
         .result = mistakes},
        {.name = QStringLiteral("diagnostics"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("Gives the mistakes that the shell found when it read its settings files. The "
                                       "sections appearance, nightlight, notifications and templates are there too."),
         .result = mistakes},
    };
}

ConfigIpcTarget::ConfigIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(context, QStringLiteral("config"), functionTable(sectionsOf(context)),
                     {{.name = QStringLiteral("changed"),
                       .description = QStringLiteral("Settings changed, by a command or in the file."),
                       .arguments = {{.name = QStringLiteral("paths"),
                                      .description = QStringLiteral("The paths of the settings.")}},
                       .query = QStringLiteral("list")},
                      {.name = QStringLiteral("diagnosticsChanged"),
                       .description = QStringLiteral(
                           "The mistakes in the settings files are other ones. A correction in the file of the "
                           "notification rules that changes no rule brings no event."),
                       .arguments = {{.name = QStringLiteral("state"),
                                      .description = QStringLiteral("count, the number of the mistakes.")}},
                       .query = QStringLiteral("diagnostics")}})
    , m_sections(sectionsOf(context))
{
    for (const Section& section : m_sections) {
        connect(section.file, &ConfigFile::changed, this, [this, name = section.name](const QStringList& paths) {
            QStringList full;
            for (const QString& path : paths) {
                full.append(name + u'.' + path);
            }
            scheduleEvent(full);
        });
    }
    const auto* event = makeEvent(
        &ConfigIpcTarget::diagnosticsChanged,
        [this] {
            return QJsonValue(diagnostics());
        },
        std::function([this] {
            return QJsonObject{{QStringLiteral("count"), diagnostics().size()}};
        }));
    const auto follow = [event](const ConfigFile* file) {
        connect(file, &ConfigFile::mistakesChanged, event, &QueryEvent::schedule);
    };
    for (const Section& section : m_sections) {
        follow(section.file);
    }
    follow(&context.quickSettings->nightLightConfig());
    using PhosphorTheme::AppearanceStore;
    for (const auto signal :
         {&AppearanceStore::changed, &AppearanceStore::errorChanged, &AppearanceStore::noticeChanged}) {
        connect(context.appearance, signal, event, &QueryEvent::schedule);
    }
    using PhosphorShellNotifications::NotificationRulesModel;
    connect(context.notificationRules, &NotificationRulesModel::rulesChanged, event, &QueryEvent::schedule);
    connect(context.notificationRules, &NotificationRulesModel::fileMistake, event, &QueryEvent::schedule);
    connect(context.templates, &AppearanceTemplateFanout::mistakesChanged, event, &QueryEvent::schedule);
}

QJsonObject ConfigIpcTarget::list() const
{
    QJsonObject result;
    for (const Section& section : m_sections) {
        QJsonObject values;
        for (const ConfigRule& rule : section.file->rules()) {
            values.insert(rule.path, section.file->value(rule.path));
        }
        result.insert(section.name, values);
    }
    return result;
}

std::optional<ConfigIpcTarget::Setting> ConfigIpcTarget::settingAt(QLatin1StringView function, const QString& path)
{
    if (!acceptArgument(function, QLatin1StringView("path"), path)) {
        return std::nullopt;
    }
    const auto section = std::ranges::find(m_sections, path.section(u'.', 0, 0), &Section::name);
    const std::span<const ConfigRule> rules = section->file->rules();
    const auto rule = std::ranges::find_if(rules, [key = path.section(u'.', 1)](const ConfigRule& candidate) {
        return candidate.path == key;
    });
    return Setting{.file = section->file, .rule = &*rule, .isIdle = section->name == kIdle};
}

QJsonObject ConfigIpcTarget::get(const QString& path)
{
    const auto setting = settingAt(QLatin1StringView("get"), path);
    if (!setting) {
        return {};
    }
    const bool isOfCompositor = setting->isIdle && context().idle->compositorOwnsIdle();
    return {{QStringLiteral("value"), setting->file->value(setting->rule->path)},
            {QStringLiteral("default"), setting->rule->defaultValue()},
            {QStringLiteral("saved"), setting->file->isSaved(setting->rule->path)},
            {QStringLiteral("owner"), isOfCompositor ? QStringLiteral("phosphor") : QStringLiteral("lambent")}};
}

void ConfigIpcTarget::set(const QString& path, const QVariant& value)
{
    const auto setting = settingAt(QLatin1StringView("set"), path);
    if (!setting) {
        return;
    }
    if (setting->isIdle && context().idle->compositorOwnsIdle()) {
        const QString other = compositorSetting(setting->rule->path);
        fail(PhosphorIpc::ErrorCode::NotSupported,
             other.isEmpty() ? QStringLiteral("Phosphor runs the idle times, and it has no setting for this one.")
                             : QStringLiteral("Phosphor runs the idle times. Change its setting %1.").arg(other));
        return;
    }
    const auto saved = setting->file->save(setting->rule->path, QJsonValue::fromVariant(value));
    if (saved) {
        return;
    }
    if (saved.error().kind == ConfigFile::SaveError::Kind::WrongValue) {
        refuseArgument(QStringLiteral("value"), saved.error().reason + u'.');
    } else {
        fail(PhosphorIpc::ErrorCode::WriteFailed, saved.error().reason);
    }
}

void ConfigIpcTarget::unset(const QString& path)
{
    const auto setting = settingAt(QLatin1StringView("unset"), path);
    if (!setting) {
        return;
    }
    if (const auto saved = setting->file->reset(setting->rule->path); !saved) {
        fail(PhosphorIpc::ErrorCode::WriteFailed, saved.error().reason);
    }
}

QJsonArray ConfigIpcTarget::validate(const QString& section)
{
    QJsonArray entries;
    if (!acceptArgument(QLatin1StringView("validate"), QLatin1StringView("section"), section)) {
        return entries;
    }
    for (const Section& candidate : m_sections) {
        if (section.isEmpty() || section == candidate.name) {
            append(entries, candidate.name, candidate.file->path(), candidate.file->check());
        }
    }
    return entries;
}

QJsonArray ConfigIpcTarget::diagnostics() const
{
    QJsonArray entries;
    for (const Section& section : m_sections) {
        append(entries, section.name, section.file->path(), section.file->mistakes());
    }
    const auto* appearance = context().appearance;
    if (const QString reason = appearance->unreadable() ? appearance->error() : appearance->notice();
        !reason.isEmpty()) {
        entries.append(
            entryOf(QStringLiteral("appearance"), PhosphorTheme::AppearanceStore::singletonPath(), 0, reason));
    }
    // Not a section above: no command prints the location.
    const ConfigFile& nightLight = context().quickSettings->nightLightConfig();
    append(entries, QStringLiteral("nightlight"), nightLight.path(), nightLight.mistakes());
    append(entries, QStringLiteral("notifications"), context().notificationRules->stateFilePath(),
           context().notificationRules->fileMistakes());
    append(entries, QStringLiteral("templates"), context().templates->manifestPath(), context().templates->mistakes());
    return entries;
}

void ConfigIpcTarget::scheduleEvent(const QStringList& paths)
{
    const bool isScheduled = !m_changed.isEmpty();
    m_changed.append(paths);
    if (isScheduled) {
        return;
    }
    QTimer::singleShot(0, this, [this] {
        QStringList sent = std::exchange(m_changed, {});
        sent.removeDuplicates();
        Q_EMIT changed(sent);
        // As a value: braces around an array alone copy it, and each path is then an argument.
        if (router()) {
            router()->broadcastEvent(name(), QStringLiteral("changed"), {QJsonValue(QJsonArray::fromStringList(sent))});
        }
    });
}

} // namespace PhosphorShellApp
