//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INSTALLSCRIPTTEST_H
#define INSTALLSCRIPTTEST_H

#include "test.h"

#include <QByteArray>
#include <QMap>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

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
 * The test verifies the scripts with the static checks of the repository and
 * with ISOLATED END TO END FIXTURES of the real scripts (the issue #78 review:
 * the substring checks alone miss the real package layouts and the execution
 * of the scripts):
 *
 *  - the static checks: the install script is a POSIX sh script that resolves
 *    the latest stable release (the releases/latest endpoint of the GitHub
 *    API), downloads the zip distribution package of the platform, installs it
 *    into the install directory and writes the mrspawner launcher into the bin
 *    directory; the uninstall script removes the install directory and the
 *    launcher of the install; the build script of the documentation site
 *    publishes both scripts in the root of the site; the installation
 *    documentation carries the two commands of the issue and the site
 *    navigation carries the documentation page,
 *  - the end to end fixtures (Linux and macOS only - the scripts are POSIX sh
 *    scripts, the static checks run on every platform): every fixture runs the
 *    REAL scripts with QProcess against a fake release API (a `file://` base
 *    URL of the MRSPAWNER_API_URL override) and fake zip distribution packages
 *    (QZipWriter) of the two package layouts of the releases - the Linux /
 *    Windows package with the executable in bin/ and the flat macOS package
 *    with the executable, the project libraries and the Qt frameworks in the
 *    archive root (the fake platform of the fixture is a `uname` shim of the
 *    PATH of the run): the install of both layouts (the package executable,
 *    the install marker with the recorded directories and the package
 *    executable, the layout aware launcher with the LD_* / DYLD_* loader
 *    paths), the launcher run (the arguments and the loader paths of the
 *    package reach the executable of the package), the uninstall (the install
 *    directory and the launcher removed, idempotent second run), the Intel
 *    macOS report (the releases carry the Apple Silicon package only), the
 *    foreign directory / forged marker / mismatched marker refusals of the
 *    install and the uninstall, the temporary directory fallback of the
 *    machine without a working mktemp, the reinstall replacement and the
 *    legacy install marker of the older script versions.
 */
class InstallScriptTest : public Test
{
public:
    InstallScriptTest() = default;

    void test() override;

private:
    // The static checks of the scripts of the repository.
    void installScriptInstallsTheLatestStableRelease();
    void uninstallScriptRemovesTheInstall();
    void sitePublishesTheScripts();
    void installationIsDocumented();

    // The isolated end to end fixtures of the real scripts (the issue #78
    // review): the fixtures run the scripts with QProcess against the fake
    // release API and the fake distribution packages of the two package
    // layouts (Linux bin/ layout, flat macOS layout).
    void installScriptRunsEndToEnd();
    void runEndToEndLinuxBinLayout(const QString &sandbox);
    void runEndToEndMacOsFlatLayout(const QString &sandbox);
    void runEndToEndIntelMacOs(const QString &sandbox);
    void runEndToEndForeignDirectoriesAndMarkers(const QString &sandbox);
    void runEndToEndMktempFallback(const QString &sandbox);
    void runEndToEndReinstallAndLegacyMarker(const QString &sandbox);

    QString repositoryPath(const QString &relativePath) const;
    QString readText(const QString &relativePath) const;

    // The fixture helpers of the end to end runs.
    struct ScriptResult {
        int exitCode = -1;
        QString standardOut;
        QString standardError;
    };

    ScriptResult runScript(const QString &scriptPath, const QProcessEnvironment &environment,
                           const QStringList &arguments = QStringList()) const;
    QProcessEnvironment scriptEnvironment(const QString &shimDir, const QString &homeDir,
                                          const QString &apiDir, const QString &installDir,
                                          const QString &binDir) const;
    void writeTextFile(const QString &path, const QString &content) const;
    void writeExecutableTextFile(const QString &path, const QString &content) const;
    void writeZipFile(const QString &path, const QMap<QString, QByteArray> &files) const;
    void createFakeDistributionPackage(const QString &packagePath, bool flatLayout) const;
    void createFakeReleaseAnswer(const QString &apiDir, const QStringList &assetUrls) const;
    void createPlatformShim(const QString &shimDir, const QString &systemName,
                            const QString &machineArch, bool brokenMktemp) const;
    QString readFile(const QString &path) const;
};

#endif // INSTALLSCRIPTTEST_H