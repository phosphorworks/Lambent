// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorShellFilePicker/FilePickerModel.h>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <cstddef>
#include <deque>
#include <memory>

namespace PhosphorShellApp {

/// D-Bus `org.freedesktop.impl.portal.FileChooser` backend and shell dialog
/// coordinator, published to QML as `FileChooserRegistry`.
///
/// Owns a `FilePickerModel` and registers `/org/freedesktop/portal/desktop`
/// under `org.freedesktop.impl.portal.desktop.lambent`. Handles `OpenFile`,
/// `SaveFile`, `SaveFiles`, portal `choices`, `parent_window`, and per-request
/// `Request.Close`. Also exposes interactive helpers for `lambentctl` IPC.
///
/// Modal placement: `FilePickerSurface` mounts the picker as a `Modal`
/// layer-shell surface centered on the active/focused output via `Popouts`.
/// `parentWindow` is parsed and preserved for future `xdg-foreign-v2` transient
/// parenting once `phosphor-wayland` exposes `zxdg_importer_v2`.
class FileChooserPortal : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool registered READ isRegistered NOTIFY registeredChanged)
    Q_PROPERTY(bool active READ isActive NOTIFY activeChanged)
    Q_PROPERTY(QString mode READ mode NOTIFY requestChanged)
    Q_PROPERTY(QString title READ title NOTIFY requestChanged)
    Q_PROPERTY(bool multiple READ multiple NOTIFY requestChanged)
    Q_PROPERTY(QString acceptLabel READ acceptLabel NOTIFY requestChanged)
    Q_PROPERTY(QString appId READ appId NOTIFY requestChanged)
    Q_PROPERTY(QString parentWindow READ parentWindow NOTIFY requestChanged)
    Q_PROPERTY(QVariantList choices READ choices NOTIFY requestChanged)
    Q_PROPERTY(QStringList saveFiles READ saveFiles NOTIFY requestChanged)
    Q_PROPERTY(PhosphorShellFilePicker::FilePickerModel* model READ model CONSTANT)
    Q_PROPERTY(QString lastOutcome READ lastOutcome NOTIFY outcomeChanged)
    Q_PROPERTY(QStringList lastResultPaths READ lastResultPaths NOTIFY outcomeChanged)

public:
    static constexpr const char* kDefaultServiceName = "org.freedesktop.impl.portal.desktop.lambent";
    static constexpr const char* kDesktopObjectPath = "/org/freedesktop/portal/desktop";
    static constexpr const char* kFileChooserInterface = "org.freedesktop.impl.portal.FileChooser";
    static constexpr const char* kRequestInterface = "org.freedesktop.impl.portal.Request";
    static constexpr std::size_t kMaxQueuedRequests = 16;

    struct ChoiceOption
    {
        QString id;
        QString label;
    };

    struct ChoiceItem
    {
        QString id;
        QString label;
        QList<ChoiceOption> options;
        QString selectedValue;
    };

    explicit FileChooserPortal(QObject* parent = nullptr);
    FileChooserPortal(QDBusConnection connection, QString serviceName, QObject* parent = nullptr);
    ~FileChooserPortal() override;

    /// Register the D-Bus service name and `/org/freedesktop/portal/desktop` object.
    bool registerPortal();
    void unregisterPortal();
    [[nodiscard]] bool isRegistered() const;

    /// Introspection XML fragment and message dispatcher for hosting on a shared `PortalDesktopHost`.
    [[nodiscard]] static QString desktopIntrospectionXml();
    bool handleDesktopMessage(const QDBusMessage& message);
    void setExternallyRegistered(bool registered);

    [[nodiscard]] bool isActive() const;
    [[nodiscard]] QString mode() const;
    [[nodiscard]] QString title() const;
    [[nodiscard]] bool multiple() const;
    [[nodiscard]] QString acceptLabel() const;
    [[nodiscard]] QString appId() const;
    [[nodiscard]] QString parentWindow() const;
    [[nodiscard]] QVariantList choices() const;
    [[nodiscard]] QStringList saveFiles() const;
    [[nodiscard]] PhosphorShellFilePicker::FilePickerModel* model();
    [[nodiscard]] const PhosphorShellFilePicker::FilePickerModel* model() const;
    [[nodiscard]] QString lastOutcome() const;
    [[nodiscard]] QStringList lastResultPaths() const;

    /// Open the modal picker directly from IPC (without a D-Bus portal caller).
    /// Returns false if a portal request is currently active.
    Q_INVOKABLE bool openInteractive(const QString& mode, const QString& directory = {}, const QString& title = {},
                                     bool multiple = false, const QString& initialFileName = {});

    /// Open the modal picker in `saveFiles` mode directly from IPC.
    /// Returns false if a portal request is currently active or `fileNames` has no valid basenames.
    Q_INVOKABLE bool openInteractiveSaveFiles(const QStringList& fileNames, const QString& directory = {},
                                              const QString& title = {});

    /// Update the live selection for a portal choice (`id`) on the active request.
    Q_INVOKABLE void setChoiceValue(const QString& id, const QString& value);

    /// Complete the active open-file request with chosen file paths (`response = 0`).
    Q_INVOKABLE void acceptFiles(const QStringList& paths);

    /// Complete the active save-file request with `fileName` inside the current directory (`response = 0`).
    Q_INVOKABLE void acceptSave(const QString& fileName, bool replace);

    /// Complete the active save-files request inside `folderPath` (`response = 0`).
    Q_INVOKABLE void acceptSaveFiles(const QString& folderPath, bool replace);

    /// Complete the active folder-selection request with `path` (`response = 0`).
    Q_INVOKABLE void acceptFolder(const QString& path);

    /// Cancel the active request (`response = 1`).
    Q_INVOKABLE void cancel();

    /// Abort the active request (`response = 2`, e.g. on external dismissal or `Request.Close`).
    Q_INVOKABLE void abort();

    /// Abort all queued requests and the active request (`response = 2`), e.g. on lock, reload, or quit.
    Q_INVOKABLE void abortAll();

    /// Snapshot of current picker state, for tests. It has the names of files,
    /// so `lambentctl call filepicker.status` gives only a part of it.
    [[nodiscard]] QVariantMap status() const;

    /// Register the custom `aay`, `(us)`/`(sa(us))`, `(ss)`/`a(ss)`, and `(ssa(ss)s)`/`a(ssa(ss)s)` D-Bus metatypes.
    static void registerDBusTypes();

Q_SIGNALS:
    void registeredChanged();
    void activeChanged();
    void requestChanged();
    void outcomeChanged();

private:
    class DesktopVirtualObject;
    class RequestVirtualObject;

    struct PendingRequest
    {
        bool isPortal = false;
        QString handlePath;
        QString appId;
        QString parentWindow;
        QString parentWindowHandle;
        QString mode;
        QString title;
        QString acceptLabel;
        bool multiple = false;
        QString initialFolder;
        QString initialFileName;
        QStringList saveFiles;
        QList<ChoiceItem> choices;
        QList<PhosphorShellFilePicker::FileFilter> filters;
        int activeFilterIndex = 0;
        QDBusMessage message;
        QPointer<RequestVirtualObject> requestObject;
    };

    void handleRequestClose(const QString& handlePath, const QDBusMessage& message);
    [[nodiscard]] bool hasHandlePath(const QString& handlePath) const;
    void activateNext();
    void activateRequest(std::unique_ptr<PendingRequest> request);
    void finishActive(quint32 responseCode, const QStringList& paths, const QString& outcome, bool advanceQueue = true);
    void sendPortalReply(const PendingRequest& request, quint32 responseCode, const QStringList& paths) const;
    void unregisterRequestObject(PendingRequest& request, bool synchronous);
    void abortPortalRequests(bool synchronous, bool emitSignals);
    void unregisterPortalInternal(bool emitSignals);

    QDBusConnection m_connection;
    QString m_serviceName;
    bool m_registered = false;
    bool m_ownsDesktopRegistration = false;
    std::unique_ptr<DesktopVirtualObject> m_desktopObject;
    PhosphorShellFilePicker::FilePickerModel m_model;
    std::unique_ptr<PendingRequest> m_active;
    std::deque<std::unique_ptr<PendingRequest>> m_queue;
    QString m_lastOutcome = QStringLiteral("none");
    QStringList m_lastResultPaths;
};

} // namespace PhosphorShellApp
