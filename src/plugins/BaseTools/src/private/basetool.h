//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLS_BASETOOL_H
#define BASETOOLS_BASETOOL_H

#include "Interfaces/ITool.h"
#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace MrSpawner {

/**
 * @brief The BaseTool class
 *
 * The base class of the base tools of the agent: it keeps the working
 * directory that the tool resolves its relative paths against and
 * provides the parameter access and the structured error helpers of the
 * deterministic error handling (missing parameter, unknown parameter
 * type, file errors).
 */
class BaseTool : public ITool {
    Q_OBJECT
public:
    explicit BaseTool(QObject *parent = nullptr) : ITool(parent) {
    }

    /**
     * @brief workingDirectory the directory the relative paths are resolved against
     * @return the working directory, QDir::currentPath() by default
     */
    QDir workingDirectory() const {
        return m_workingDirectory;
    }

    /**
     * @brief setWorkingDirectory sets the working directory of the tool
     * @param dir the new working directory
     */
    void setWorkingDirectory(const QDir &dir) {
        m_workingDirectory = dir;
    }

protected:
    /**
     * @brief paramString the string value of the parameter
     * @param key the parameter name
     * @param value the received value
     * @return the string value, empty when the value is not a string
     */
    static QString paramString(const QString &key, const QJsonValue &value) {
        if (!value.isString()) {
            return QString();
        }

        return value.toString();
    }

    /**
     * @brief paramInt the integer value of the parameter
     * @param value the received value
     * @param defaultValue the value that is returned for a missing parameter
     * @return the integer value or the default value
     */
    static int paramInt(const QJsonValue &value, int defaultValue) {
        if (value.isDouble()) {
            return value.toInt(defaultValue);
        }

        return defaultValue;
    }

    /**
     * @brief paramBool the boolean value of the parameter
     * @param value the received value
     * @param defaultValue the value that is returned for a missing parameter
     * @return the boolean value or the default value
     */
    static bool paramBool(const QJsonValue &value, bool defaultValue) {
        if (value.isBool()) {
            return value.toBool(defaultValue);
        }

        return defaultValue;
    }

    /**
     * @brief resolvePath resolves the parameter path against the working directory
     * @param path the path from the tool parameters
     * @return the absolute path of the parameter path
     */
    QString resolvePath(const QString &path) const {
        if (path.isEmpty()) {
            return m_workingDirectory.absolutePath();
        }

        const QFileInfo pathInfo(path);
        if (pathInfo.isAbsolute()) {
            return pathInfo.absoluteFilePath();
        }

        return m_workingDirectory.absoluteFilePath(path);
    }

    /**
     * @brief missingParameter the structured error result of a missing parameter
     * @param key the name of the missing parameter
     * @return the Error result of the tool protocol
     */
    static ToolResult missingParameter(const QString &key) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The required parameter '%1' is missing").arg(key);
        return result;
    }

    /**
     * @brief invalidParameter the structured error result of a wrong parameter type
     * @param key the name of the parameter
     * @param expected the expected JSON type description
     * @return the Error result of the tool protocol
     */
    static ToolResult invalidParameter(const QString &key, const QString &expected) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = QStringLiteral("The parameter '%1' must be a %2").arg(key, expected);
        return result;
    }

    /**
     * @brief errorResult the structured error result of a tool failure
     * @param message the failure message that is fed back to the model
     * @return the Error result of the tool protocol
     */
    static ToolResult errorResult(const QString &message) {
        ToolResult result;
        result.status = ToolStatus::Error;
        result.error = message;
        return result;
    }

    QDir m_workingDirectory{QDir::currentPath()};
};

}

#endif // BASETOOLS_BASETOOL_H