//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_TOOLRESULT_H
#define INTERFACES_TOOLRESULT_H

#include "Interfaces/ToolRequest.h"

// The QMetaType include is required by the Q_DECLARE_METATYPE() registration
// at the end of this header: the metatype macros expand into the Qt
// metaobject machinery, so a translation unit that includes this header
// before any other Qt header (the include order of the project headers is
// not fixed) would otherwise fail to compile with "expected constructor,
// destructor, or type conversion before 'namespace'" inside the Qt headers.
#include <QMetaType>
#include <QString>

namespace MrSpawner {

/**
 * @brief The ToolStatus enum
 *
 * The outcome status of a tool execution.
 */
enum class ToolStatus {
    Success = 0, //!< The tool ran and produced a result
    Error,       //!< The tool was executed but failed
    Rejected,    //!< The tool call was rejected before execution
    Aborted      //!< The in-flight tool execution was aborted
};

/**
 * @brief The ToolResult struct
 *
 * The result of a tool execution. The output is the text that is handed
 * back to the AI model as the tool result, the error carries a failure
 * message when the status is not Success.
 */
struct ToolResult {
    ToolStatus status{ToolStatus::Success}; //!< The outcome of the execution
    QString output;                         //!< The tool output handed back to the AI model
    QString error;                          //!< The failure message when the status is not Success

    /**
     * @brief isSuccessful true if the tool run ended with the Success status
     * @return true when the status is ToolStatus::Success
     */
    bool isSuccessful() const {
        return status == ToolStatus::Success;
    }
};

}

// The metatype registration is placed in the global scope and uses the
// fully qualified type name, because Q_DECLARE_METATYPE expands inside the
// Qt namespace where the unqualified name would not resolve.
Q_DECLARE_METATYPE(MrSpawner::ToolResult)

#endif // INTERFACES_TOOLRESULT_H