# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# lambentctl, the command-line client of Lambent's IPC socket. The client is
# phosphor-ipc's PhosphorIpcCli: this program only names Lambent and its
# socket. It links QtCore and QtNetwork, not the QML stack of lambent, so a
# compositor bind that runs it starts fast.

add_executable(lambentctl main.cpp)

target_link_libraries(lambentctl
    PRIVATE
        PhosphorIpc::PhosphorIpcCli
        Qt6::Core
)

target_compile_features(lambentctl PRIVATE cxx_std_23)
target_compile_definitions(lambentctl PRIVATE LAMBENT_VERSION="${PROJECT_VERSION}")

if(NOT DEFINED KDE_INSTALL_BINDIR)
    include(GNUInstallDirs)
    set(KDE_INSTALL_BINDIR ${CMAKE_INSTALL_BINDIR})
endif()

install(TARGETS lambentctl
    RUNTIME DESTINATION ${KDE_INSTALL_BINDIR}
)
# The embedded Phosphor libraries that it links are installed with it.
phosphor_install_embedded(FOR lambentctl)

# The completion scripts. At each Tab, a script asks lambentctl for the words,
# and lambentctl asks the shell that runs. So the scripts name no function.
foreach(_lambentctl_shell bash zsh fish)
    add_custom_command(OUTPUT lambentctl.${_lambentctl_shell}
        COMMAND lambentctl completion ${_lambentctl_shell} > lambentctl.${_lambentctl_shell}
        DEPENDS lambentctl
        VERBATIM)
endforeach()
add_custom_target(lambentctl_completions ALL DEPENDS lambentctl.bash lambentctl.zsh lambentctl.fish)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/lambentctl.bash
    DESTINATION ${KDE_INSTALL_DATADIR}/bash-completion/completions RENAME lambentctl)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/lambentctl.zsh
    DESTINATION ${LAMBENT_ZSH_COMPLETION_INSTALL_DIR} RENAME _lambentctl)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/lambentctl.fish
    DESTINATION ${KDE_INSTALL_DATADIR}/fish/vendor_completions.d)

# The man page and docs/lambentctl.md, from two files: the text about the
# program, and the schemas of the shell's targets. test_shell_ipc compares the
# schemas with the real targets, and writes them with LAMBENT_WRITE_SCHEMAS=1.
set(_lambentctl_program ${CMAKE_CURRENT_SOURCE_DIR}/lambentctl.program.json)
set(_lambentctl_schemas ${PROJECT_SOURCE_DIR}/docs/lambentctl.schemas.json)
set(_lambentctl_page ${PROJECT_SOURCE_DIR}/docs/lambentctl.md)

add_custom_command(OUTPUT lambentctl.1
    COMMAND PhosphorIpc::phosphor-ipc-reference man ${_lambentctl_program} ${_lambentctl_schemas}
        --output lambentctl.1
    DEPENDS PhosphorIpc::phosphor-ipc-reference ${_lambentctl_program} ${_lambentctl_schemas}
    VERBATIM)
add_custom_target(lambentctl_man ALL DEPENDS lambentctl.1)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/lambentctl.1 DESTINATION ${KDE_INSTALL_MANDIR}/man1)

# `cmake --build build --target lambentctl_page` writes the page. The test
# fails when the page does not match the two files.
add_custom_target(lambentctl_page
    COMMAND PhosphorIpc::phosphor-ipc-reference markdown ${_lambentctl_program} ${_lambentctl_schemas}
        --output ${_lambentctl_page}
    VERBATIM)
if(BUILD_TESTING)
    add_test(NAME test_lambentctl_page
        COMMAND PhosphorIpc::phosphor-ipc-reference markdown ${_lambentctl_program} ${_lambentctl_schemas}
            --check ${_lambentctl_page})
    include(${PHOSPHOR_LIBS_CMAKE_DIR}/PhosphorTestIsolation.cmake)
    phosphor_apply_command_test_isolation(test_lambentctl_page)
endif()
