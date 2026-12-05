//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/tools/grepsearchtool.h"

#include "private/toolutils.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringList>

namespace MrSpawner {

ToolResult GrepSearchTool::execute(const ToolRequest &request) {
    const QJsonObject parameters = request.parameters;
    if (!parameters.contains(QStringLiteral("pattern"))) {
        return missingParameter(QStringLiteral("pattern"));
    }

    const QString pattern = parameters.value(QStringLiteral("pattern")).toString();
    if (pattern.isEmpty()) {
        return errorResult(QStringLiteral("The pattern parameter must not be empty"));
    }

    const QString path = paramString(QStringLiteral("path"),
                                      parameters.value(QStringLiteral("path")));
    const QString include = paramString(QStringLiteral("include"),
                                         parameters.value(QStringLiteral("include")));
    const bool isRegex = paramBool(parameters.value(QStringLiteral("is_regex")), false);
    const int contextLines = qMax(0, paramInt(parameters.value(QStringLiteral("context")), 0));

    QRegularExpression regex;
    if (isRegex) {
        regex = QRegularExpression(pattern);
        if (!regex.isValid()) {
            return errorResult(QStringLiteral("Invalid regular expression: %1").arg(regex.errorString()));
        }
    } else {
        regex = QRegularExpression(QRegularExpression::escape(pattern));
    }

    const QRegularExpression includeRegex =
            include.isEmpty() ? QRegularExpression() : ToolUtils::globToRegex(include);

    QDir dir(resolvePath(path));
    if (!dir.exists()) {
        return errorResult(QStringLiteral("Directory not found: %1").arg(dir.absolutePath()));
    }

    const QString rootPath = dir.absolutePath();
    const QStringList ignored = ToolUtils::ignoredDirectories();

    QStringList output;
    int matchCount = 0;
    bool truncated = false;

    QDirIterator iterator(rootPath,
                          QDir::Files | QDir::NoSymLinks | QDir::NoDotAndDotDot,
                          QDirIterator::Subdirectories);

    while (iterator.hasNext()) {
        const QString filePath = iterator.next();
        QString relative = filePath.mid(rootPath.size() + 1);
        relative.replace(QLatin1Char('\\'), QLatin1Char('/'));

        // Skip the entries under the noise directories and the files
        // that do not match the include filter.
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

        if (!includeRegex.pattern().isEmpty()
                && !includeRegex.match(QFileInfo(relative).fileName()).hasMatch()) {
            continue;
        }

        const QFileInfo fileInfo(filePath);
        if (fileInfo.size() > ToolUtils::MaxSearchFileSize) {
            continue;
        }

        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            continue;
        }

        const QByteArray content = file.read(ToolUtils::MaxSearchFileSize);
        file.close();

        if (content.contains('\0')) {
            // Binary file: not searchable as text.
            continue;
        }

        const QStringList lines = QString::fromUtf8(content).split(QLatin1Char('\n'));
        for (int line = 0; line < lines.size(); ++line) {
            if (!regex.match(lines.at(line)).hasMatch()) {
                continue;
            }

            if (matchCount >= ToolUtils::MaxGrepMatches) {
                truncated = true;
                break;
            }

            ++matchCount;
            const int first = qMax(0, line - contextLines);
            const int last = qMin(lines.size() - 1, line + contextLines);
            for (int contextLine = first; contextLine <= last; ++contextLine) {
                const QString prefix = (contextLine == line)
                        ? QStringLiteral("%1:%2: ").arg(relative).arg(contextLine + 1)
                        : QStringLiteral("%1-%2: ").arg(relative).arg(contextLine + 1);
                output += prefix + lines.at(contextLine);
            }
        }

        if (truncated) {
            break;
        }
    }

    ToolResult result;
    if (output.isEmpty()) {
        result.output = QStringLiteral("No matches for '%1' in %2").arg(pattern, rootPath);
        return result;
    }

    result.output = output.join(QLatin1Char('\n'));
    if (truncated) {
        result.output += ToolUtils::truncationMarker();
    }

    return result;
}

QString GrepSearchTool::parametersDescription() const {
    return QStringLiteral(
                "{\"type\":\"object\",\"required\":[\"pattern\"],\"properties\":{"
                "\"pattern\":{\"type\":\"string\",\"description\":\"The text or regular expression to search for\"},"
                "\"path\":{\"type\":\"string\",\"description\":\"The directory to search in, the working directory by default\"},"
                "\"include\":{\"type\":\"string\",\"description\":\"An optional glob filter of the file names, e.g. \\\"*.cpp\\\"\"},"
                "\"is_regex\":{\"type\":\"boolean\",\"description\":\"Treat the pattern as a regular expression (default false)\"},"
                "\"context\":{\"type\":\"integer\",\"description\":\"The number of context lines around every match (default 0)\"}}}");
}

}
