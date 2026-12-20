// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "QuitSignals.h"

#include <QCoreApplication>
#include <QLoggingCategory>
#include <QSocketNotifier>

#include <array>
#include <cerrno>
#include <csignal>

#include <fcntl.h>
#include <unistd.h>

namespace Lambent {

namespace {

Q_LOGGING_CATEGORY(lcQuitSignals, "phosphorshell.main")

// The write end, for the handler. -1 until installQuitSignals() ran.
// A plain int of static storage: the handler may read nothing else.
volatile std::sig_atomic_t g_wakeFd = -1;

extern "C" void onQuitSignal(int)
{
    // Only async-signal-safe calls here. A full pipe already holds a wake-up,
    // so a failed write loses nothing.
    const int saved = errno;
    const char byte = 1;
    const ssize_t written = ::write(static_cast<int>(g_wakeFd), &byte, 1);
    static_cast<void>(written);
    errno = saved;
}

} // namespace

bool installQuitSignals(QCoreApplication* app)
{
    if (!app || g_wakeFd != -1) {
        return false;
    }
    std::array<int, 2> fds{-1, -1};
    if (::pipe2(fds.data(), O_CLOEXEC | O_NONBLOCK) != 0) {
        qCWarning(lcQuitSignals) << "could not create the signal pipe; SIGTERM and SIGINT keep their default action";
        return false;
    }
    g_wakeFd = fds[1];

    // Parented to the application, so it stops before the application goes.
    auto* notifier = new QSocketNotifier(fds[0], QSocketNotifier::Read, app);
    QObject::connect(notifier, &QSocketNotifier::activated, app, [readFd = fds[0]] {
        std::array<char, 16> drain{};
        while (::read(readFd, drain.data(), drain.size()) > 0) { }
        qCInfo(lcQuitSignals) << "quit requested by signal";
        QCoreApplication::quit();
    });

    struct sigaction action{};
    action.sa_handler = onQuitSignal;
    sigemptyset(&action.sa_mask);
    // SA_RESETHAND: the first signal asks for an ordered exit, and it puts the
    // default action back. A second one then ends a shell that hangs on its
    // way out, as it would end any other program.
    action.sa_flags = SA_RESTART | SA_RESETHAND;
    bool ok = true;
    for (const int sig : {SIGTERM, SIGINT}) {
        if (::sigaction(sig, &action, nullptr) != 0) {
            qCWarning(lcQuitSignals) << "could not install the handler for signal" << sig;
            ok = false;
        }
    }
    return ok;
}

} // namespace Lambent
