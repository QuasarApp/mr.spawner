//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/tools/findfilestool.h"

#include "private/toolutils.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>

namespace MrSpawner {

ToolResult FindFilesTool::execute(const ToolRequest &request) {
    const QJsonObject parameters = request.parameters;
    if (!parameters.contains(QStringLiteral("pattern"))) {
        return missingParameter(QStringLiteral("pattern"));
    }

    const QString pattern = parameters.value(QStringLiteral("pattern")).toString();
    const QString path = paramString(QStringLiteral("path"),
                                      parameters.value(QStringLiteral("path")));
    const QRegularExpression patternRegex = ToolUtils::globToRegex(pattern);
    const bool matchBaseName = !pattern.contains(QLatin1Char('/'));

    QDir dir(resolvePath(path));
    if (!dir.exists()) {
        return errorResult(QStringLiteral("Directory not found: %1").arg(dir.absolutePath()));
    }

    const QString rootPath = dir.absolutePath();
    const QStringList ignored = ToolUtils::ignoredDirectories();

    QStringList matches;
    bool truncated = false;
    QDirIterator iterator(rootPath,
                          QDir::Files | QDir::NoSymLinks | QDir::NoDotAndDotDot,
                          QDirIterator::Subdirectories);

    while (iterator.hasNext()) {
        const QString filePath = iterator.next();
        QString relative = filePath.mid(rootPath.size() + 1);
        relative.replace(QLatin1Char('\\'), QLatin1Char('/'));

        // Skip the entries under the noise directories.
        bool skipped = false;
        const QStringList segments = relative.split(QLatin1Char('/'));
        for (int i = 0; i < segments.size() - 1; ++i) {
            if (ignored.contains(segments.at(i))) {
                skipped = true;
                break;
            }
        }

        if (skipped) {
            continue;
        }

        const QString matched = matchBaseName ? QFileInfo(relative).fileName() : relative;
        if (patternRegex.match(matched).hasMatch()) {
            if (matches.size() >= ToolUtils::MaxFindResults) {
                truncated = true;
                break;
            }

            matches.append(relative);
        }
    }

    matches.sort(Qt::CaseInsensitive);

    ToolResult result;
    if (matches.isEmpty()) {
        result.output = QStringLiteral("No files matched the pattern '%1' in %2").arg(pattern, rootPath);
        return result;
    }

    result.output = matches.join(QLatin1Char('\n'));
    if (truncated) {
        result.output += ToolUtils::truncationMarker();
    }

    return result;
}

QString FindFilesTool::parametersDescription() const {
    return QStringLiteral(
                "{\"type\":\"object\",\"required\":[\"pattern\"],\"properties\":{"
                "\"pattern\":{\"type\":\"string\",\"description\":\"The glob pattern of the file paths\"},"
                "\"path\":{\"type\":\"string\",\"description\":\"The directory to search in, the working directory by default\"}}}");
}

}
