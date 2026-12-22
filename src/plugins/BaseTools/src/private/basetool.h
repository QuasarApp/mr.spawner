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

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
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

    /**
     * @brief workDirs the working directories whitelist of the tool
     *        (issue #60, the whitelist review of PR #66)
     * @return the whitelist directories of the boundary (the QList<QString>
     *         storage of the review), empty when the tool runs without a
     *         boundary
     *
     * The whitelist is the set of directories the tool modifies: with a
     * whitelist set, every directory of it (and every subdirectory of it,
     * recursively) accepts the mutations (the writes, the edits and the
     * deletes), the mutations outside the whitelist are rejected with a
     * permission error and the access outside the whitelist stays
     * read-only (the reads work everywhere). The first directory of the
     * list is the working directory the tool resolves its relative paths
     * against. Every entry is saved in the absolute Qt form of the
     * configured value (QFileInfo::absoluteFilePath() + QDir::cleanPath():
     * the path made absolute, the separators normalized, the "." and ".."
     * components resolved lexically - the Qt path functions only, no own
     * path implementation).
     */
    QList<QString> workDirs() const {
        return m_workDirs;
    }

    /**
     * @brief setWorkDirs sets the working directories whitelist of the tool
     * @param directories the directories of the whitelist (the "workDirectories"
     *                    setting of the host configuration, issue #60)
     *
     * The first directory of the list becomes the working directory the tool
     * resolves its relative paths against, so the relative paths of the tool
     * stay inside the whitelist. An empty list (or a list without a usable
     * directory) clears the boundary: the tool runs without a restriction.
     */
    void setWorkDirs(const QList<QString> &directories) {
        QList<QString> entries;
        for (const QString &directory : directories) {
            const QString trimmed = directory.trimmed();
            if (trimmed.isEmpty()) {
                continue;
            }

            // The Qt path resolution of the review of PR #66 (no own path
            // implementation): QFileInfo::absoluteFilePath() makes the entry
            // absolute (the relative entries resolve against the current
            // directory of the process) and QDir::cleanPath() normalizes it
            // to the Qt internal form (the separators normalized, the "."
            // and ".." components resolved lexically) - the same form the
            // target paths are checked in (checkMutationPath()).
            entries.append(QDir::cleanPath(QFileInfo(trimmed).absoluteFilePath()));
        }

        if (entries.isEmpty()) {
            // No usable directory: the boundary is cleared (the tool runs
            // without a restriction).
            m_workDirs.clear();
            return;
        }

        // The first directory of the whitelist becomes the working
        // directory of the tool: the relative paths of the tool resolve
        // inside it.
        m_workingDirectory = QDir(entries.first());
        m_workDirs = entries;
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

    /**
     * @brief checkMutationPath validates a mutation target against the
     *        working directories whitelist (issue #60)
     * @param path the target path of the mutation (the raw parameter
     *             value, absolute or relative to the working directory of
     *             the tool)
     * @return an empty QString when the mutation is allowed, otherwise the
     *         permission error message of the rejection
     *
     * With a working directories whitelist set (see setWorkDirs()), the
     * mutation is allowed only inside the whitelist. The target path is
     * resolved with the Qt path functions only (the review of PR #66 - no
     * own path implementation): resolvePath() makes it absolute
     * (QFileInfo::absoluteFilePath() / QDir::absoluteFilePath()) and
     * QDir::cleanPath() puts it in the Qt internal form (the "." and ".."
     * components are resolved lexically, the separators normalized - the
     * same form the whitelist entries are saved in). The whitelist is
     * saved in a QList<QString> and EVERY entry of it is tested against
     * the target path with the indexOf method: the target lives inside a
     * working directory when its path starts with the directory (the
     * index of the separator-qualified prefix - the directory + "/" - is
     * 0; a prefix found somewhere in the middle of the string is NOT a
     * match, e.g. a target under a directory that repeats the whitelist
     * path), every subdirectory of a working directory is allowed
     * recursively and the prefix bypasses (a sibling directory that
     * shares the prefix of a working directory) are rejected. The
     * symlinks are not resolved by the check (the file system resolves
     * them when the file is opened - the accepted lexical boundary of the
     * review). Every rejection is logged with qWarning() (the audit log of
     * the rejected mutations of the run). Without a whitelist (an empty
     * list) every mutation is allowed.
     */
    QString checkMutationPath(const QString &path) const {
        if (m_workDirs.isEmpty()) {
            return QString();
        }

        // The Qt path resolution of the review of PR #66: the target is
        // made absolute (resolvePath()) and cleaned to the Qt internal form
        // (QDir::cleanPath() - the "." and ".." components resolved
        // lexically, the separators normalized).
        const QString target = QDir::cleanPath(resolvePath(path));

        // The whitelist check of the review: the working directories are
        // saved in a QList<QString>, every entry is tested against the
        // target path with the indexOf method - the prefix must sit at
        // index 0 (the target path starts with the directory): a prefix
        // found somewhere in the middle of the string is not a match (a
        // target under a directory that repeats the whitelist path stays
        // outside the whitelist). The prefix is separator-qualified with
        // the "/" of the Qt internal form (the native separator of
        // Windows would reject every mutation inside the working
        // directories there).
        for (const QString &workDir : m_workDirs) {
            const QString prefix = workDir.endsWith(QLatin1Char('/'))
                    ? workDir
                    : workDir + QLatin1Char('/');
            if (target.indexOf(prefix) == 0 || target == workDir) {
                return QString();
            }
        }

        const QString message = QStringLiteral(
                    "The %1 operation was blocked: the target path '%2' is outside the working "
                    "directories whitelist '%3'. The agent modifies only the files inside the "
                    "working directories (all their subdirectories), the access outside them is "
                    "read-only.")
                .arg(name(), target, m_workDirs.join(QStringLiteral(", ")));
        qWarning().noquote() << message;
        return message;
    }

    QDir m_workingDirectory{QDir::currentPath()};
    QList<QString> m_workDirs; //!< the working directories whitelist, empty: no boundary (issue #60)
};

}

#endif // BASETOOLS_BASETOOL_H