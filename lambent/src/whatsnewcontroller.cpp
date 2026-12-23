// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "WhatsNewController.h"

#include "version.h"

#include <PhosphorPaths/SuiteDirectories.h>

#include <QDesktopServices>
#include <QLoggingCategory>
#include <QSignalBlocker>

#include <utility>

namespace PhosphorShellApp {

namespace {

Q_LOGGING_CATEGORY(lcWhatsNew, "phosphorshell.whatsnew")

constexpr qsizetype kMaxIssueDigits = 10;

PhosphorFsLoader::ReleaseNotesStoreOptions makeStoreOptions(const QString& stateFilePath,
                                                            const QString& releaseFilePath, const QString& appVersion)
{
    PhosphorFsLoader::ReleaseNotesStoreOptions options;
    options.stateFilePath = stateFilePath;
    options.releaseFilePath = releaseFilePath;
    options.appVersion = appVersion;
    options.category = &lcWhatsNew();
    return options;
}

} // namespace

WhatsNewController::WhatsNewController(QObject* parent)
    : WhatsNewController(PhosphorPaths::appStateDir() + QStringLiteral("/whatsnew.json"),
                         QStringLiteral(":/whatsnew.json"), Lambent::VERSION_STRING, parent)
{
}

WhatsNewController::WhatsNewController(const QString& stateFilePath, const QString& releaseFilePath,
                                       const QString& appVersion, QObject* parent)
    : QObject(parent)
    , m_store(makeStoreOptions(stateFilePath, releaseFilePath, appVersion))
    , m_currentVersion(appVersion)
    , m_releases(m_store.releases())
{
    connect(&m_store, &PhosphorFsLoader::ReleaseNotesStore::unseenChanged, this, &WhatsNewController::hasUnseenChanged);
}

WhatsNewController::~WhatsNewController() = default;

QVariantList WhatsNewController::releases() const
{
    return m_releases;
}

bool WhatsNewController::hasUnseen() const
{
    return m_store.hasUnseen();
}

int WhatsNewController::unseenCount() const
{
    return m_store.unseenCount();
}

bool WhatsNewController::failed() const
{
    return m_store.failed();
}

QString WhatsNewController::currentVersion() const
{
    return m_currentVersion;
}

void WhatsNewController::reloadState()
{
    const bool wasUnseen = m_store.hasUnseen();
    const int oldUnseenCount = m_store.unseenCount();
    {
        const QSignalBlocker blocker(&m_store);
        m_store.reloadState();
    }
    const QVariantList updated = m_store.releases();
    if (updated != m_releases) {
        m_releases = updated;
        Q_EMIT releasesChanged();
    }
    if (m_store.hasUnseen() != wasUnseen || m_store.unseenCount() != oldUnseenCount) {
        Q_EMIT hasUnseenChanged();
    }
}

void WhatsNewController::prepareForOpen()
{
    const bool wasUnseen = m_store.hasUnseen();
    const int oldUnseenCount = m_store.unseenCount();
    QVariantList snapshot;
    {
        const QSignalBlocker blocker(&m_store);
        m_store.reloadState();
        snapshot = m_store.releases();
        m_store.markSeen();
    }
    if (snapshot != m_releases) {
        m_releases = std::move(snapshot);
        Q_EMIT releasesChanged();
    }
    if (m_store.hasUnseen() != wasUnseen || m_store.unseenCount() != oldUnseenCount) {
        Q_EMIT hasUnseenChanged();
    }
}

QString WhatsNewController::takeStartupToast()
{
    reloadState();
    return m_store.takeStartupToast();
}

void WhatsNewController::openIssue(const QString& number)
{
    const QUrl url = issueUrl(number);
    if (!url.isValid()) {
        qCWarning(lcWhatsNew) << "ignoring invalid issue number" << number;
        return;
    }
    if (m_urlOpener) {
        m_urlOpener(url);
        return;
    }
    QDesktopServices::openUrl(url);
}

QUrl WhatsNewController::issueUrl(const QString& number)
{
    if (number.isEmpty() || number.size() > kMaxIssueDigits) {
        return {};
    }
    const char16_t first = number.at(0).unicode();
    if (first < u'1' || first > u'9') {
        return {};
    }
    for (const QChar ch : number) {
        const char16_t u = ch.unicode();
        if (u < u'0' || u > u'9') {
            return {};
        }
    }
    return QUrl(QStringLiteral("https://github.com/phosphorworks/Lambent/issues/") + number);
}

void WhatsNewController::setUrlOpener(UrlOpener opener)
{
    m_urlOpener = std::move(opener);
}

} // namespace PhosphorShellApp
