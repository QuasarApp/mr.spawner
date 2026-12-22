//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "Core/contextstorage.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfoList>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>

namespace MrSpawner {

namespace {

struct ParsedSessionFile {
    QFileInfo fileInfo;                      //!< the session file the session was parsed from
    QSharedPointer<ContextSession> session; //!< the parsed session
    bool canonicalName{false};              //!< true when the file carries the storage key file name of the id
};

QString sessionFilePath(const QString &dataDirectory, const QString &sessionId) {
    // The session files are named with the storage key of the session id
    // (the safe slug + hash form, see ContextStorage::storageKey()): the
    // session ids are arbitrary strings and a space, a special character
    // or a path separator of an id never reaches the file path.
    return QDir(dataDirectory).filePath(ContextStorage::storageKey(sessionId) + QStringLiteral(".json"));
}

QJsonObject sessionToJson(const ContextSession *session) {
    QJsonObject obj;
    obj["id"] = session->id();
    obj["title"] = session->title();
    obj["createdAt"] = session->createdAt().toString(Qt::ISODateWithMs);
    obj["updatedAt"] = session->updatedAt().toString(Qt::ISODateWithMs);

    QJsonArray messages;
    const QList<ContextMessage> &sessionMessages = session->messages();
    for (const ContextMessage &message : sessionMessages) {
        QJsonObject msg;
        msg["role"] = static_cast<int>(message.role);
        msg["content"] = message.content;
        msg["metadata"] = message.metadata;
        msg["timestamp"] = message.timestamp.toString(Qt::ISODateWithMs);
        messages.append(msg);
    }
    obj["messages"] = messages;
    obj["state"] = session->state();
    return obj;
}

QSharedPointer<ContextSession> sessionFromJson(const QJsonObject &obj) {
    QString sessionId = obj.value("id").toString();
    if (sessionId.isEmpty()) {
        return QSharedPointer<ContextSession>();
    }

    QList<ContextMessage> messages;
    const QJsonArray messageArray = obj.value("messages").toArray();
    for (const QJsonValue &value : messageArray) {
        if (!value.isObject()) {
            continue;
        }
        QJsonObject msg = value.toObject();
        ContextMessage message;
        message.role = static_cast<MessageRole>(msg.value("role").toInt());
        message.content = msg.value("content").toString();
        message.metadata = msg.value("metadata").toObject();
        message.timestamp = QDateTime::fromString(msg.value("timestamp").toString(), Qt::ISODateWithMs);
        messages.append(message);
    }

    QString title = obj.value("title").toString();
    QDateTime createdAt = QDateTime::fromString(obj.value("createdAt").toString(), Qt::ISODateWithMs);
    QDateTime updatedAt = QDateTime::fromString(obj.value("updatedAt").toString(), Qt::ISODateWithMs);
    if (!createdAt.isValid()) {
        createdAt = QDateTime::currentDateTime();
    }
    if (!updatedAt.isValid()) {
        updatedAt = createdAt;
    }
    return QSharedPointer<ContextSession>::create(sessionId, title, createdAt, updatedAt, messages,
                                                  obj.value("state").toObject());
}

} // namespace

ContextStorage::ContextStorage(QObject *parent) : IContextStorage(parent) {
}

ContextStorage::ContextStorage(const QString &dataDirectory, QObject *parent)
    : IContextStorage(parent), m_dataDirectory(dataDirectory) {
    if (!m_dataDirectory.isEmpty()) {
        QDir().mkpath(m_dataDirectory);
        load();
    }
}

QString ContextStorage::storageKey(const QString &sessionId) {
    // The id is preserved EXACTLY (the review of EndrII on PR #77: the
    // session ids of the sessions system are arbitrary strings - no
    // trimming or normalization is applied, ids that differ by whitespace
    // or by special characters are different sessions with different
    // storage keys).
    if (sessionId.isEmpty()) {
        return QString();
    }

    // The slug of the id: every character outside the file name safe
    // [a-z0-9_-] set becomes a dash, repeated dashes collapse and the
    // slug is capped at 48 characters (the tail dashes are trimmed
    // again). The ASCII range is checked explicitly: a Unicode letter
    // or symbol of an id never reaches the file name either.
    QString slug;
    for (const QChar &character : sessionId) {
        const bool safe = (character >= QLatin1Char('0') && character <= QLatin1Char('9'))
                || (character >= QLatin1Char('a') && character <= QLatin1Char('z'))
                || (character >= QLatin1Char('A') && character <= QLatin1Char('Z'))
                || character == QLatin1Char('-')
                || character == QLatin1Char('_');
        if (safe) {
            slug.append(character.toLower());
        } else if (!slug.isEmpty() && !slug.endsWith(QLatin1Char('-'))) {
            slug.append(QLatin1Char('-'));
        }
    }

    if (slug.size() > 48) {
        slug = slug.left(48);
    }
    while (slug.endsWith(QLatin1Char('-'))) {
        slug.chop(1);
    }

    // The hash of the EXACT id: the 128-bit (32 hex character) prefix of
    // its SHA-256 digest. The ids that slug to the same text (or to an
    // empty slug - an id of only special characters) stay different
    // storage keys, so two sessions never share a session file, and the
    // 128-bit width is collision-resistant: unrelated ids never overwrite
    // each other's persisted files (a 32-bit prefix of unrelated ids can
    // collide - the review of EndrII on PR #77).
    const QByteArray digest = QCryptographicHash::hash(sessionId.toUtf8(), QCryptographicHash::Sha256)
                                      .toHex()
                                      .left(32);

    if (slug.isEmpty()) {
        slug = QStringLiteral("session");
    }

    return slug + QLatin1Char('-') + QString::fromLatin1(digest);
}

QSharedPointer<ContextSession> ContextStorage::createSession(const QString &sessionTitle) {
    return createSession(QString(), sessionTitle);
}

QSharedPointer<ContextSession> ContextStorage::createSession(const QString &sessionId,
                                                             const QString &sessionTitle) {
    // A session with the id that is already stored is returned instead
    // of a second one (the lazy creation of ensureSession() checks it
    // too; the guard keeps the storage consistent when the two-argument
    // form is called directly).
    if (!sessionId.isEmpty()) {
        const QSharedPointer<ContextSession> stored = this->session(sessionId);
        if (stored) {
            setActiveSession(stored->id());
            return stored;
        }
    }

    m_sessionCounter++;
    QString title = sessionTitle.trimmed();
    if (title.isEmpty()) {
        title = QString("Session %1").arg(m_sessionCounter);
    }

    QSharedPointer<ContextSession> session = QSharedPointer<ContextSession>::create(sessionId);
    session->setTitle(title);

    m_sessions.insert(session->id(), session);
    m_sessionOrder.append(session->id());
    trackSession(session);
    persistSession(session);
    emit sessionCreated(session->id());
    setActiveSession(session->id());
    return session;
}

QSharedPointer<ContextSession> ContextStorage::ensureSession(const QString &sessionId,
                                                             const QString &sessionTitle) {
    if (sessionId.isEmpty()) {
        // No id is set: a new session with a generated unique id is
        // initialized (no prior context is restored).
        return createSession(sessionTitle);
    }

    const QSharedPointer<ContextSession> stored = this->session(sessionId);
    if (stored) {
        // The session exists: it is restored (the caller reads its full
        // context) and becomes the active session.
        setActiveSession(sessionId);
        return stored;
    }

    // The session does not exist yet: it is initialized with exactly
    // that id and its context is allocated (empty, new).
    return createSession(sessionId, sessionTitle);
}

QSharedPointer<ContextSession> ContextStorage::session(const QString &sessionId) const {
    return m_sessions.value(sessionId);
}

QStringList ContextStorage::sessions() const {
    return m_sessionOrder;
}

bool ContextStorage::removeSession(const QString &sessionId) {
    auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end()) {
        return false;
    }
    m_sessions.erase(it);
    m_sessionOrder.removeOne(sessionId);
    if (!m_dataDirectory.isEmpty()) {
        QFile::remove(sessionFilePath(m_dataDirectory, sessionId));
    }
    if (m_activeSessionId == sessionId) {
        m_activeSessionId.clear();
        emit activeSessionChanged(QString());
    }
    emit sessionRemoved(sessionId);
    return true;
}

bool ContextStorage::renameSession(const QString &sessionId, const QString &newTitle) {
    QSharedPointer<ContextSession> session = this->session(sessionId);
    if (!session || !session->setTitle(newTitle)) {
        return false;
    }
    return true;
}

QSharedPointer<ContextSession> ContextStorage::activeSession() const {
    return session(m_activeSessionId);
}

bool ContextStorage::activateSession(const QString &sessionId) {
    if (sessionId.isEmpty() || !m_sessions.contains(sessionId)) {
        return false;
    }
    setActiveSession(sessionId);
    return true;
}

void ContextStorage::setActiveSession(const QString &sessionId) {
    if (m_activeSessionId == sessionId) {
        return;
    }
    m_activeSessionId = sessionId;
    emit activeSessionChanged(sessionId);
}

bool ContextStorage::appendMessage(const ContextMessage &message) {
    if (!message.isValid()) {
        return false;
    }
    QSharedPointer<ContextSession> session = activeSession();
    if (!session) {
        return false;
    }
    ContextMessage stored = session->appendMessage(message);
    emit messageAppended(session->id(), stored);
    return true;
}

bool ContextStorage::clearContext(const QString &sessionId) {
    QString id = sessionId.isEmpty() ? m_activeSessionId : sessionId;
    QSharedPointer<ContextSession> session = this->session(id);
    if (!session) {
        return false;
    }
    session->clearMessages();
    return true;
}

QString ContextStorage::dataDirectory() const {
    return m_dataDirectory;
}

bool ContextStorage::isPersistent() const {
    return !m_dataDirectory.isEmpty();
}

bool ContextStorage::save(const QString &sessionId) const {
    if (m_dataDirectory.isEmpty()) {
        return false;
    }
    QSharedPointer<ContextSession> session = this->session(sessionId);
    if (!session) {
        return false;
    }
    return writeSessionFile(session);
}

bool ContextStorage::saveAll() const {
    if (m_dataDirectory.isEmpty()) {
        return false;
    }
    bool success = true;
    for (const QString &sessionId : m_sessionOrder) {
        if (!save(sessionId)) {
            success = false;
        }
    }
    return success;
}

bool ContextStorage::load() {
    if (m_dataDirectory.isEmpty()) {
        return false;
    }
    QDir dir(m_dataDirectory);
    if (!dir.exists() && !dir.mkpath(m_dataDirectory)) {
        return false;
    }

    m_sessions.clear();
    m_sessionOrder.clear();
    m_activeSessionId.clear();
    m_sessionCounter = 0;

    // The first pass parses every session file of the data directory and
    // selects the winning copy of every session id: the releases before
    // the storage key file name format stored the sessions as
    // <sessionId>.json (the review of EndrII on PR #77), so the directory
    // can carry the legacy file and the storage key file of the SAME
    // session next to each other - the newer copy wins (the file with the
    // storage key file name wins an update time tie).
    const QFileInfoList files = dir.entryInfoList({"*.json"}, QDir::Files);
    QList<ParsedSessionFile> parsedFiles;
    QHash<QString, int> winnerIndexes;
    for (const QFileInfo &file : files) {
        QFile sessionFile(file.absoluteFilePath());
        if (!sessionFile.open(QIODevice::ReadOnly)) {
            qWarning() << "ContextStorage: cannot read the session file" << file.absoluteFilePath();
            continue;
        }
        QJsonParseError parseError;
        QJsonDocument doc = QJsonDocument::fromJson(sessionFile.readAll(), &parseError);
        sessionFile.close();
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            qWarning() << "ContextStorage: skipping the invalid session file" << file.absoluteFilePath();
            continue;
        }
        QSharedPointer<ContextSession> session = sessionFromJson(doc.object());
        if (!session) {
            qWarning() << "ContextStorage: skipping the invalid session file" << file.absoluteFilePath();
            continue;
        }

        ParsedSessionFile parsed;
        parsed.fileInfo = file;
        parsed.session = session;
        parsed.canonicalName = (file.fileName()
                                        == ContextStorage::storageKey(session->id())
                                                   + QStringLiteral(".json"));

        const int winnerIndex = winnerIndexes.value(session->id(), -1);
        if (winnerIndex < 0) {
            winnerIndexes.insert(session->id(), parsedFiles.size());
        } else {
            const QSharedPointer<ContextSession> &winner = parsedFiles.at(winnerIndex).session;
            if (session->updatedAt() > winner->updatedAt()
                    || (session->updatedAt() == winner->updatedAt()
                            && parsed.canonicalName && !parsedFiles.at(winnerIndex).canonicalName)) {
                winnerIndexes.insert(session->id(), parsedFiles.size());
            }
        }
        parsedFiles.append(parsed);
    }

    // The migration pass rewrites the winning copies that do not carry
    // the storage key file name (the legacy <sessionId>.json files) under
    // their storage key file names FIRST: the legacy file is removed only
    // after its migrated copy exists, so a failed migration never loses
    // the session and the legacy file is not reloaded after the removal
    // (the review of EndrII on PR #77: removing a migrated session used
    // to leave its legacy JSON behind, which reappeared after a restart).
    QHash<QString, bool> migrated;
    for (int index = 0; index < parsedFiles.size(); ++index) {
        const ParsedSessionFile &parsed = parsedFiles.at(index);
        if (winnerIndexes.value(parsed.session->id(), -1) != index || parsed.canonicalName) {
            continue;
        }
        const bool written = writeSessionFile(parsed.session);
        migrated.insert(parsed.session->id(), written);
        if (!written) {
            qWarning() << "ContextStorage: cannot migrate the legacy session file"
                       << parsed.fileInfo.absoluteFilePath();
        }
    }

    // The loading pass loads the winning copies, removes the migrated
    // legacy files and the stale duplicates of the same session (a
    // duplicate that lost the newer-copy selection is removed, so the
    // session is never loaded twice - the review of EndrII on PR #77).
    QDateTime newestUpdate;
    QString newestSessionId;
    for (int index = 0; index < parsedFiles.size(); ++index) {
        const ParsedSessionFile &parsed = parsedFiles.at(index);
        const QString sessionId = parsed.session->id();
        const int winnerIndex = winnerIndexes.value(sessionId, -1);

        if (winnerIndex != index) {
            // The stale duplicate of a session whose newer copy is loaded:
            // its file is removed so it never reappears. The file at the
            // storage key path of a legacy winner belongs to the migration
            // (it carries the migrated copy) and is never removed here.
            const bool winnerIsLegacy = !parsedFiles.at(winnerIndex).canonicalName;
            if (parsed.canonicalName && winnerIsLegacy) {
                continue;
            }
            if (!QFile::remove(parsed.fileInfo.absoluteFilePath())) {
                qWarning() << "ContextStorage: cannot remove the stale duplicate session file"
                           << parsed.fileInfo.absoluteFilePath();
            }
            continue;
        }

        m_sessions.insert(sessionId, parsed.session);
        m_sessionOrder.append(sessionId);
        trackSession(parsed.session);
        if (parsed.session->updatedAt() > newestUpdate) {
            newestUpdate = parsed.session->updatedAt();
            newestSessionId = sessionId;
        }

        if (!parsed.canonicalName) {
            // The migrated legacy file is removed: the session is stored
            // under its storage key file name from now on.
            if (migrated.value(sessionId, false)
                    && !QFile::remove(parsed.fileInfo.absoluteFilePath())) {
                qWarning() << "ContextStorage: cannot remove the legacy session file"
                           << parsed.fileInfo.absoluteFilePath();
            }
        }
    }

    m_sessionCounter = m_sessions.size();
    if (!newestSessionId.isEmpty()) {
        setActiveSession(newestSessionId);
    }
    return true;
}

void ContextStorage::persistSession(const QSharedPointer<ContextSession> &session) const {
    if (!m_dataDirectory.isEmpty()) {
        writeSessionFile(session);
    }
}

void ContextStorage::trackSession(const QSharedPointer<ContextSession> &session) const {
    connect(session.data(), &ContextSession::messageAppended, this, [this, session](const ContextMessage &) {
        persistSession(session);
    });
    connect(session.data(), &ContextSession::messagesCleared, this, [this, session]() {
        persistSession(session);
    });
    connect(session.data(), &ContextSession::titleChanged, this, [this, session](const QString &) {
        persistSession(session);
    });
    connect(session.data(), &ContextSession::stateChanged, this, [this, session](const QJsonObject &) {
        persistSession(session);
    });
}

bool ContextStorage::writeSessionFile(const QSharedPointer<ContextSession> &session) const {
    if (!QDir().mkpath(m_dataDirectory)) {
        return false;
    }
    const QString filePath = sessionFilePath(m_dataDirectory, session->id());
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        qWarning() << "ContextStorage: cannot write the session file" << filePath;
        return false;
    }
    file.write(QJsonDocument(sessionToJson(session.data())).toJson(QJsonDocument::Indented));
    return true;
}

}
