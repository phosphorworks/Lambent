// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// Linked into every test executable of this directory (tests/CMakeLists.txt).
// It applies the QML runtime fixes before main(), so before the first engine
// of the test, as lambent does at the top of its main().

#include <PhosphorPaths/QmlRuntime.h>

namespace {
[[maybe_unused]] const bool s_testQmlRuntimeFixed = PhosphorPaths::applyQmlRuntimeFixes();
} // namespace
