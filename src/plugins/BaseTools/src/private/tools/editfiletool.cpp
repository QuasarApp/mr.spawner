//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/tools/editfiletool.h"

#include <QFile>
#include <QFileInfo>

namespace MrSpawner {

namespace {

/**
 * @brief countOccurrences counts the non-overlapping occurrences of the block
 * @param text the searched text
 * @param block the block to search for
 * @return the number of the occurrences
 */
int countOccurrences(const QString &text, const QString &block) {
    if (block.isEmpty()) {
        return 0;
    }

    int count = 0;
    int index = text.indexOf(block);
    while (index >= 0) {
        ++count;
        index = text.indexOf(block, index + block.size());
    }

    return count;
}

}

ToolResult EditFileTool::execute(const ToolRequest &request) {
    const QJsonObject parameters = request.parameters;
    for (const QString &key : {QStringLiteral("path"), QStringLiteral("old_string"),
                               QStringLiteral("new_string")}) {
        if (!parameters.contains(key)) {
            return missingParameter(key);
        }
    }

    const QString path = parameters.value(QStringLiteral("path")).toString();
    const QString oldString = parameters.value(QStringLiteral("old_string")).toString();
    const QString newString = parameters.value(QStringLiteral("new_string")).toString();
    const bool replaceAll = paramBool(parameters.value(QStringLiteral("replace_all")), false);

    if (oldString.isEmpty()) {
        return errorResult(QStringLiteral("The old_string parameter must not be empty"));
    }

    // The working directory boundary of the agent (issue #60): the file is
    // modified only inside the working directory, the mutation outside it
    // is rejected with a permission error before the file is read or
    // written.
    const QString boundaryError = checkMutationPath(path);
    if (!boundaryError.isEmpty()) {
        return errorResult(boundaryError);
    }

    const QFileInfo fileInfo(resolvePath(path));
    if (!fileInfo.exists() || !fileInfo.isFile()) {
        return errorResult(QStringLiteral("File not found: %1").arg(fileInfo.filePath()));
    }

    QFile file(fileInfo.filePath());
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return errorResult(QStringLiteral("The file can not be read: %1 (%2)")
                                   .arg(fileInfo.filePath(), file.errorString()));
    }

    const QString content = QString::fromUtf8(file.readAll());
    file.close();

    const int occurrences = countOccurrences(content, oldString);
    if (occurrences == 0) {
        return errorResult(QStringLiteral("The old_string block was not found in %1").arg(fileInfo.filePath()));
    }

    if (occurrences > 1 && !replaceAll) {
        return errorResult(QStringLiteral("The old_string block is not unique in %1 (%2 matches). "
                                          "Provide a larger unique block or set replace_all.")
                                   .arg(fileInfo.filePath()).arg(occurrences));
    }

    QString edited = content;
    edited.replace(oldString, newString);

    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return errorResult(QStringLiteral("The file can not be written: %1 (%2)")
                                   .arg(fileInfo.filePath(), file.errorString()));
    }

    file.write(edited.toUtf8());
    file.close();

    ToolResult result;
    result.output = QStringLiteral("Edited %1 (%2 replacement(s) applied)")
                            .arg(fileInfo.filePath())
                            .arg(replaceAll ? occurrences : 1);
    return result;
}

QString EditFileTool::parametersDescription() const {
    return QStringLiteral(
                "{\"type\":\"object\",\"required\":[\"path\",\"old_string\",\"new_string\"],\"properties\":{"
                "\"path\":{\"type\":\"string\",\"description\":\"The path of the file to edit\"},"
                "\"old_string\":{\"type\":\"string\",\"description\":\"The exact block to replace\"},"
                "\"new_string\":{\"type\":\"string\",\"description\":\"The replacement block\"},"
                "\"replace_all\":{\"type\":\"boolean\",\"description\":\"Replace every occurrence instead of requiring a unique match\"}}}");
}

}
