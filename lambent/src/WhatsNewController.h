// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <PhosphorFsLoader/ReleaseNotes.h>

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantList>

#include <functional>

namespace PhosphorShellApp {

/// Shell controller for Lambent's release notes and unseen-update state.
///
/// Wraps PhosphorFsLoader::ReleaseNotesStore as a direct member and exposes
/// QML properties for WhatsNewPanel and the non-modal startup update toast.
class WhatsNewController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList releases READ releases NOTIFY releasesChanged)
    Q_PROPERTY(bool hasUnseen READ hasUnseen NOTIFY hasUnseenChanged)
    Q_PROPERTY(int unseenCount READ unseenCount NOTIFY hasUnseenChanged)
    Q_PROPERTY(bool failed READ failed NOTIFY releasesChanged)
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)

public:
    using UrlOpener = std::function<void(const QUrl&)>;

    explicit WhatsNewController(QObject* parent = nullptr);
    WhatsNewController(const QString& stateFilePath, const QString& releaseFilePath, const QString& appVersion,
                       QObject* parent = nullptr);
    ~WhatsNewController() override;

    [[nodiscard]] QVariantList releases() const;
    [[nodiscard]] bool hasUnseen() const;
    [[nodiscard]] int unseenCount() const;
    [[nodiscard]] bool failed() const;
    [[nodiscard]] QString currentVersion() const;

    /// Re-reads the shared state file from disk and refreshes releases.
    Q_INVOKABLE void reloadState();

    /// Reloads state from disk, snapshots unseen markers for the opening panel,
    /// then marks the latest release as seen so badges and toasts clear.
    Q_INVOKABLE void prepareForOpen();

    /// Reloads state from disk and returns the latest version once when an
    /// unseen update has not yet been notified. Returns empty otherwise.
    Q_INVOKABLE QString takeStartupToast();

    /// Opens the validated Lambent GitHub issue URL for @p number.
    Q_INVOKABLE void openIssue(const QString& number);

    /// Validates @p number (1 to 10 positive ASCII digits, no leading zero)
    /// and returns the Lambent issue URL, or an invalid URL if rejected.
    [[nodiscard]] static QUrl issueUrl(const QString& number);

    /// What opens the page of an issue. Without one, openIssue() only writes to the log.
    void setUrlOpener(UrlOpener opener);

Q_SIGNALS:
    void releasesChanged();
    void hasUnseenChanged();

private:
    PhosphorFsLoader::ReleaseNotesStore m_store;
    QString m_currentVersion;
    QVariantList m_releases;
    UrlOpener m_urlOpener;
};

} // namespace PhosphorShellApp
