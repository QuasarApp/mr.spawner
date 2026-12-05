//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLS_TODOWRITETOOL_H
#define BASETOOLS_TODOWRITETOOL_H

#include "private/basetool.h"

#include <QList>
#include <QString>

namespace MrSpawner {

/**
 * @brief The TodoWriteTool class
 *
 * The todo_write tool: maintains a structured checklist of the subtasks
 * of the current agent workflow (pending, in_progress and completed
 * items) so the agent stays focused during the multi-step work. The
 * checklist is kept in the memory of the tool and is rendered as a
 * compact status list after every update.
 *
 * Parameters: todos (array, required) - the list of the subtask items,
 * every item is an object with a "content" string and a "status" string
 * ("pending", "in_progress" or "completed").
 */
class TodoWriteTool : public BaseTool {
    Q_OBJECT
public:
    explicit TodoWriteTool(QObject *parent = nullptr) : BaseTool(parent) {
    }

    QString name() const override {
        return QStringLiteral("todo_write");
    }

    QString description() const override {
        return QStringLiteral("Maintains a checklist of the subtasks of the current workflow. "
                              "Every item has a content and a status (pending, in_progress, completed).");
    }

    QString parametersDescription() const override;

    ToolCategory category() const override {
        return ToolCategory::Agent;
    }

    ToolResult execute(const ToolRequest &request) override;

private:
    QList<QPair<QString, QString>> m_todos; //!< the (content, status) pairs of the checklist
};

}

#endif // BASETOOLS_TODOWRITETOOL_H
