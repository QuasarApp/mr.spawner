//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INSTALLSCRIPTTEST_H
#define INSTALLSCRIPTTEST_H

#include "test.h"

#include <QString>

/**
 * @brief The InstallScriptTest class
 *
 * The verification of the fast install / uninstall scripts of the project
 * (issue #78): the `scripts/install.sh` script downloads the LATEST STABLE
 * release of the project (the latest non-prerelease GitHub release of the
 * repository) and installs it on the machine, the `scripts/uninstall.sh`
 * script removes that install, and both scripts are published in the root of
 * the documentation site (the `curl -fsSL <site>/install.sh | sh` form of the
 * issue).
 *
 * The test verifies the scripts against the project with the static checks of
 * the repository (the scripts themselves are NOT executed by the test: the
 * POSIX shell commands of the scripts are not Windows-compatible, and the
 * executable bit of a script can not be asserted on the Windows file system):
 *
 *  - the install script is a POSIX sh script that resolves the latest stable
 *    release (the releases/latest endpoint of the GitHub API), downloads the
 *    zip distribution package of the platform, installs it into the install
 *    directory and writes the mrspawner launcher into the bin directory,
 *  - the uninstall script removes the install directory and the launcher of
 *    the install (the .mrspawner-install marker of the install),
 *  - the build script of the documentation site publishes both scripts in the
 *    root of the site (the target of the `curl | sh` form of the issue),
 *  - the installation documentation of the project documents the two commands
 *    of the issue and the site navigation carries the documentation page.
 */
class InstallScriptTest : public Test
{
public:
    InstallScriptTest() = default;

    void test() override;

private:
    void installScriptInstallsTheLatestStableRelease();
    void uninstallScriptRemovesTheInstall();
    void sitePublishesTheScripts();
    void installationIsDocumented();

    QString repositoryPath(const QString &relativePath) const;
    QString readText(const QString &relativePath) const;
};

#endif // INSTALLSCRIPTTEST_H