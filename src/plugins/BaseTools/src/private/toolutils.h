//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef BASETOOLS_TOOLUTILS_H
#define BASETOOLS_TOOLUTILS_H

#include <QDir>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

namespace MrSpawner {

/**
 * @brief The ToolUtils namespace
 *
 * The shared helpers of the base tools: the noise directory list of the
 * directory operations, the glob pattern conversion of the search tools,
 * the output truncation of the context management and the structured
 * error results of the deterministic error handling.
 */
namespace ToolUtils {

// The output limits of the context management: the tool outputs are
// truncated to these limits so a huge file, directory tree or command
// log can not overflow the context window of the AI model.
constexpr int MaxReadChars = 200000;     //!< the maximum size of a read_file output
constexpr int MaxListEntries = 500;      //!< the maximum number of the list_dir entries
constexpr int MaxFindResults = 1000;     //!< the maximum number of the find_files results
constexpr int MaxGrepMatches = 200;      //!< the maximum number of the grep_search matches
constexpr int MaxCommandOutput = 50000;  //!< the maximum size of a stdout/stderr stream of run_command
constexpr qint64 MaxSearchFileSize = 2 * 1024 * 1024; //!< the maximum size of a file that grep_search reads

/**
 * @brief the marker that is appended to a truncated output
 */
inline const QString &truncationMarker() {
    static const QString marker = QStringLiteral("\n[... output truncated ...]");
    return marker;
}

/**
 * @brief ignoredDirectories the noise directories that the directory
 * operations (list_dir, find_files, grep_search) skip by default
 * (build artifacts and dependency caches, e.g. .git or node_modules)
 * @return the list of the ignored directory names
 */
inline QStringList ignoredDirectories() {
    return {QStringLiteral(".git"), QStringLiteral(".svn"), QStringLiteral(".hg"),
            QStringLiteral("node_modules"), QStringLiteral("dist"), QStringLiteral("build"),
            QStringLiteral("out"), QStringLiteral(".cache"), QStringLiteral(".next"),
            QStringLiteral("__pycache__"), QStringLiteral(".venv")};
}

/**
 * @brief isIgnoredDirectory true when the directory name is a noise directory
 * @param dirName the name (not the path) of the directory
 * @return true when the directory must be skipped by default
 */
inline bool isIgnoredDirectory(const QString &dirName) {
    return ignoredDirectories().contains(dirName);
}

/**
 * @brief truncateText truncates the text to the maximum number of characters
 *
 * The truncated text gets the truncation marker appended, so the AI model
 * sees that the output was cut (the context management requirement of the
 * tool protocol).
 * @param text the text to truncate
 * @param maxChars the maximum number of characters, 0 for no limit
 * @return the truncated text with the marker when it was cut
 */
inline QString truncateText(const QString &text, int maxChars) {
    if (maxChars <= 0 || text.size() <= maxChars) {
        return text;
    }

    return text.left(maxChars) + truncationMarker();
}

/**
 * @brief globToRegex converts a glob path pattern to a regular expression
 *
 * The glob syntax of the find_files tool: "**" matches any number of
 * path segments, "*" matches any characters inside one segment, "?"
 * matches one character. The converted expression matches the whole
 * relative path of a file.
 * @param glob the glob pattern with the "**" and "*" wildcards,
 * for example a pattern that matches all TypeScript files or all test
 * files under the src directory
 * @return the regular expression of the pattern
 */
inline QRegularExpression globToRegex(const QString &glob) {
    QString regex;
    int index = 0;
    while (index < glob.size()) {
        const QChar ch = glob.at(index);
        if (ch == QLatin1Char('*')) {
            if (glob.mid(index, 2) == QLatin1String("**")) {
                // "**/" matches zero or more path segments, a trailing
                // "**" matches the rest of the path.
                if (glob.mid(index + 2, 1) == QLatin1Char('/')) {
                    regex += QStringLiteral("(?:.*/)?");
                    index += 3;
                    continue;
                }

                regex += QStringLiteral(".*");
                index += 2;
                continue;
            }

            regex += QStringLiteral("[^/]*");
        } else if (ch == QLatin1Char('?')) {
            regex += QStringLiteral("[^/]");
        } else {
            // Escape the regular expression special characters.
            static const QString special = QStringLiteral("\\^$.|*+(){}[]");
            if (special.contains(ch)) {
                regex += QLatin1Char('\\');
            }

            regex += ch;
        }

        ++index;
    }

    return QRegularExpression(regex, QRegularExpression::DotMatchesEverythingOption);
}

/**
 * @brief matchesGlob true when the path matches the glob pattern
 * @param path the relative path of the file (with '/' separators)
 * @param glob the glob pattern
 * @return true when the pattern matches the path
 */
inline bool matchesGlob(const QString &path, const QString &glob) {
    return globToRegex(glob).match(path).hasMatch();
}

}

}

#endif // BASETOOLS_TOOLUTILS_H