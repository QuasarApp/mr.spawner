//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/tools/readfiletool.h"

#include "private/toolutils.h"

#include <QFile>
#include <QFileInfo>
#include <QStringList>

namespace MrSpawner {

ToolResult ReadFileTool::execute(const ToolRequest &request) {
    const QJsonObject parameters = request.parameters;
    if (!parameters.contains(QStringLiteral("path"))) {
        return missingParameter(QStringLiteral("path"));
    }

    const QString path = parameters.value(QStringLiteral("path")).toString();
    const QFileInfo fileInfo(resolvePath(path));
    if (!fileInfo.exists()) {
        return errorResult(QStringLiteral("File not found: %1").arg(fileInfo.filePath()));
    }

    if (!fileInfo.isFile()) {
        return errorResult(QStringLiteral("The path is not a file: %1").arg(fileInfo.filePath()));
    }

    QFile file(fileInfo.filePath());
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return errorResult(QStringLiteral("The file can not be read: %1 (%2)")
                                   .arg(fileInfo.filePath(), file.errorString()));
    }

    const QByteArray content = file.read(ToolUtils::MaxReadChars * 2);
    file.close();

    const QString text = QString::fromUtf8(content);
    QStringList lines = text.split(QLatin1Char('\n'));
    if (!lines.isEmpty() && lines.last().isEmpty() && text.endsWith(QLatin1Char('\n'))) {
        lines.removeLast();
    }

    const int startLine = paramInt(parameters.value(QStringLiteral("start_line")), 1);
    const int endLine = paramInt(parameters.value(QStringLiteral("end_line")), lines.size());
    const bool numbered = paramBool(parameters.value(QStringLiteral("numbered")), false);

    if (startLine < 1 || endLine < startLine) {
        return errorResult(QStringLiteral("Invalid line range: start_line=%1, end_line=%2")
                                   .arg(startLine).arg(endLine));
    }

    const int first = qMin(startLine, lines.size());
    const int last = qMin(endLine, lines.size());

    QString output;
    for (int line = first; line <= last; ++line) {
        if (numbered) {
            output += QStringLiteral("%1: %2\n").arg(line).arg(lines.at(line - 1));
        } else {
            output += lines.at(line - 1) + QLatin1Char('\n');
        }
    }

    if (last < lines.size()) {
        output += QStringLiteral("\n[... %1 more lines, the file has %2 lines ...]")
                          .arg(lines.size() - last).arg(lines.size());
    }

    ToolResult result;
    result.output = ToolUtils::truncateText(output, ToolUtils::MaxReadChars);
    return result;
}

QString ReadFileTool::parametersDescription() const {
    return QStringLiteral(
                "{\"type\":\"object\",\"required\":[\"path\"],\"properties\":{"
                "\"path\":{\"type\":\"string\",\"description\":\"The path of the file to read\"},"
                "\"start_line\":{\"type\":\"integer\",\"description\":\"The first line to read (one based)\"},"
                "\"end_line\":{\"type\":\"integer\",\"description\":\"The last line to read (one based, inclusive)\"},"
                "\"numbered\":{\"type\":\"boolean\",\"description\":\"Prefix every line with its number\"}}}");
}

}
