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
    // The next SIGTERM or SIGINT takes the default action, also after a SIGHUP.
    // It then ends a shell that hangs on its way out.
    struct sigaction action{};
    action.sa_handler = SIG_DFL;
    ::sigaction(SIGTERM, &action, nullptr);
    ::sigaction(SIGINT, &action, nullptr);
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
        qCWarning(lcQuitSignals)
            << "could not create the signal pipe; SIGTERM, SIGINT and SIGHUP keep their present action";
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
    // No SA_RESETHAND: the handler itself resets SIGTERM and SIGINT, and SIGHUP keeps its handler. A terminal that
    // closes can send SIGHUP two times, from its shell and from the kernel, so a second SIGHUP must not end the exit.
    action.sa_flags = SA_RESTART;
    bool ok = true;
    for (const int sig : {SIGTERM, SIGINT, SIGHUP}) {
        // A program that starts with SIGHUP ignored, as under nohup, goes on after the terminal closes.
        struct sigaction current{};
        if (sig == SIGHUP && ::sigaction(sig, nullptr, &current) == 0 && current.sa_handler == SIG_IGN) {
            continue;
        }
        if (::sigaction(sig, &action, nullptr) != 0) {
            qCWarning(lcQuitSignals) << "could not install the handler for signal" << sig;
            ok = false;
        }
    }
    return ok;
}

} // namespace Lambent
