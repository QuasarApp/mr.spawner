#include "installscripttest.h"

#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QtTest>

QString InstallScriptTest::repositoryPath(const QString &relativePath) const {
    return QDir(QString::fromLatin1(MRSPAWNER_SOURCE_DIR)).filePath(relativePath);
}

QString InstallScriptTest::readText(const QString &relativePath) const {
    QFile file(repositoryPath(relativePath));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }

    QTextStream stream(&file);
    const QString content = stream.readAll();
    file.close();
    return content;
}

void InstallScriptTest::test() {
    installScriptInstallsTheLatestStableRelease();
    uninstallScriptRemovesTheInstall();
    sitePublishesTheScripts();
    installationIsDocumented();
}

void InstallScriptTest::installScriptInstallsTheLatestStableRelease() {
    const QString script = readText(QStringLiteral("scripts/install.sh"));
    QVERIFY2(!script.trimmed().isEmpty(),
             qPrintable(QStringLiteral("The install script could not be read: scripts/install.sh")));

    // The script is a POSIX sh script: the `curl -fsSL <site>/install.sh | sh`
    // form of the issue runs it under the system shell of the machine, so the
    // first line of the script is a sh shebang. The executable bit of the
    // script can not be asserted in the test (the Windows file system carries
    // no executable bit for the .sh files), the shebang is the cross-platform
    // proof that the script is a shell script of the project.
    const QStringList lines = script.split(QLatin1Char('\n'));
    QVERIFY2(lines.first().startsWith(QLatin1String("#!"))
                 && lines.first().contains(QLatin1String("sh")),
             qPrintable(QStringLiteral("The install script carries no sh shebang: scripts/install.sh")));

    // The script installs the LATEST STABLE release: the releases/latest
    // endpoint of the GitHub API answers the latest non-prerelease release of
    // the repository (the prerelease builds of the release action are not
    // installed).
    QVERIFY2(script.contains(QLatin1String("releases/latest")),
             qPrintable(QStringLiteral("The install script does not resolve the latest stable release"
                                       " (the releases/latest endpoint): scripts/install.sh")));

    // The script detects the platform of the machine (the package names of the
    // release carry the system and the architecture of the host) and downloads
    // the zip distribution package of the platform.
    QVERIFY2(script.contains(QLatin1String("uname -s")) && script.contains(QLatin1String("uname -m")),
             qPrintable(QStringLiteral("The install script detects no platform (uname): scripts/install.sh")));
    QVERIFY2(script.contains(QLatin1String("mrspawner_")) && script.contains(QLatin1String(".zip")),
             qPrintable(QStringLiteral("The install script downloads no mrspawner zip distribution"
                                       " package: scripts/install.sh")));

    // The script installs the package into the install directory, writes the
    // mrspawner launcher of the bin directory and records the directories of
    // the install in the install marker of the install (the MRSPAWNER_HOME
    // wrapper marker of the launcher, the MRSPAWNER_INSTALL_DIR /
    // MRSPAWNER_BIN_DIR environment overrides).
    QVERIFY2(script.contains(QLatin1String("MRSPAWNER_INSTALL_DIR"))
                 && script.contains(QLatin1String("MRSPAWNER_BIN_DIR")),
             qPrintable(QStringLiteral("The install script carries no MRSPAWNER_INSTALL_DIR /"
                                       " MRSPAWNER_BIN_DIR overrides: scripts/install.sh")));
    QVERIFY2(script.contains(QLatin1String(".mrspawner-install")),
             qPrintable(QStringLiteral("The install script writes no install marker:"
                                       " scripts/install.sh")));
    QVERIFY2(script.contains(QLatin1String("MRSPAWNER_HOME")),
             qPrintable(QStringLiteral("The install script writes no mrspawner launcher:"
                                       " scripts/install.sh")));
}

void InstallScriptTest::uninstallScriptRemovesTheInstall() {
    const QString script = readText(QStringLiteral("scripts/uninstall.sh"));
    QVERIFY2(!script.trimmed().isEmpty(),
             qPrintable(QStringLiteral("The uninstall script could not be read: scripts/uninstall.sh")));

    // The same POSIX sh form as the install script (the shebang of the `curl |
    // sh` invocation of the issue).
    const QStringList lines = script.split(QLatin1Char('\n'));
    QVERIFY2(lines.first().startsWith(QLatin1String("#!"))
                 && lines.first().contains(QLatin1String("sh")),
             qPrintable(QStringLiteral("The uninstall script carries no sh shebang:"
                                       " scripts/uninstall.sh")));

    // The script removes the install of the install script: the install
    // directory (the .mrspawner-install marker of the install) and the
    // mrspawner launcher of the bin directory (the MRSPAWNER_INSTALL_DIR /
    // MRSPAWNER_BIN_DIR overrides of the install script).
    QVERIFY2(script.contains(QLatin1String(".mrspawner-install")),
             qPrintable(QStringLiteral("The uninstall script reads no install marker:"
                                       " scripts/uninstall.sh")));
    QVERIFY2(script.contains(QLatin1String("MRSPAWNER_INSTALL_DIR"))
                 && script.contains(QLatin1String("MRSPAWNER_BIN_DIR")),
             qPrintable(QStringLiteral("The uninstall script carries no MRSPAWNER_INSTALL_DIR /"
                                       " MRSPAWNER_BIN_DIR overrides: scripts/uninstall.sh")));
    QVERIFY2(script.contains(QLatin1String("rm -rf")) && script.contains(QLatin1String("bin/mrspawner")),
             qPrintable(QStringLiteral("The uninstall script removes no install directory or no"
                                       " launcher: scripts/uninstall.sh")));
}

void InstallScriptTest::sitePublishesTheScripts() {
    // The fast install of the issue is the `curl -fsSL <site>/install.sh | sh`
    // form, so the build script of the documentation site (scripts/build-docs.sh,
    // run by the Deploy Documentation workflow) publishes BOTH scripts in the
    // root of the built site (the GitHub Pages deployment serves them verbatim).
    const QString buildScript = readText(QStringLiteral("scripts/build-docs.sh"));
    QVERIFY2(!buildScript.isEmpty(),
             qPrintable(QStringLiteral("The build script of the site could not be read:"
                                       " scripts/build-docs.sh")));

    // The publication lines of the build script are ACTIVE copy commands into
    // the site directory of the build (a commented-out copy line does not
    // publish the scripts of the site - the mutation check of this test
    // commented the copy line out and the test failed with it).
    bool installsPublished = false;
    bool uninstallsPublished = false;
    const QStringList lines = buildScript.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QLatin1String("cp scripts/install.sh"))
                && trimmed.contains(QLatin1String("${SITE_DIR}/install.sh"))) {
            installsPublished = true;
        }

        if (trimmed.startsWith(QLatin1String("cp scripts/uninstall.sh"))
                && trimmed.contains(QLatin1String("${SITE_DIR}/uninstall.sh"))) {
            uninstallsPublished = true;
        }
    }

    QVERIFY2(installsPublished,
             qPrintable(QStringLiteral("The build script of the site does not publish the install"
                                       " script in the root of the site: scripts/build-docs.sh")));
    QVERIFY2(uninstallsPublished,
             qPrintable(QStringLiteral("The build script of the site does not publish the uninstall"
                                       " script in the root of the site: scripts/build-docs.sh")));
}

void InstallScriptTest::installationIsDocumented() {
    // The installation documentation of the project carries the two commands of
    // the issue (the published install / uninstall scripts of the site) and the
    // site navigation carries the documentation page (the documentationTest site
    // check verifies the navigation both ways; the pin here keeps the
    // installation documentation of the issue navigable on the site).
    const QString page = readText(QStringLiteral("documentation/install.md"));
    QVERIFY2(!page.trimmed().isEmpty(),
             qPrintable(QStringLiteral("The installation documentation could not be read:"
                                       " documentation/install.md")));
    QVERIFY2(page.startsWith(QLatin1String("# ")),
             qPrintable(QStringLiteral("The installation documentation is not a markdown document")));
    QVERIFY2(page.contains(QLatin1String("curl -fsSL https://quasarapp.github.io/mr.spawner/install.sh | sh")),
             qPrintable(QStringLiteral("The installation documentation carries no install command of the"
                                       " issue: documentation/install.md")));
    QVERIFY2(page.contains(QLatin1String("curl -fsSL https://quasarapp.github.io/mr.spawner/uninstall.sh | sh")),
             qPrintable(QStringLiteral("The installation documentation carries no uninstall command of the"
                                       " issue: documentation/install.md")));

    const QString siteConfig = readText(QStringLiteral("mkdocs.yml"));
    QVERIFY2(siteConfig.contains(QLatin1String("documentation/install.md")),
             qPrintable(QStringLiteral("The installation documentation page is not a page of the site:"
                                       " mkdocs.yml")));
}