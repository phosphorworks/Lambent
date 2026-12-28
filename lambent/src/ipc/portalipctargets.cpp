// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/PortalIpcTargets.h"

#include "FileChooserPortal.h"
#include "GlobalShortcutsPortal.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorShellFilePicker/FilePickerModel.h>

#include <algorithm>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;

namespace {

IpcArgumentInfo pathArgument()
{
    return {.name = QStringLiteral("path"),
            .description = QStringLiteral("The folder to start in, or an empty text for the home folder.")};
}

IpcArgumentInfo titleArgument()
{
    return {.name = QStringLiteral("title"),
            .description = QStringLiteral("The title of the dialog, or an empty text for the usual one.")};
}

QList<IpcErrorInfo> pickerErrors()
{
    return {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
             .description = QStringLiteral("The shell shows no surfaces now.")},
            {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Busy),
             .description = QStringLiteral("An app uses the file dialog.")}};
}

QList<IpcFunctionInfo> shortcutFunctions(const QList<IpcFunctionInfo>& more)
{
    return QList<IpcFunctionInfo>{
               {.name = QStringLiteral("status"),
                .lockClass = IpcLockClass::Reduced,
                .description = QStringLiteral("Tells about the shortcuts portal and its dialog."),
                .result = {.description = QStringLiteral("The state of the portal."),
                           .fields = {{.name = QStringLiteral("version"),
                                       .description = QStringLiteral("The version of the portal interface."),
                                       .type = QStringLiteral("integer")},
                                      {.name = QStringLiteral("registered"),
                                       .description = QStringLiteral("The portal is on the session bus."),
                                       .type = QStringLiteral("boolean")},
                                      {.name = QStringLiteral("ipcAvailable"),
                                       .description = QStringLiteral("The compositor has a socket for shortcuts."),
                                       .type = QStringLiteral("boolean")},
                                      {.name = QStringLiteral("ipcConnected"),
                                       .description = QStringLiteral("The shell is connected to that socket."),
                                       .type = QStringLiteral("boolean")},
                                      {.name = QStringLiteral("sessionCount"),
                                       .description = QStringLiteral("The number of sessions of apps."),
                                       .type = QStringLiteral("integer")},
                                      {.name = QStringLiteral("pendingRequestCount"),
                                       .description = QStringLiteral("The number of requests without an answer."),
                                       .type = QStringLiteral("integer")},
                                      {.name = QStringLiteral("configureOpen"),
                                       .description = QStringLiteral("The dialog is open."),
                                       .type = QStringLiteral("boolean")},
                                      {.name = QStringLiteral("configureSaving"),
                                       .description = QStringLiteral("The dialog saves the shortcuts now."),
                                       .type = QStringLiteral("boolean")},
                                      {.name = QStringLiteral("configureSessionHandle"),
                                       .description = QStringLiteral("The session that the dialog is for."),
                                       .type = QStringLiteral("string"),
                                       .isPrivate = true},
                                      {.name = QStringLiteral("configureAppId"),
                                       .description = QStringLiteral("The app that the dialog is for."),
                                       .type = QStringLiteral("string"),
                                       .isPrivate = true},
                                      {.name = QStringLiteral("configureError"),
                                       .description = QStringLiteral("The error that the dialog shows."),
                                       .type = QStringLiteral("string"),
                                       .isPrivate = true}}}},
               {.name = QStringLiteral("shortcuts"),
                .lockClass = IpcLockClass::Refused,
                .description =
                    QStringLiteral("Lists the shortcuts in the open dialog. The event changed also comes when "
                                   "they are other ones."),
                .result = {.description = QStringLiteral("The shortcuts, or an empty list without a dialog.")}},
               {.name = QStringLiteral("cancel"),
                .lockClass = IpcLockClass::Refused,
                .description = QStringLiteral("Closes the dialog and refuses the request of the app.")}}
    + more;
}

} // namespace

FilePickerIpcTarget::FilePickerIpcTarget(const ShellIpcContext& context)
    : StatusIpcTarget(
          context, QStringLiteral("filepicker"),
          {{.name = QStringLiteral("open"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Opens the dialog that selects files to open."),
            .arguments = {pathArgument(),
                          titleArgument(),
                          {.name = QStringLiteral("multiple"),
                           .description = QStringLiteral("The user can select more than one file.")}},
            .errors = pickerErrors()},
           {.name = QStringLiteral("save"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Opens the dialog that selects where to save a file."),
            .arguments = {pathArgument(),
                          {.name = QStringLiteral("fileName"),
                           .description = QStringLiteral("The proposed name of the file, or an empty text.")},
                          titleArgument()},
            .errors = pickerErrors()},
           {.name = QStringLiteral("saveFiles"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Opens the dialog that selects the folder for several files."),
            .arguments = {pathArgument(),
                          {.name = QStringLiteral("files"),
                           .description = QStringLiteral("The names of the files, without folders.")},
                          titleArgument()},
            .errors = pickerErrors()},
           {.name = QStringLiteral("folder"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Opens the dialog that selects a folder."),
            .arguments = {pathArgument(), titleArgument()},
            .errors = pickerErrors()},
           {.name = QStringLiteral("close"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Closes the dialog, as its Cancel button does.")},
           {.name = QStringLiteral("status"),
            .lockClass = IpcLockClass::Allowed,
            .description = QStringLiteral("Tells if the dialog is open. The answer has no file names."),
            .result = {.description = QStringLiteral("The state of the dialog."),
                       .fields = {{.name = QStringLiteral("active"),
                                   .description = QStringLiteral("The dialog is open."),
                                   .type = QStringLiteral("boolean")},
                                  {.name = QStringLiteral("mode"),
                                   .description = QStringLiteral("The kind of the dialog: open, save, saveFiles or "
                                                                 "folder."),
                                   .type = QStringLiteral("string")},
                                  {.name = QStringLiteral("lastOutcome"),
                                   .description = QStringLiteral("How the last dialog ended."),
                                   .type = QStringLiteral("string")}}}}},
          QStringLiteral("The dialog of the files opened or closed, or another one took its place."))
{
    for (auto signal :
         {&FileChooserPortal::activeChanged, &FileChooserPortal::requestChanged, &FileChooserPortal::outcomeChanged}) {
        connect(context.fileChooser, signal, this, &FilePickerIpcTarget::scheduleEvent);
    }
    rememberStatus();
}

void FilePickerIpcTarget::openDialog(const QString& mode, const QString& path, const QString& title, bool multiple,
                                     const QString& fileName)
{
    if (sceneMissing()) {
        return;
    }
    if (!context().fileChooser->openInteractive(mode, path, title, multiple, fileName)) {
        fail(PhosphorIpc::ErrorCode::Busy, QStringLiteral("An app uses the file dialog."));
    }
}

void FilePickerIpcTarget::open(const QString& path, const QString& title, bool multiple)
{
    openDialog(QStringLiteral("open"), path, title, multiple, QString());
}

void FilePickerIpcTarget::save(const QString& path, const QString& fileName, const QString& title)
{
    openDialog(QStringLiteral("save"), path, title, false, fileName);
}

void FilePickerIpcTarget::saveFiles(const QString& path, const QStringList& files, const QString& title)
{
    if (std::ranges::none_of(files, [](const QString& name) {
            return PhosphorShellFilePicker::FilePickerModel::isValidEntryName(name);
        })) {
        refuseArgument(QStringLiteral("files"), QStringLiteral("Give one or more names of files, without folders."));
        return;
    }
    if (sceneMissing()) {
        return;
    }
    if (!context().fileChooser->openInteractiveSaveFiles(files, path, title)) {
        fail(PhosphorIpc::ErrorCode::Busy, QStringLiteral("An app uses the file dialog."));
    }
}

void FilePickerIpcTarget::folder(const QString& path, const QString& title)
{
    openDialog(QStringLiteral("folder"), path, title, false, QString());
}

void FilePickerIpcTarget::close()
{
    context().fileChooser->cancel();
}

QJsonObject FilePickerIpcTarget::status() const
{
    const auto* chooser = context().fileChooser;
    return {{QStringLiteral("active"), chooser->isActive()},
            {QStringLiteral("mode"), chooser->mode()},
            {QStringLiteral("lastOutcome"), chooser->lastOutcome()}};
}

GlobalShortcutsIpcTarget::GlobalShortcutsIpcTarget(const ShellIpcContext& context)
    : GlobalShortcutsIpcTarget(context, QList<IpcFunctionInfo>{})
{
}

GlobalShortcutsIpcTarget::GlobalShortcutsIpcTarget(const ShellIpcContext& context, const QList<IpcFunctionInfo>& more)
    : StatusIpcTarget(
          context, QStringLiteral("globalshortcuts"), shortcutFunctions(more),
          QStringLiteral("The shortcuts portal or its dialog has another state, or the dialog shows another "
                         "error or other shortcuts. It also comes after an unlock, when status left out private "
                         "fields."),
          QStringLiteral("The new state, as status gives it while the session is locked."))
{
    using Portal = GlobalShortcutsPortal;
    for (auto signal :
         {&Portal::registeredChanged, &Portal::ipcAvailableChanged, &Portal::ipcConnectedChanged,
          &Portal::sessionCountChanged, &Portal::pendingRequestCountChanged, &Portal::configureStateChanged}) {
        connect(context.globalShortcuts, signal, this, &GlobalShortcutsIpcTarget::scheduleEvent);
    }
    // The error and the shortcuts stay out of the event.
    connect(context.globalShortcuts, &Portal::configureShortcutsChanged, this, &GlobalShortcutsIpcTarget::repeatEvent);
    connect(context.globalShortcuts, &Portal::configureErrorChanged, this, &GlobalShortcutsIpcTarget::repeatEvent);
    rememberStatus();
}

QJsonObject GlobalShortcutsIpcTarget::status() const
{
    if (isReduced()) {
        rememberLeftOut();
        return eventState();
    }
    return QJsonObject::fromVariantMap(context().globalShortcuts->status());
}

QJsonObject GlobalShortcutsIpcTarget::eventState() const
{
    QJsonObject state = QJsonObject::fromVariantMap(context().globalShortcuts->status());
    state.remove(QStringLiteral("configureSessionHandle"));
    state.remove(QStringLiteral("configureAppId"));
    state.remove(QStringLiteral("configureError"));
    return state;
}

QVariantList GlobalShortcutsIpcTarget::shortcuts() const
{
    return context().globalShortcuts->configureShortcuts();
}

void GlobalShortcutsIpcTarget::cancel()
{
    context().globalShortcuts->cancelConfigure();
}

GlobalShortcutsTestIpcTarget::GlobalShortcutsTestIpcTarget(const ShellIpcContext& context)
    : GlobalShortcutsIpcTarget(
          context,
          {{.name = QStringLiteral("setTrigger"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Sets a shortcut in the open dialog. Only in test mode."),
            .arguments = {{.name = QStringLiteral("id"), .description = QStringLiteral("The ID of the shortcut.")},
                          {.name = QStringLiteral("trigger"),
                           .description = QStringLiteral("The keys, or an empty text for none.")}}},
           {.name = QStringLiteral("save"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Saves the open dialog in place of the user. Only in test mode.")}})
{
}

void GlobalShortcutsTestIpcTarget::setTrigger(const QString& id, const QString& trigger)
{
    if (!context().globalShortcuts->setConfigureShortcutTrigger(id, trigger)) {
        const QString error = context().globalShortcuts->configureError();
        fail(PhosphorIpc::ErrorCode::CallFailed,
             error.isEmpty() ? QStringLiteral("No dialog for shortcuts is open.") : error);
    }
}

void GlobalShortcutsTestIpcTarget::save()
{
    if (!context().globalShortcuts->commitConfigure()) {
        const QString error = context().globalShortcuts->configureError();
        fail(PhosphorIpc::ErrorCode::CallFailed,
             error.isEmpty() ? QStringLiteral("No dialog for shortcuts is open.") : error);
    }
}

} // namespace PhosphorShellApp
