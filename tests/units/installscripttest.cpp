#include "installscripttest.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTextStream>
#include <QUrl>
#include <QtTest>

namespace {

// The fake release of the end to end fixtures: the fake release API answer
// carries this tag (the install resolves it as the latest stable release).
constexpr char kFakeTag[] = "v9.9.9.e2e";
constexpr char kFakeVersion[] = "9.9.9.e2e";

// The distribution package asset names of the fake release (the asset names
// of the releases follow the mrspawner_<version>_<os>_<arch>.zip scheme).
constexpr char kLinuxAsset[] = "mrspawner_9.9.9.e2e_Linux_x86_64.zip";
constexpr char kDarwinAsset[] = "mrspawner_9.9.9.e2e_Darwin_arm64.zip";
constexpr char kDarwinAppAsset[] = "mrspawner_9.9.9.e2e_Darwin_arm64.app.zip";

// The banner line of the install marker of the install script: the uninstall
// script validates the marker of an install directory against it.
constexpr char kMarkerBanner[] =
        "# The install marker of the mrspawner install script (issue #78): the "
        "uninstall script of the project removes the install with the recorded "
        "directories.";

// The fake mrspawner executable of the fixture packages: it reports its
// arguments and the loader paths of the run, so the fixture verifies that the
// launcher of the install carries the library / framework paths of the
// package to the executable of the package.
constexpr char kFakeExecutable[] =
        "#!/bin/sh\n"
        "echo \"FAKE-MRSPAWNER-PACKAGE args:$*\"\n"
        "echo \"FAKE-MRSPAWNER-PACKAGE LD_LIBRARY_PATH:${LD_LIBRARY_PATH:-}\"\n"
        "echo \"FAKE-MRSPAWNER-PACKAGE DYLD_LIBRARY_PATH:${DYLD_LIBRARY_PATH:-}\"\n"
        "echo \"FAKE-MRSPAWNER-PACKAGE DYLD_FRAMEWORK_PATH:${DYLD_FRAMEWORK_PATH:-}\"\n";

// The CRC-32 of the zip archives (the reflected zlib polynomial of the
// Info-ZIP format): the fixture packages are written by the test itself (the
// QZipWriter classes of Qt are private in Qt 6), the unzip of the package
// checks the CRC of every entry of the archive.
quint32 zipCrc32(const QByteArray &data) {
    static quint32 table[256] = {};
    static bool tableReady = false;

    if (!tableReady) {
        for (quint32 i = 0; i < 256; ++i) {
            quint32 value = i;
            for (int bit = 0; bit < 8; ++bit) {
                value = (value & 1u) ? (0xEDB88320u ^ (value >> 1)) : (value >> 1);
            }

            table[i] = value;
        }

        tableReady = true;
    }

    quint32 crc = 0xFFFFFFFFu;
    for (const char byte : data) {
        crc = table[(crc ^ static_cast<quint8>(byte)) & 0xFFu] ^ (crc >> 8);
    }

    return crc ^ 0xFFFFFFFFu;
}

void appendLe16(QByteArray &out, quint16 value) {
    out.append(static_cast<char>(value & 0xFFu));
    out.append(static_cast<char>((value >> 8) & 0xFFu));
}

void appendLe32(QByteArray &out, quint32 value) {
    out.append(static_cast<char>(value & 0xFFu));
    out.append(static_cast<char>((value >> 8) & 0xFFu));
    out.append(static_cast<char>((value >> 16) & 0xFFu));
    out.append(static_cast<char>((value >> 24) & 0xFFu));
}

} // namespace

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
    installScriptRunsEndToEnd();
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
void InstallScriptTest::installScriptRunsEndToEnd() {
#if defined(Q_OS_WIN)
    // The install / uninstall scripts are POSIX sh scripts (the `curl | sh`
    // form of the issue runs them under the system shell of the machine, the
    // POSIX shell commands of the fixtures are not Windows-compatible), so
    // the end to end fixtures run on Linux and macOS only; the static checks
    // of the scripts above run on every platform.
    qInfo("The end to end fixtures of the install scripts run on Linux and macOS only: skipped on Windows (the static checks cover the scripts on every platform).");
#else
    // The sandbox of the fixtures: every fixture runs in its own subdirectory
    // of the temporary directory (isolated fixtures - the issue #78 review),
    // the fake HOME of the runs keeps the real user directories untouched.
    const QString sandbox = QDir::tempPath() + QStringLiteral("/mrspawner-install-script-e2e-")
            + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QVERIFY2(QDir().mkpath(sandbox),
             qPrintable(QStringLiteral("The fixture sandbox could not be created: ") + sandbox));

    runEndToEndLinuxBinLayout(sandbox);
    runEndToEndMacOsFlatLayout(sandbox);
    runEndToEndIntelMacOs(sandbox);
    runEndToEndForeignDirectoriesAndMarkers(sandbox);
    runEndToEndMktempFallback(sandbox);
    runEndToEndReinstallAndLegacyMarker(sandbox);

    QDir(sandbox).removeRecursively();
#endif
}

InstallScriptTest::ScriptResult InstallScriptTest::runScript(const QString &scriptPath,
                                                             const QProcessEnvironment &environment,
                                                             const QStringList &arguments) const {
    ScriptResult result;

    QProcess process;
    process.setProcessEnvironment(environment);
    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.start(QStringLiteral("sh"), QStringList() << scriptPath << arguments);

    if (!process.waitForStarted(10000)) {
        result.standardError = QStringLiteral("the script could not be started: ") + process.errorString();
        return result;
    }

    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished(5000);
        result.standardError = QStringLiteral("the script did not finish in time: ") + scriptPath;
        return result;
    }

    result.exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
    result.standardOut = QString::fromLocal8Bit(process.readAllStandardOutput());
    result.standardError = QString::fromLocal8Bit(process.readAllStandardError());
    return result;
}

QProcessEnvironment InstallScriptTest::scriptEnvironment(const QString &shimDir, const QString &homeDir,
                                                         const QString &apiDir, const QString &installDir,
                                                         const QString &binDir) const {
    // The environment of a fixture run: the fake HOME of the install, the
    // fake release API (the file:// base URL of the MRSPAWNER_API_URL
    // override), the install / bin directories of the fixture and the PATH
    // with the platform shim (the fake uname of the fixture) in front of the
    // system PATH. An empty binDir keeps the MRSPAWNER_BIN_DIR variable out
    // of the environment (the uninstall reads the bin directory of the
    // launcher from the install marker then).
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("HOME"), homeDir);
    environment.insert(QStringLiteral("MRSPAWNER_API_URL"), QUrl::fromLocalFile(apiDir).toString());
    environment.insert(QStringLiteral("MRSPAWNER_INSTALL_DIR"), installDir);

    if (!binDir.isEmpty()) {
        environment.insert(QStringLiteral("MRSPAWNER_BIN_DIR"), binDir);
    }

    environment.insert(QStringLiteral("PATH"),
                       shimDir + QLatin1Char(':') + environment.value(QStringLiteral("PATH")));
    return environment;
}

void InstallScriptTest::writeTextFile(const QString &path, const QString &content) const {
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate),
             qPrintable(QStringLiteral("The fixture file could not be opened for writing: ") + path));
    file.write(content.toUtf8());
    file.close();
}

void InstallScriptTest::writeExecutableTextFile(const QString &path, const QString &content) const {
    writeTextFile(path, content);

    const QFileDevice::Permissions permissions = QFile::permissions(path);
    QVERIFY2(QFile::setPermissions(path, permissions | QFileDevice::ExeOwner
                                          | QFileDevice::ExeGroup | QFileDevice::ExeOther),
             qPrintable(QStringLiteral("The fixture executable could not be made executable: ") + path));
}

void InstallScriptTest::writeZipFile(const QString &path, const QMap<QString, QByteArray> &files) const {
    // The minimal stored (uncompressed) zip archive of the fixture package:
    // the local file headers with the data, the central directory and the end
    // of the central directory record (the zip format of the distribution
    // packages of the releases - the QZipWriter classes of Qt are private in
    // Qt 6, so the fixture writes the archive itself). The central directory
    // entries carry the unix file mode of the entries in the external
    // attributes (the unzip of the package restores the executable bit of the
    // mrspawner executable of the package, like the release packages do).
    QByteArray archive;
    QByteArray centralDirectory;
    quint32 entryCount = 0;

    for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
        const QByteArray name = it.key().toUtf8();
        const QByteArray data = it.value();
        const quint32 crc = zipCrc32(data);
        const quint32 offset = static_cast<quint32>(archive.size());

        // The unix file mode of the entry: 0100755 for the mrspawner
        // executable of the package, 0100644 for the other files.
        const quint32 unixMode = name.endsWith("mrspawner") ? 0x81EDu : 0x81A4u;

        // The local file header of the entry.
        appendLe32(archive, 0x04034b50u);
        appendLe16(archive, 20);  // the version needed to extract
        appendLe16(archive, 0);  // the general purpose flags
        appendLe16(archive, 0);  // the compression method: stored
        appendLe16(archive, 0);  // the last mod time of the entry
        appendLe16(archive, 0);  // the last mod date of the entry
        appendLe32(archive, crc);
        appendLe32(archive, static_cast<quint32>(data.size()));
        appendLe32(archive, static_cast<quint32>(data.size()));
        appendLe16(archive, static_cast<quint16>(name.size()));
        appendLe16(archive, 0);  // the extra field length
        archive.append(name);
        archive.append(data);

        // The central directory entry of the entry.
        appendLe32(centralDirectory, 0x02014b50u);
        appendLe16(centralDirectory, static_cast<quint16>((3u << 8) | 20u)); // unix creator, version 2.0
        appendLe16(centralDirectory, 20); // the version needed to extract
        appendLe16(centralDirectory, 0);  // the general purpose flags
        appendLe16(centralDirectory, 0);  // the compression method: stored
        appendLe16(centralDirectory, 0);  // the last mod time of the entry
        appendLe16(centralDirectory, 0);  // the last mod date of the entry
        appendLe32(centralDirectory, crc);
        appendLe32(centralDirectory, static_cast<quint32>(data.size()));
        appendLe32(centralDirectory, static_cast<quint32>(data.size()));
        appendLe16(centralDirectory, static_cast<quint16>(name.size()));
        appendLe16(centralDirectory, 0);  // the extra field length
        appendLe16(centralDirectory, 0);  // the file comment length
        appendLe16(centralDirectory, 0);  // the disk number start
        appendLe16(centralDirectory, 0);  // the internal file attributes
        appendLe32(centralDirectory, unixMode << 16); // the external attributes: the unix mode
        appendLe32(centralDirectory, offset);
        centralDirectory.append(name);

        ++entryCount;
    }

    // The offset of the central directory of the archive (recorded BEFORE
    // the central directory and the end of the central directory record are
    // appended to the archive).
    const quint32 centralDirectoryOffset = static_cast<quint32>(archive.size());
    archive.append(centralDirectory);

    // The end of the central directory record of the archive.
    appendLe32(archive, 0x06054b50u);
    appendLe16(archive, 0); // the number of the disk
    appendLe16(archive, 0); // the disk with the central directory
    appendLe16(archive, static_cast<quint16>(entryCount));
    appendLe16(archive, static_cast<quint16>(entryCount));
    appendLe32(archive, static_cast<quint32>(centralDirectory.size()));
    appendLe32(archive, centralDirectoryOffset);
    appendLe16(archive, 0); // the comment length

    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate),
             qPrintable(QStringLiteral("The fixture package could not be opened for writing: ") + path));
    file.write(archive);
    file.close();
}

void InstallScriptTest::createFakeDistributionPackage(const QString &packagePath, bool flatLayout) const {
    // The fake distribution package of the two layouts of the releases: the
    // Linux / Windows package carries the mrspawner executable in bin/ (the
    // libraries in lib/, the Qt plugins in plugins/), the macOS package is
    // the flat CQtDeployer package with the executable, the project library
    // and the Qt framework in the ROOT of the archive (no bin/, lib/ or
    // plugins/ directories - the real macOS package layout of the releases).
    QMap<QString, QByteArray> files;
    if (flatLayout) {
        files.insert(QStringLiteral("mrspawner"), QByteArray(kFakeExecutable));
        files.insert(QStringLiteral("libCore.dylib"), QByteArray("fake-dylib"));
        files.insert(QStringLiteral("QtCore.framework/Versions/A/QtCore"), QByteArray("fake-framework"));
        files.insert(QStringLiteral("qt.conf"), QByteArray("[Paths]\nPrefix= ./\nLibraries= ./\n"));
    } else {
        files.insert(QStringLiteral("bin/mrspawner"), QByteArray(kFakeExecutable));
        files.insert(QStringLiteral("lib/libCore.so"), QByteArray("fake-library"));
        files.insert(QStringLiteral("plugins/platforms/libqoffscreen.so"), QByteArray("fake-qt-plugin"));
        files.insert(QStringLiteral("bin/qt.conf"), QByteArray("[Paths]\nPrefix= ./\nLibraries= ./\n"));
    }

    writeZipFile(packagePath, files);
}

void InstallScriptTest::createFakeReleaseAnswer(const QString &apiDir, const QStringList &assetUrls) const {
    // The fake releases/latest answer of the GitHub API: the pretty-printed
    // JSON document with the tag of the fake release and one asset entry per
    // download URL of the fixture packages (the install resolves the tag and
    // extracts the download URL of the package of the platform from it).
    QString json;
    json += QStringLiteral("{\n  \"tag_name\": \"") + QString::fromLatin1(kFakeTag)
            + QStringLiteral("\",\n  \"prerelease\": false,\n  \"assets\": [\n");

    for (int i = 0; i < assetUrls.size(); ++i) {
        const QString url = assetUrls.at(i);
        const QString name = QFileInfo(QUrl(url).toLocalFile()).fileName();
        json += QStringLiteral("    { \"name\": \"%1\", \"browser_download_url\": \"%2\" }%3\n")
                        .arg(name, url, i + 1 < assetUrls.size() ? QLatin1String(",") : QString());
    }

    json += QStringLiteral("  ]\n}\n");

    const QString answerPath = apiDir + QStringLiteral("/repos/QuasarApp/mr.spawner/releases/latest");
    QVERIFY2(QDir().mkpath(QFileInfo(answerPath).absolutePath()),
             qPrintable(QStringLiteral("The fake release API directory could not be created: ") + answerPath));
    writeTextFile(answerPath, json);
}

void InstallScriptTest::createPlatformShim(const QString &shimDir, const QString &systemName,
                                           const QString &machineArch, bool brokenMktemp) const {
    // The platform shim of the fixture run: the fake uname of the PATH front
    // reports the fake platform of the fixture (the install script resolves
    // the package of the platform with uname), so the fixtures run the same
    // way on every host of the test suite. The brokenMktemp flag adds a fake
    // mktemp that fails (the temporary directory fallback of the install).
    QVERIFY2(QDir().mkpath(shimDir),
             qPrintable(QStringLiteral("The fixture shim directory could not be created: ") + shimDir));

    const QString unameScript = QStringLiteral("#!/bin/sh\ncase \"$1\" in\n"
                                               "  -s) echo \"%1\" ;;\n"
                                               "  -m) echo \"%2\" ;;\n"
                                               "esac\n")
                                        .arg(systemName, machineArch);
    writeExecutableTextFile(shimDir + QStringLiteral("/uname"), unameScript);

    if (brokenMktemp) {
        writeExecutableTextFile(shimDir + QStringLiteral("/mktemp"), QStringLiteral("#!/bin/sh\nexit 1\n"));
    }
}

QString InstallScriptTest::readFile(const QString &path) const {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }

    const QByteArray content = file.readAll();
    file.close();
    return QString::fromUtf8(content);
}

void InstallScriptTest::runEndToEndLinuxBinLayout(const QString &sandbox) {
    // The Linux / Windows package layout (the executable in bin/): the real
    // install script installs the fake package, writes the install marker
    // and the launcher, the launcher runs the executable of the package with
    // the library paths of the package and the uninstall removes the install
    // (idempotent second run).
    const QString root = sandbox + QStringLiteral("/linux-bin-layout");
    QVERIFY2(QDir().mkpath(root + QStringLiteral("/dl"))
                     && QDir().mkpath(root + QStringLiteral("/home")),
             qPrintable(QStringLiteral("The fixture directories could not be created: ") + root));

    const QString package = root + QStringLiteral("/dl/") + QString::fromLatin1(kLinuxAsset);
    createFakeDistributionPackage(package, false);
    createPlatformShim(root + QStringLiteral("/shim"), QStringLiteral("Linux"), QStringLiteral("x86_64"), false);
    createFakeReleaseAnswer(root + QStringLiteral("/api"),
                            {QUrl::fromLocalFile(package).toString()});

    const QString installDir = root + QStringLiteral("/install");
    const QString binDir = root + QStringLiteral("/bin");
    const QProcessEnvironment installEnv = scriptEnvironment(root + QStringLiteral("/shim"),
                                                            root + QStringLiteral("/home"),
                                                            root + QStringLiteral("/api"),
                                                            installDir, binDir);

    const ScriptResult install = runScript(repositoryPath(QStringLiteral("scripts/install.sh")), installEnv);
    QVERIFY2(install.exitCode == 0,
             qPrintable(QStringLiteral("The install of the Linux bin-layout package failed (exit %1): %2")
                        .arg(install.exitCode).arg(install.standardError)));
    QVERIFY2(install.standardOut.contains(QStringLiteral("Mr.Spawner ") + QString::fromLatin1(kFakeVersion)
                                          + QStringLiteral(" is installed")),
             qPrintable(QStringLiteral("The install output carries no installed message: %1").arg(install.standardOut)));

    QVERIFY2(QFileInfo::exists(installDir + QStringLiteral("/bin/mrspawner")),
             qPrintable(QStringLiteral("The package executable is not installed at bin/mrspawner: %1").arg(installDir)));

    // The install marker records the directories of the install and the
    // package executable of the layout (the uninstall validates them).
    const QString marker = readFile(installDir + QStringLiteral("/.mrspawner-install"));
    QVERIFY2(marker.contains(QStringLiteral("version=") + QString::fromLatin1(kFakeVersion)),
             qPrintable(QStringLiteral("The install marker carries no version: %1").arg(marker)));
    QVERIFY2(marker.contains(QStringLiteral("tag=") + QString::fromLatin1(kFakeTag)),
             qPrintable(QStringLiteral("The install marker carries no tag: %1").arg(marker)));
    QVERIFY2(marker.contains(QStringLiteral("installDir=") + installDir),
             qPrintable(QStringLiteral("The install marker records no install directory: %1").arg(marker)));
    QVERIFY2(marker.contains(QStringLiteral("binDir=") + binDir),
             qPrintable(QStringLiteral("The install marker records no bin directory: %1").arg(marker)));
    QVERIFY2(marker.contains(QStringLiteral("executable=bin/mrspawner")),
             qPrintable(QStringLiteral("The install marker records no bin/mrspawner package executable: %1").arg(marker)));
    QVERIFY2(marker.contains(QStringLiteral("package=") + QString::fromLatin1(kLinuxAsset)),
             qPrintable(QStringLiteral("The install marker records no package asset: %1").arg(marker)));

    // The launcher of the bin directory: the install directory of the package
    // and the library / framework paths of the bin/ layout.
    const QString launcher = readFile(binDir + QStringLiteral("/mrspawner"));
    QVERIFY2(launcher.contains(QStringLiteral("MRSPAWNER_HOME='") + installDir + QLatin1Char('\'')),
             qPrintable(QStringLiteral("The launcher carries no MRSPAWNER_HOME of the install directory: %1").arg(launcher)));
    QVERIFY2(launcher.contains(QStringLiteral("MRSPAWNER_HOME/lib")),
             qPrintable(QStringLiteral("The launcher carries no lib/ library path of the package: %1").arg(launcher)));
    QVERIFY2(launcher.contains(QStringLiteral("DYLD_FRAMEWORK_PATH")),
             qPrintable(QStringLiteral("The launcher carries no DYLD framework path: %1").arg(launcher)));
    QVERIFY2((QFileInfo(binDir + QStringLiteral("/mrspawner")).permissions() & QFileDevice::ExeOwner)
                     != QFileDevice::Permissions(),
             qPrintable(QStringLiteral("The launcher is not executable: %1").arg(launcher)));

    // The launcher runs the executable of the package with the arguments of
    // the run and with the library path of the package of the layout.
    const ScriptResult run = runScript(binDir + QStringLiteral("/mrspawner"), installEnv,
                                       {QStringLiteral("-task"), QStringLiteral("hello")});
    QVERIFY2(run.exitCode == 0,
             qPrintable(QStringLiteral("The launcher run failed (exit %1): %2")
                        .arg(run.exitCode).arg(run.standardError)));
    QVERIFY2(run.standardOut.contains(QStringLiteral("FAKE-MRSPAWNER-PACKAGE args:-task hello")),
             qPrintable(QStringLiteral("The launcher does not carry the arguments to the executable of the package: %1").arg(run.standardOut)));
    QVERIFY2(run.standardOut.contains(installDir + QStringLiteral("/lib")),
             qPrintable(QStringLiteral("The launcher does not carry the lib/ library path of the package: %1").arg(run.standardOut)));

    // The uninstall: the bin directory of the launcher is resolved from the
    // install marker (no MRSPAWNER_BIN_DIR override of the run).
    const QProcessEnvironment uninstallEnv = scriptEnvironment(root + QStringLiteral("/shim"),
                                                              root + QStringLiteral("/home"),
                                                              root + QStringLiteral("/api"),
                                                              installDir, QString());
    const ScriptResult uninstall = runScript(repositoryPath(QStringLiteral("scripts/uninstall.sh")), uninstallEnv);
    QVERIFY2(uninstall.exitCode == 0
                     && uninstall.standardOut.contains(QStringLiteral("Mr.Spawner is uninstalled")),
             qPrintable(QStringLiteral("The uninstall failed (exit %1): %2 %3")
                        .arg(uninstall.exitCode).arg(uninstall.standardOut).arg(uninstall.standardError)));
    QVERIFY2(!QFileInfo::exists(installDir),
             qPrintable(QStringLiteral("The uninstall did not remove the install directory: %1").arg(installDir)));
    QVERIFY2(!QFileInfo::exists(binDir + QStringLiteral("/mrspawner")),
             qPrintable(QStringLiteral("The uninstall did not remove the launcher: %1").arg(binDir)));

    // The uninstall is idempotent: the second run reports that there is
    // nothing to remove.
    const ScriptResult second = runScript(repositoryPath(QStringLiteral("scripts/uninstall.sh")), uninstallEnv);
    QVERIFY2(second.exitCode == 0 && second.standardOut.contains(QStringLiteral("nothing to remove")),
             qPrintable(QStringLiteral("The second uninstall is not idempotent (exit %1): %2")
                        .arg(second.exitCode).arg(second.standardOut)));
}

void InstallScriptTest::runEndToEndMacOsFlatLayout(const QString &sandbox) {
    // The flat macOS package layout (the executable, the project library and
    // the Qt framework in the ROOT of the archive - the real macOS package
    // layout of the releases, the issue #78 review): the install keeps the
    // flat layout, records the root executable in the marker and writes the
    // launcher with the DYLD_* paths of the macOS dynamic loader; the review
    // mutation (the bin/mrspawner-only check of the install) fails here.
    const QString root = sandbox + QStringLiteral("/macos-flat-layout");
    QVERIFY2(QDir().mkpath(root + QStringLiteral("/dl"))
                     && QDir().mkpath(root + QStringLiteral("/home")),
             qPrintable(QStringLiteral("The fixture directories could not be created: ") + root));

    const QString package = root + QStringLiteral("/dl/") + QString::fromLatin1(kDarwinAsset);
    createFakeDistributionPackage(package, true);
    createPlatformShim(root + QStringLiteral("/shim"), QStringLiteral("Darwin"), QStringLiteral("arm64"), false);
    // The release answer carries the .app.zip decoy asset FIRST: the install
    // resolves the plain Darwin_arm64.zip package (the asset suffix skips the
    // .app.zip asset of the macOS releases).
    createFakeReleaseAnswer(root + QStringLiteral("/api"),
                            {QUrl::fromLocalFile(root + QStringLiteral("/dl/") + QString::fromLatin1(kDarwinAppAsset)).toString(),
                             QUrl::fromLocalFile(package).toString()});

    const QString installDir = root + QStringLiteral("/install");
    const QString binDir = root + QStringLiteral("/bin");
    const QProcessEnvironment installEnv = scriptEnvironment(root + QStringLiteral("/shim"),
                                                            root + QStringLiteral("/home"),
                                                            root + QStringLiteral("/api"),
                                                            installDir, binDir);

    const ScriptResult install = runScript(repositoryPath(QStringLiteral("scripts/install.sh")), installEnv);
    QVERIFY2(install.exitCode == 0,
             qPrintable(QStringLiteral("The install of the flat macOS package failed (exit %1): %2")
                        .arg(install.exitCode).arg(install.standardError)));

    QVERIFY2(QFileInfo::exists(installDir + QStringLiteral("/mrspawner")),
             qPrintable(QStringLiteral("The flat macOS package executable is not installed at the archive root: %1").arg(installDir)));
    QVERIFY2(!QFileInfo::exists(installDir + QStringLiteral("/bin/mrspawner")),
             qPrintable(QStringLiteral("The install invents a bin/ directory of the flat macOS package: %1").arg(installDir)));

    const QString marker = readFile(installDir + QStringLiteral("/.mrspawner-install"));
    QVERIFY2(marker.contains(QStringLiteral("executable=mrspawner")),
             qPrintable(QStringLiteral("The install marker of the flat package records no root executable: %1").arg(marker)));
    QVERIFY2(marker.contains(QStringLiteral("package=") + QString::fromLatin1(kDarwinAsset)),
             qPrintable(QStringLiteral("The install of the flat macOS package resolved no plain Darwin asset: %1").arg(marker)));

    // The launcher of the flat layout: the DYLD_* paths of the macOS dynamic
    // loader point at the ROOT of the package (the project libraries and the
    // Qt frameworks are next to the executable) and the launcher starts the
    // root executable.
    const QString launcher = readFile(binDir + QStringLiteral("/mrspawner"));
    QVERIFY2(launcher.contains(QStringLiteral("DYLD_LIBRARY_PATH=\"$MRSPAWNER_HOME${")),
             qPrintable(QStringLiteral("The launcher of the flat package carries no DYLD_LIBRARY_PATH of the package root: %1").arg(launcher)));
    QVERIFY2(launcher.contains(QStringLiteral("DYLD_FRAMEWORK_PATH=\"$MRSPAWNER_HOME${")),
             qPrintable(QStringLiteral("The launcher of the flat package carries no DYLD_FRAMEWORK_PATH of the package root: %1").arg(launcher)));
    QVERIFY2(launcher.contains(QStringLiteral("exec \"$MRSPAWNER_HOME/mrspawner\"")),
             qPrintable(QStringLiteral("The launcher of the flat package does not start the root executable: %1").arg(launcher)));
    QVERIFY2(!launcher.contains(QStringLiteral("bin/mrspawner")),
             qPrintable(QStringLiteral("The launcher of the flat package carries a bin/ path: %1").arg(launcher)));

    const ScriptResult run = runScript(binDir + QStringLiteral("/mrspawner"), installEnv,
                                       {QStringLiteral("--help")});
    QVERIFY2(run.exitCode == 0,
             qPrintable(QStringLiteral("The launcher run of the flat package failed (exit %1): %2")
                        .arg(run.exitCode).arg(run.standardError)));
    QVERIFY2(run.standardOut.contains(QStringLiteral("FAKE-MRSPAWNER-PACKAGE args:--help")),
             qPrintable(QStringLiteral("The launcher of the flat package does not carry the arguments: %1").arg(run.standardOut)));

    bool dyldLibraryPathCarriesInstall = false;
    bool dyldFrameworkPathCarriesInstall = false;
    const QStringList runLines = run.standardOut.split(QLatin1Char('\n'));
    for (const QString &line : runLines) {
        if (line.startsWith(QLatin1String("FAKE-MRSPAWNER-PACKAGE DYLD_LIBRARY_PATH:"))
                && line.contains(installDir)) {
            dyldLibraryPathCarriesInstall = true;
        }

        if (line.startsWith(QLatin1String("FAKE-MRSPAWNER-PACKAGE DYLD_FRAMEWORK_PATH:"))
                && line.contains(installDir)) {
            dyldFrameworkPathCarriesInstall = true;
        }
    }

    QVERIFY2(dyldLibraryPathCarriesInstall,
             qPrintable(QStringLiteral("The DYLD_LIBRARY_PATH of the flat package run carries no package root: %1").arg(run.standardOut)));
    QVERIFY2(dyldFrameworkPathCarriesInstall,
             qPrintable(QStringLiteral("The DYLD_FRAMEWORK_PATH of the flat package run carries no package root: %1").arg(run.standardOut)));

    const QProcessEnvironment uninstallEnv = scriptEnvironment(root + QStringLiteral("/shim"),
                                                              root + QStringLiteral("/home"),
                                                              root + QStringLiteral("/api"),
                                                              installDir, QString());
    const ScriptResult uninstall = runScript(repositoryPath(QStringLiteral("scripts/uninstall.sh")), uninstallEnv);
    QVERIFY2(uninstall.exitCode == 0 && uninstall.standardOut.contains(QStringLiteral("Mr.Spawner is uninstalled")),
             qPrintable(QStringLiteral("The uninstall of the flat package install failed (exit %1): %2 %3")
                        .arg(uninstall.exitCode).arg(uninstall.standardOut).arg(uninstall.standardError)));
    QVERIFY2(!QFileInfo::exists(installDir) && !QFileInfo::exists(binDir + QStringLiteral("/mrspawner")),
             qPrintable(QStringLiteral("The uninstall did not remove the flat package install: %1").arg(installDir)));
}

void InstallScriptTest::runEndToEndIntelMacOs(const QString &sandbox) {
    // The Intel macOS report: the macOS distribution of the project is
    // published for Apple Silicon only (the releases carry the Darwin_arm64
    // package, the macOS build host of the project is an Apple Silicon
    // runner), so the install of an Intel Mac fails with the reason instead
    // of failing on the download of a missing asset (the issue #78 review).
    const QString root = sandbox + QStringLiteral("/intel-macos");
    QVERIFY2(QDir().mkpath(root + QStringLiteral("/dl"))
                     && QDir().mkpath(root + QStringLiteral("/home")),
             qPrintable(QStringLiteral("The fixture directories could not be created: ") + root));

    createFakeDistributionPackage(root + QStringLiteral("/dl/") + QString::fromLatin1(kDarwinAsset), true);
    createPlatformShim(root + QStringLiteral("/shim"), QStringLiteral("Darwin"), QStringLiteral("x86_64"), false);
    createFakeReleaseAnswer(root + QStringLiteral("/api"),
                            {QUrl::fromLocalFile(root + QStringLiteral("/dl/") + QString::fromLatin1(kDarwinAsset)).toString()});

    const QString installDir = root + QStringLiteral("/install");
    const ScriptResult install = runScript(repositoryPath(QStringLiteral("scripts/install.sh")),
                                           scriptEnvironment(root + QStringLiteral("/shim"),
                                                             root + QStringLiteral("/home"),
                                                             root + QStringLiteral("/api"),
                                                             installDir, root + QStringLiteral("/bin")));

    QVERIFY2(install.exitCode == 1,
             qPrintable(QStringLiteral("The Intel macOS install must fail with exit 1 (got %1): %2")
                        .arg(install.exitCode).arg(install.standardError)));
    QVERIFY2(install.standardError.contains(QStringLiteral("Apple Silicon")),
             qPrintable(QStringLiteral("The Intel macOS install reports no Apple Silicon reason: %1").arg(install.standardError)));
    QVERIFY2(install.standardError.contains(QStringLiteral("Darwin_x86_64")),
             qPrintable(QStringLiteral("The Intel macOS install reports no Darwin_x86_64 asset: %1").arg(install.standardError)));
    QVERIFY2(!QFileInfo::exists(installDir),
             qPrintable(QStringLiteral("The failed Intel macOS install created the install directory: %1").arg(installDir)));
}

void InstallScriptTest::runEndToEndForeignDirectoriesAndMarkers(const QString &sandbox) {
    // The refusals of the install and the uninstall (the issue #78 review):
    // a foreign non-empty directory is not touched by the install, a forged
    // install marker (a foreign directory that carries a marker file) does
    // not authorize the removal of the directory by the uninstall, a marker
    // that records another install directory does not authorize the removal
    // and a marker alone (without the package executable of the install) does
    // not authorize the replacement of the directory by the install.
    const QString root = sandbox + QStringLiteral("/foreign");
    QVERIFY2(QDir().mkpath(root + QStringLiteral("/dl"))
                     && QDir().mkpath(root + QStringLiteral("/home")),
             qPrintable(QStringLiteral("The fixture directories could not be created: ") + root));

    const QString package = root + QStringLiteral("/dl/") + QString::fromLatin1(kLinuxAsset);
    createFakeDistributionPackage(package, false);
    createPlatformShim(root + QStringLiteral("/shim"), QStringLiteral("Linux"), QStringLiteral("x86_64"), false);
    createFakeReleaseAnswer(root + QStringLiteral("/api"),
                            {QUrl::fromLocalFile(package).toString()});

    // (a) The install into a foreign non-empty directory is refused.
    const QString foreign = root + QStringLiteral("/foreign-install-dir");
    QVERIFY2(QDir().mkpath(foreign), qPrintable(foreign));
    writeTextFile(foreign + QStringLiteral("/keepme.txt"), QStringLiteral("keep me"));

    const ScriptResult foreignInstall = runScript(repositoryPath(QStringLiteral("scripts/install.sh")),
                                                  scriptEnvironment(root + QStringLiteral("/shim"),
                                                                    root + QStringLiteral("/home"),
                                                                    root + QStringLiteral("/api"),
                                                                    foreign, root + QStringLiteral("/foreign-bin")));
    QVERIFY2(foreignInstall.exitCode == 1,
             qPrintable(QStringLiteral("The install into a foreign directory must fail with exit 1 (got %1): %2")
                        .arg(foreignInstall.exitCode).arg(foreignInstall.standardError)));
    QVERIFY2(foreignInstall.standardError.contains(QStringLiteral("not a mrspawner install")),
             qPrintable(QStringLiteral("The foreign directory install reports no refusal: %1").arg(foreignInstall.standardError)));
    QVERIFY2(QFileInfo::exists(foreign + QStringLiteral("/keepme.txt")),
             qPrintable(QStringLiteral("The install touched the foreign directory: %1").arg(foreign)));

    // (b) The uninstall refuses a foreign directory with a forged marker: the
    // marker carries no package executable of an install.
    const QString forged = root + QStringLiteral("/forged-marker");
    QVERIFY2(QDir().mkpath(forged), qPrintable(forged));
    writeTextFile(forged + QStringLiteral("/.mrspawner-install"),
                  QStringLiteral("%1\nversion=1.0.0\ntag=v1.0.0\ninstallDir=%2\nbinDir=%3\n"
                                 "launcher=%3/mrspawner\npackage=mrspawner_1.0.0_Linux_x86_64.zip\n")
                          .arg(QString::fromLatin1(kMarkerBanner), forged, root + QStringLiteral("/forged-bin")));

    const ScriptResult forgedUninstall = runScript(repositoryPath(QStringLiteral("scripts/uninstall.sh")),
                                                   scriptEnvironment(root + QStringLiteral("/shim"),
                                                                     root + QStringLiteral("/home"),
                                                                     root + QStringLiteral("/api"),
                                                                     forged, QString()));
    QVERIFY2(forgedUninstall.exitCode == 1,
             qPrintable(QStringLiteral("The uninstall of a forged marker directory must fail with exit 1 (got %1): %2")
                        .arg(forgedUninstall.exitCode).arg(forgedUninstall.standardError)));
    QVERIFY2(forgedUninstall.standardError.contains(QStringLiteral("refusing to remove")),
             qPrintable(QStringLiteral("The forged marker uninstall reports no refusal: %1").arg(forgedUninstall.standardError)));
    QVERIFY2(QFileInfo::exists(forged + QStringLiteral("/.mrspawner-install")),
             qPrintable(QStringLiteral("The uninstall touched the forged marker directory: %1").arg(forged)));

    // (c) The uninstall refuses a marker that records another install
    // directory (the directory carries the package executable, but the marker
    // does not belong to this directory).
    const QString mismatch = root + QStringLiteral("/mismatched-marker");
    QVERIFY2(QDir().mkpath(mismatch + QStringLiteral("/bin")), qPrintable(mismatch));
    writeTextFile(mismatch + QStringLiteral("/bin/mrspawner"), QString::fromLatin1(kFakeExecutable));
    writeTextFile(mismatch + QStringLiteral("/.mrspawner-install"),
                  QStringLiteral("%1\nversion=1.0.0\ntag=v1.0.0\ninstallDir=/nonexistent/other/install\n"
                                 "binDir=%2\nlauncher=%2/mrspawner\nexecutable=bin/mrspawner\n"
                                 "package=mrspawner_1.0.0_Linux_x86_64.zip\n")
                          .arg(QString::fromLatin1(kMarkerBanner), root + QStringLiteral("/mismatch-bin")));

    const ScriptResult mismatchUninstall = runScript(repositoryPath(QStringLiteral("scripts/uninstall.sh")),
                                                     scriptEnvironment(root + QStringLiteral("/shim"),
                                                                       root + QStringLiteral("/home"),
                                                                       root + QStringLiteral("/api"),
                                                                       mismatch, QString()));
    QVERIFY2(mismatchUninstall.exitCode == 1,
             qPrintable(QStringLiteral("The uninstall of a mismatched marker must fail with exit 1 (got %1): %2")
                        .arg(mismatchUninstall.exitCode).arg(mismatchUninstall.standardError)));
    QVERIFY2(mismatchUninstall.standardError.contains(QStringLiteral("refusing to remove")),
             qPrintable(QStringLiteral("The mismatched marker uninstall reports no refusal: %1").arg(mismatchUninstall.standardError)));
    QVERIFY2(QFileInfo::exists(mismatch + QStringLiteral("/bin/mrspawner")),
             qPrintable(QStringLiteral("The uninstall touched the mismatched marker directory: %1").arg(mismatch)));

    // (d) The install refuses to replace a directory that carries an install
    // marker of the directory only (no package executable: a marker file
    // alone does not identify an install).
    const QString markerOnly = root + QStringLiteral("/marker-only");
    QVERIFY2(QDir().mkpath(markerOnly), qPrintable(markerOnly));
    writeTextFile(markerOnly + QStringLiteral("/keepme.txt"), QStringLiteral("keep me"));
    writeTextFile(markerOnly + QStringLiteral("/.mrspawner-install"),
                  QStringLiteral("%1\nversion=1.0.0\ntag=v1.0.0\ninstallDir=%2\nbinDir=%3\n"
                                 "launcher=%3/mrspawner\npackage=mrspawner_1.0.0_Linux_x86_64.zip\n")
                          .arg(QString::fromLatin1(kMarkerBanner), markerOnly, root + QStringLiteral("/marker-only-bin")));

    const ScriptResult markerOnlyInstall = runScript(repositoryPath(QStringLiteral("scripts/install.sh")),
                                                     scriptEnvironment(root + QStringLiteral("/shim"),
                                                                       root + QStringLiteral("/home"),
                                                                       root + QStringLiteral("/api"),
                                                                       markerOnly, root + QStringLiteral("/marker-only-bin")));
    QVERIFY2(markerOnlyInstall.exitCode == 1,
             qPrintable(QStringLiteral("The install must refuse to replace a marker-only directory (got %1): %2")
                        .arg(markerOnlyInstall.exitCode).arg(markerOnlyInstall.standardError)));
    QVERIFY2(QFileInfo::exists(markerOnly + QStringLiteral("/keepme.txt")),
             qPrintable(QStringLiteral("The install touched the marker-only directory: %1").arg(markerOnly)));
}

void InstallScriptTest::runEndToEndMktempFallback(const QString &sandbox) {
    // The temporary directory fallback of the install: a machine without a
    // working mktemp (the fake mktemp of the shim fails) - the install
    // creates the fallback temporary directory itself instead of failing on
    // the first download into the missing directory (the issue #78 review).
    const QString root = sandbox + QStringLiteral("/mktemp-fallback");
    QVERIFY2(QDir().mkpath(root + QStringLiteral("/dl"))
                     && QDir().mkpath(root + QStringLiteral("/home")),
             qPrintable(QStringLiteral("The fixture directories could not be created: ") + root));

    const QString package = root + QStringLiteral("/dl/") + QString::fromLatin1(kLinuxAsset);
    createFakeDistributionPackage(package, false);
    createPlatformShim(root + QStringLiteral("/shim"), QStringLiteral("Linux"), QStringLiteral("x86_64"), true);
    createFakeReleaseAnswer(root + QStringLiteral("/api"),
                            {QUrl::fromLocalFile(package).toString()});

    const QString installDir = root + QStringLiteral("/install");
    const ScriptResult install = runScript(repositoryPath(QStringLiteral("scripts/install.sh")),
                                           scriptEnvironment(root + QStringLiteral("/shim"),
                                                             root + QStringLiteral("/home"),
                                                             root + QStringLiteral("/api"),
                                                             installDir, root + QStringLiteral("/bin")));

    QVERIFY2(install.exitCode == 0,
             qPrintable(QStringLiteral("The install failed on the machine without a working mktemp (exit %1): %2")
                        .arg(install.exitCode).arg(install.standardError)));
    QVERIFY2(QFileInfo::exists(installDir + QStringLiteral("/bin/mrspawner")),
             qPrintable(QStringLiteral("The fallback install did not install the package executable: %1").arg(installDir)));
    QVERIFY2(QFileInfo::exists(root + QStringLiteral("/bin/mrspawner")),
             qPrintable(QStringLiteral("The fallback install did not write the launcher: %1").arg(root)));
}

void InstallScriptTest::runEndToEndReinstallAndLegacyMarker(const QString &sandbox) {
    // The reinstall replaces the previous install (the package executable of
    // the layout identifies it), and the legacy install marker of the older
    // script versions (no executable field) is uninstalled with the recorded
    // directories and the default bin/mrspawner executable.
    const QString root = sandbox + QStringLiteral("/reinstall-legacy");
    QVERIFY2(QDir().mkpath(root + QStringLiteral("/dl"))
                     && QDir().mkpath(root + QStringLiteral("/home")),
             qPrintable(QStringLiteral("The fixture directories could not be created: ") + root));

    const QString package = root + QStringLiteral("/dl/") + QString::fromLatin1(kLinuxAsset);
    createFakeDistributionPackage(package, false);
    createPlatformShim(root + QStringLiteral("/shim"), QStringLiteral("Linux"), QStringLiteral("x86_64"), false);
    createFakeReleaseAnswer(root + QStringLiteral("/api"),
                            {QUrl::fromLocalFile(package).toString()});

    const QString installDir = root + QStringLiteral("/install");
    const QString binDir = root + QStringLiteral("/bin");
    const QProcessEnvironment installEnv = scriptEnvironment(root + QStringLiteral("/shim"),
                                                            root + QStringLiteral("/home"),
                                                            root + QStringLiteral("/api"),
                                                            installDir, binDir);

    const ScriptResult first = runScript(repositoryPath(QStringLiteral("scripts/install.sh")), installEnv);
    QVERIFY2(first.exitCode == 0,
             qPrintable(QStringLiteral("The first install failed (exit %1): %2")
                        .arg(first.exitCode).arg(first.standardError)));

    const ScriptResult second = runScript(repositoryPath(QStringLiteral("scripts/install.sh")), installEnv);
    QVERIFY2(second.exitCode == 0 && second.standardOut.contains(QStringLiteral("Removing the previous install")),
             qPrintable(QStringLiteral("The reinstall does not replace the previous install (exit %1): %2")
                        .arg(second.exitCode).arg(second.standardOut)));
    QVERIFY2(QFileInfo::exists(installDir + QStringLiteral("/bin/mrspawner")),
             qPrintable(QStringLiteral("The reinstall did not install the package executable: %1").arg(installDir)));

    // The legacy marker of the older script versions: the executable field is
    // removed from the marker of the install, the uninstall validates the
    // marker with the default bin/mrspawner executable of the layout.
    const QStringList markerLines = readFile(installDir + QStringLiteral("/.mrspawner-install")).split(QLatin1Char('\n'));
    QString legacyMarker;
    for (const QString &line : markerLines) {
        if (line.startsWith(QLatin1String("executable="))) {
            continue;
        }

        legacyMarker += line + QLatin1Char('\n');
    }

    writeTextFile(installDir + QStringLiteral("/.mrspawner-install"), legacyMarker);

    const QProcessEnvironment uninstallEnv = scriptEnvironment(root + QStringLiteral("/shim"),
                                                              root + QStringLiteral("/home"),
                                                              root + QStringLiteral("/api"),
                                                              installDir, QString());
    const ScriptResult uninstall = runScript(repositoryPath(QStringLiteral("scripts/uninstall.sh")), uninstallEnv);
    QVERIFY2(uninstall.exitCode == 0 && uninstall.standardOut.contains(QStringLiteral("Mr.Spawner is uninstalled")),
             qPrintable(QStringLiteral("The uninstall of the legacy marker install failed (exit %1): %2 %3")
                        .arg(uninstall.exitCode).arg(uninstall.standardOut).arg(uninstall.standardError)));
    QVERIFY2(!QFileInfo::exists(installDir),
             qPrintable(QStringLiteral("The uninstall did not remove the legacy marker install: %1").arg(installDir)));
}
