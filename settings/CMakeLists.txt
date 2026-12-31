# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The settings of Lambent in a settings app.

add_subdirectory(modules/lambent)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
