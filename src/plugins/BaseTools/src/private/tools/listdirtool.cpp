//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/tools/listdirtool.h"

#include "private/toolutils.h"

#include <QDir>
#include <QFileInfo>

namespace MrSpawner {

ToolResult ListDirTool::execute(const ToolRequest &request) {
    const QJsonObject parameters = request.parameters;
    const QString path = paramString(QStringLiteral("path"),
                                      parameters.value(QStringLiteral("path")));
    const bool showHidden = paramBool(parameters.value(QStringLiteral("show_hidden")), false);

    QDir dir(resolvePath(path));
    if (!dir.exists()) {
        return errorResult(QStringLiteral("Directory not found: %1").arg(dir.absolutePath()));
    }

    const QFileInfoList entries = dir.entryInfoList(
                QDir::Files | QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot |
                (showHidden ? QDir::Hidden : QDir::NoFilter),
                QDir::Name | QDir::DirsFirst);

    QStringList output;
    int listed = 0;
    int skipped = 0;
    for (const QFileInfo &entry : entries) {
        if (entry.isDir()) {
            if (ToolUtils::isIgnoredDirectory(entry.fileName())) {
                ++skipped;
                continue;
            }

            output += QStringLiteral("d         %1/").arg(entry.fileName());
        } else {
            output += QStringLiteral("f  %1 %2").arg(entry.size(), 10)
                            .arg(entry.fileName());
        }

        if (++listed >= ToolUtils::MaxListEntries) {
            break;
        }
    }

    QString result = QStringLiteral("Directory: %1\n").arg(dir.absolutePath());
    result += output.join(QLatin1Char('\n'));

    if (listed >= ToolUtils::MaxListEntries) {
        result += ToolUtils::truncationMarker();
    }

    if (skipped > 0) {
        result += QStringLiteral("\n[%1 ignored noise director(ies)]").arg(skipped);
    }

    ToolResult toolResult;
    toolResult.output = result;
    return toolResult;
}

QString ListDirTool::parametersDescription() const {
    return QStringLiteral(
                "{\"type\":\"object\",\"properties\":{"
                "\"path\":{\"type\":\"string\",\"description\":\"The directory to list, the working directory by default\"},"
                "\"show_hidden\":{\"type\":\"boolean\",\"description\":\"Show the hidden entries (default false)\"}}}");
}

}
