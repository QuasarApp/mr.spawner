//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "private/tools/todowritetool.h"

#include <QJsonArray>

namespace MrSpawner {

ToolResult TodoWriteTool::execute(const ToolRequest &request) {
    const QJsonObject parameters = request.parameters;
    if (!parameters.contains(QStringLiteral("todos"))) {
        return missingParameter(QStringLiteral("todos"));
    }

    const QJsonValue todosValue = parameters.value(QStringLiteral("todos"));
    if (!todosValue.isArray()) {
        return invalidParameter(QStringLiteral("todos"), QStringLiteral("array of todo items"));
    }

    QList<QPair<QString, QString>> todos;
    const QJsonArray items = todosValue.toArray();
    for (const QJsonValue &item : items) {
        if (!item.isObject()) {
            return invalidParameter(QStringLiteral("todos"),
                                    QStringLiteral("array of objects with content and status"));
        }

        const QJsonObject todo = item.toObject();
        if (!todo.contains(QStringLiteral("content")) || !todo.contains(QStringLiteral("status"))) {
            return errorResult(QStringLiteral("Every todo item must have a content and a status"));
        }

        const QString content = todo.value(QStringLiteral("content")).toString();
        const QString status = todo.value(QStringLiteral("status")).toString();
        if (status != QStringLiteral("pending") && status != QStringLiteral("in_progress")
                && status != QStringLiteral("completed")) {
            return errorResult(QStringLiteral("Invalid todo status: %1 "
                                              "(expected pending, in_progress or completed)")
                                       .arg(status));
        }

        todos.append(qMakePair(content, status));
    }

    m_todos = todos;

    QString output;
    for (const auto &todo : m_todos) {
        QString marker;
        if (todo.second == QStringLiteral("completed")) {
            marker = QStringLiteral("[x]");
        } else if (todo.second == QStringLiteral("in_progress")) {
            marker = QStringLiteral("[>]");
        } else {
            marker = QStringLiteral("[ ]");
        }

        output += marker + QLatin1Char(' ') + todo.first + QLatin1Char('\n');
    }

    ToolResult result;
    result.output = output.isEmpty() ? QStringLiteral("The todo list is empty") : output.trimmed();
    return result;
}

QString TodoWriteTool::parametersDescription() const {
    return QStringLiteral(
                "{\"type\":\"object\",\"required\":[\"todos\"],\"properties\":{"
                "\"todos\":{\"type\":\"array\",\"description\":\"The full checklist of the subtasks\",\"items\":{"
                "\"type\":\"object\",\"required\":[\"content\",\"status\"],\"properties\":{"
                "\"content\":{\"type\":\"string\",\"description\":\"The subtask description\"},"
                "\"status\":{\"type\":\"string\",\"enum\":[\"pending\",\"in_progress\",\"completed\"],\"description\":\"The state of the subtask\"}}}}}}");
}

}
