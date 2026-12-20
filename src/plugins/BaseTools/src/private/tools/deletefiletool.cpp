//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/tools/deletefiletool.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace MrSpawner {

ToolResult DeleteFileTool::execute(const ToolRequest &request) {
    const QJsonObject parameters = request.parameters;
    if (!parameters.contains(QStringLiteral("path"))) {
        return missingParameter(QStringLiteral("path"));
    }

    const QString path = parameters.value(QStringLiteral("path")).toString();
    const bool recursive = paramBool(parameters.value(QStringLiteral("recursive")), false);

    // The working directory boundary of the agent (issue #60): the file or
    // the directory is deleted only inside the working directory, the
    // mutation outside it is rejected with a permission error before the
    // target is inspected or removed.
    const QString boundaryError = checkMutationPath(path);
    if (!boundaryError.isEmpty()) {
        return errorResult(boundaryError);
    }

    const QFileInfo fileInfo(resolvePath(path));

    if (!fileInfo.exists()) {
        return errorResult(QStringLiteral("File not found: %1").arg(fileInfo.filePath()));
    }

    if (fileInfo.isDir()) {
        // The QDir of the directory itself (QFileInfo::dir() would
        // return the parent directory of the path).
        QDir dir(fileInfo.filePath());
        if (!recursive
                && !dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::NoSymLinks).isEmpty()) {
            return errorResult(QStringLiteral("The directory is not empty: %1 (set recursive=true to delete it)")
                                       .arg(fileInfo.filePath()));
        }

        if (!dir.removeRecursively()) {
            return errorResult(QStringLiteral("The directory can not be deleted: %1").arg(fileInfo.filePath()));
        }

        ToolResult result;
        result.output = QStringLiteral("Deleted the directory %1").arg(fileInfo.filePath());
        return result;
    }

    if (!QFile::remove(fileInfo.filePath())) {
        return errorResult(QStringLiteral("The file can not be deleted: %1").arg(fileInfo.filePath()));
    }

    ToolResult result;
    result.output = QStringLiteral("Deleted %1").arg(fileInfo.filePath());
    return result;
}

QString DeleteFileTool::parametersDescription() const {
    return QStringLiteral(
                "{\"type\":\"object\",\"required\":[\"path\"],\"properties\":{"
                "\"path\":{\"type\":\"string\",\"description\":\"The path of the file or directory to delete\"},"
                "\"recursive\":{\"type\":\"boolean\",\"description\":\"Delete a directory with its content\"}}}");
}

}
