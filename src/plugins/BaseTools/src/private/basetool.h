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
#include <QString>
#include <QStringList>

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
     * @return the canonical whitelist directories of the boundary, empty
     *         when the tool runs without a boundary
     *
     * The whitelist is the set of directories the tool modifies: with a
     * whitelist set, every directory of it (and every subdirectory of it,
     * recursively) accepts the mutations (the writes, the edits and the
     * deletes), the mutations outside the whitelist are rejected with a
     * permission error and the access outside the whitelist stays
     * read-only (the reads work everywhere). The first directory of the
     * list is the working directory the tool resolves its relative paths
     * against. Every whitelist directory is the canonical form of the
     * configured value (the symlinks and the ".." components resolved,
     * the path made absolute).
     */
    QStringList workDirs() const {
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
    void setWorkDirs(const QStringList &directories) {
        QStringList canonical;
        for (const QString &directory : directories) {
            const QString trimmed = directory.trimmed();
            if (trimmed.isEmpty()) {
                continue;
            }

            // The whitelist directory is made absolute against the current
            // working directory of the tool; the ".." components are
            // preserved until the canonical resolution below (the file
            // system resolves a ".." behind a symlink component the POSIX
            // way, a lexical cleanup would cancel the symlink instead of
            // following it).
            QString absolute = trimmed;
            if (!QFileInfo(absolute).isAbsolute()) {
                absolute = m_workingDirectory.absolutePath() + QDir::separator() + trimmed;
            }

            // The whitelist directory itself is canonicalized (the symlinks
            // and the ".." components resolved), so a whitelist directory
            // that carries a symlink does not leak the mutations outside of
            // it.
            canonical.append(canonicalPath(absolute));
        }

        if (canonical.isEmpty()) {
            m_workDirs.clear();
            return;
        }

        // The first directory of the whitelist becomes the working
        // directory of the tool: the relative paths of the tool resolve
        // inside it.
        m_workingDirectory = QDir(canonical.first());
        m_workDirs = canonical;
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
     * @brief canonicalPath resolves a path canonically (issue #60)
     * @param path the path to resolve, absolute or relative to the working
     *             directory of the tool
     * @return the canonical path of the parameter
     *
     * The resolution is symlink-aware and it prevents the boundary
     * bypasses of the mutations: an existing path is resolved with
     * QFileInfo::canonicalFilePath() (the file system resolves the
     * symlinks and the ".." components, the POSIX way), a path that does
     * not exist yet (the file a write creates, for example) is resolved
     * through its deepest existing ancestor - the ancestor is canonicalized
     * and the missing tail is appended and lexically cleaned. The ".."
     * components are preserved until the canonical resolution of an
     * existing path, so a ".." behind a symlink follows the symlink
     * instead of cancelling it lexically.
     */
    QString canonicalPath(const QString &path) const {
        QString absolute = path;
        if (!QFileInfo(absolute).isAbsolute()) {
            absolute = m_workingDirectory.absolutePath() + QDir::separator() + path;
        }

        // An existing path is resolved by the file system (the symlinks
        // and the ".." components included).
        const QFileInfo wholeInfo(absolute);
        if (wholeInfo.exists()) {
            const QString canonical = wholeInfo.canonicalFilePath();
            if (!canonical.isEmpty()) {
                return QDir::cleanPath(canonical);
            }
        }

        // The target does not exist: the deepest existing ancestor of it
        // is resolved canonically and the missing tail components are
        // appended. The climb cuts the path component by component
        // (string-wise, BOTH separators are recognized): QDir::cdUp() is
        // existence-checked and it stops at the first missing component of
        // the tail, and QFileInfo::absolutePath() collapses the ".."
        // components lexically - both would lose the tail (the duplicated
        // tail of the missing components) or the physical ".." resolution
        // behind a symlink component. The preserved components are
        // canonicalized with the deepest existing ancestor below, so the
        // result matches the path the file system really resolves (the
        // symlinks of the tail included). The walk stops at the file
        // system root, so a target under a missing root is resolved
        // lexically.
        QString current = absolute;
        QStringList missing;
        while (!QFileInfo(current).exists()) {
            int separator = -1;
            for (int i = current.size() - 1; i >= 0; --i) {
                const QChar character = current.at(i);
                if (character == QLatin1Char('/') || character == QLatin1Char('\\')) {
                    separator = i;
                    break;
                }
            }

            if (separator < 0) {
                // No parent component (the file system root or a drive
                // root that does not exist): the tail is lexical.
                break;
            }

            const QString component = current.mid(separator + 1);
            if (component.isEmpty()) {
                // A trailing separator: the directory itself is the
                // missing component, drop the separator and re-check it.
                current.chop(1);
                continue;
            }

            missing.prepend(component);
            current = current.left(separator);
            if (current.isEmpty()) {
                current = QStringLiteral("/");
            }
        }

        QString base;
        const QFileInfo baseInfo(current);
        if (baseInfo.exists()) {
            const QString canonical = baseInfo.canonicalFilePath();
            base = canonical.isEmpty() ? QDir::cleanPath(current)
                                       : QDir::cleanPath(canonical);
        } else {
            base = QDir::cleanPath(current);
        }

        if (missing.isEmpty()) {
            return base;
        }

        return QDir::cleanPath(base + QDir::separator()
                               + missing.join(QString(QDir::separator())));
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
     * mutation is allowed only inside the whitelist: the canonical path of
     * the target (see canonicalPath()) must be a whitelist directory
     * itself or must live inside it (every subdirectory of a whitelist
     * directory is allowed recursively) - the separator-qualified prefix
     * comparison rejects the prefix bypasses (a sibling directory that
     * shares the prefix of a whitelist directory), the canonical resolution
     * rejects the ".." traversals and the symlink escapes. Every rejection
     * is logged with qWarning() (the audit log of the rejected mutations of
     * the run). Without a whitelist (an empty list) every mutation is
     * allowed.
     */
    QString checkMutationPath(const QString &path) const {
        if (m_workDirs.isEmpty()) {
            return QString();
        }

        const QString canonical = canonicalPath(path);
        // The canonical paths are in the Qt internal form (QDir::cleanPath
        // converts the native separators to "/"), so the separator-qualified
        // prefixes are built with "/" as well - QDir::separator() is "\" on
        // Windows and no canonical path would ever match the whitelist
        // there (every mutation inside the working directories would be
        // rejected).
        for (const QString &workDir : m_workDirs) {
            const QString prefix = workDir.endsWith(QLatin1Char('/'))
                    ? workDir
                    : workDir + QLatin1Char('/');
            if (canonical == workDir || canonical.startsWith(prefix)) {
                return QString();
            }
        }

        const QString message = QStringLiteral(
                    "The %1 operation was blocked: the target path '%2' is outside the working "
                    "directories whitelist '%3'. The agent modifies only the files inside the "
                    "working directories (all their subdirectories), the access outside them is "
                    "read-only.")
                .arg(name(), canonical, m_workDirs.join(QStringLiteral(", ")));
        qWarning().noquote() << message;
        return message;
    }

    QDir m_workingDirectory{QDir::currentPath()};
    QStringList m_workDirs; //!< the working directories whitelist, empty: no boundary (issue #60)
};

}

#endif // BASETOOLS_BASETOOL_H