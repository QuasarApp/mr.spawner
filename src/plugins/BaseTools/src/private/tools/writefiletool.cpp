//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/tools/writefiletool.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace MrSpawner {

ToolResult WriteFileTool::execute(const ToolRequest &request) {
    const QJsonObject parameters = request.parameters;
    if (!parameters.contains(QStringLiteral("path"))) {
        return missingParameter(QStringLiteral("path"));
    }

    if (!parameters.contains(QStringLiteral("content"))) {
        return missingParameter(QStringLiteral("content"));
    }

    const QString path = parameters.value(QStringLiteral("path")).toString();
    const QString content = parameters.value(QStringLiteral("content")).toString();

    // The working directory boundary of the agent (issue #60): the file is
    // created or modified only inside the working directory, the mutation
    // outside it is rejected with a permission error before any directory
    // of the target is created.
    const QString boundaryError = checkMutationPath(path);
    if (!boundaryError.isEmpty()) {
        return errorResult(boundaryError);
    }

    const QFileInfo fileInfo(resolvePath(path));

    // Create the parent directories of the file when they are missing.
    const QDir parentDir = fileInfo.absoluteDir();
    if (!parentDir.exists() && !parentDir.mkpath(QStringLiteral("."))) {
        return errorResult(QStringLiteral("The parent directories can not be created: %1")
                                   .arg(parentDir.path()));
    }

    const bool existed = fileInfo.exists();
    QFile file(fileInfo.filePath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return errorResult(QStringLiteral("The file can not be written: %1 (%2)")
                                   .arg(fileInfo.filePath(), file.errorString()));
    }

    const qint64 written = file.write(content.toUtf8());
    file.close();

    if (written < 0) {
        return errorResult(QStringLiteral("The file write failed: %1").arg(fileInfo.filePath()));
    }

    ToolResult result;
    result.output = QStringLiteral("%1 %2 (%3 bytes written)")
                            .arg(existed ? QStringLiteral("Overwrote") : QStringLiteral("Created"),
                                 fileInfo.filePath())
                            .arg(written);
    return result;
}

QString WriteFileTool::parametersDescription() const {
    return QStringLiteral(
                "{\"type\":\"object\",\"required\":[\"path\",\"content\"],\"properties\":{"
                "\"path\":{\"type\":\"string\",\"description\":\"The path of the file to write\"},"
                "\"content\":{\"type\":\"string\",\"description\":\"The full content of the file\"}}}");
}

}
