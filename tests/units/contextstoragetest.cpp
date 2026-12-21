//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "contextstoragetest.h"

#include "Core/contextstorage.h"
#include "Interfaces/IContextStorage.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QSharedPointer>
#include <QThread>

using MrSpawner::ContextMessage;
using MrSpawner::ContextSession;
using MrSpawner::ContextStorage;
using MrSpawner::MessageRole;

void ContextStorageTest::test() {
    sessionCreation();
    sessionQueries();
    sessionRename();
    sessionRemoval();
    activeSession();
    contextMessages();
    clearContext();
    storageSignals();
    sessionIdNormalization();
    ensureSessionById();
    sessionStatePersistence();
    persistenceRoundTrip();
    persistenceRemovalAndCorruption();
    legacySessionFileMigration();
}

void ContextStorageTest::sessionCreation() {
    ContextStorage storage;

    QSharedPointer<ContextSession> first = storage.createSession("first");
    QVERIFY(first);
    QVERIFY(!first->id().isEmpty());
    QCOMPARE(first->title(), QString("first"));
    QVERIFY(first->createdAt().isValid());
    QVERIFY(first->updatedAt().isValid());
    QCOMPARE(first->messageCount(), 0);

    // A second session gets a unique id
    QSharedPointer<ContextSession> second = storage.createSession("second");
    QVERIFY(second);
    QVERIFY(first->id() != second->id());

    // Empty titles get a generated default title
    QSharedPointer<ContextSession> third = storage.createSession();
    QVERIFY(third);
    QCOMPARE(third->title(), QString("Session 3"));

    // All sessions are listed in creation order
    QStringList ids = storage.sessions();
    QCOMPARE(ids.size(), 3);
    QCOMPARE(ids.at(0), first->id());
    QCOMPARE(ids.at(1), second->id());
    QCOMPARE(ids.at(2), third->id());

    // The in-memory storage has no data directory
    QVERIFY(!storage.isPersistent());
    QVERIFY(storage.dataDirectory().isEmpty());
    QVERIFY(!storage.save(first->id()));
    QVERIFY(!storage.saveAll());
}

void ContextStorageTest::sessionQueries() {
    ContextStorage storage;
    QSharedPointer<ContextSession> session = storage.createSession("query");

    QCOMPARE(storage.session(session->id()).data(), session.data());
    QVERIFY(!storage.session("unknown-session"));
    QVERIFY(!storage.session(""));
}

void ContextStorageTest::sessionRename() {
    ContextStorage storage;
    QSharedPointer<ContextSession> session = storage.createSession("old title");

    QVERIFY(storage.renameSession(session->id(), "new title"));
    QCOMPARE(session->title(), QString("new title"));

    QVERIFY(!storage.renameSession(session->id(), ""));
    QVERIFY(!storage.renameSession(session->id(), "   "));
    QCOMPARE(session->title(), QString("new title"));
    QVERIFY(!storage.renameSession("unknown-session", "new title"));
}

void ContextStorageTest::sessionRemoval() {
    ContextStorage storage;
    QSharedPointer<ContextSession> first = storage.createSession("first");
    QSharedPointer<ContextSession> second = storage.createSession("second");

    QVERIFY(storage.removeSession(first->id()));
    QVERIFY(!storage.session(first->id()));
    QCOMPARE(storage.sessions(), QStringList{second->id()});
    QVERIFY(!storage.removeSession(first->id()));
    QVERIFY(!storage.removeSession("unknown-session"));
}

void ContextStorageTest::activeSession() {
    ContextStorage storage;

    // No session is active on a fresh storage
    QVERIFY(!storage.activeSession());
    QVERIFY(!storage.activateSession(""));
    QVERIFY(!storage.activateSession("unknown-session"));

    // The created session becomes the active session
    QSharedPointer<ContextSession> first = storage.createSession("first");
    QVERIFY(storage.activeSession());
    QCOMPARE(storage.activeSession()->id(), first->id());

    // A newer session replaces the active session
    QSharedPointer<ContextSession> second = storage.createSession("second");
    QCOMPARE(storage.activeSession()->id(), second->id());

    // The agent can switch back to an older session
    QVERIFY(storage.activateSession(first->id()));
    QCOMPARE(storage.activeSession()->id(), first->id());

    // Removing the active session deactivates the storage
    QVERIFY(storage.removeSession(first->id()));
    QVERIFY(!storage.activeSession());
}

void ContextStorageTest::contextMessages() {
    ContextStorage storage;

    // Nothing can be appended when no session is active
    QVERIFY(!storage.appendMessage(ContextMessage(MessageRole::User, "orphan")));

    QSharedPointer<ContextSession> session = storage.createSession("chat");

    ContextMessage user(MessageRole::User, "hello");
    QVERIFY(storage.appendMessage(user));
    QCOMPARE(session->messageCount(), 1);
    QCOMPARE(session->message(0).role, MessageRole::User);
    QCOMPARE(session->message(0).content, QString("hello"));
    QVERIFY(session->message(0).timestamp.isValid());

    // Empty messages are rejected
    QVERIFY(!storage.appendMessage(ContextMessage()));
    QVERIFY(!storage.appendMessage(ContextMessage(MessageRole::User, "")));

    // Tool messages carry their tool data in the metadata
    QJsonObject metadata;
    metadata["tool"] = "read_file";
    ContextMessage tool(MessageRole::Tool, "file content", metadata);
    QVERIFY(storage.appendMessage(tool));
    QCOMPARE(session->messageCount(), 2);
    QCOMPARE(session->message(1).role, MessageRole::Tool);
    QCOMPARE(session->message(1).metadata["tool"].toString(), QString("read_file"));

    // Out-of-range message access returns an invalid message
    QVERIFY(!session->message(-1).isValid());
    QVERIFY(!session->message(session->messageCount()).isValid());

    // The session update time follows the context changes
    QVERIFY(session->updatedAt() >= session->createdAt());

    // The context can be cleared on the session itself
    QVERIFY(session->clearMessages());
    QCOMPARE(session->messageCount(), 0);
    QVERIFY(!session->clearMessages());
}

void ContextStorageTest::clearContext() {
    ContextStorage storage;
    QSharedPointer<ContextSession> first = storage.createSession("first");
    QSharedPointer<ContextSession> second = storage.createSession("second");

    storage.activateSession(first->id());
    QVERIFY(storage.appendMessage(ContextMessage(MessageRole::User, "first context")));
    storage.activateSession(second->id());
    QVERIFY(storage.appendMessage(ContextMessage(MessageRole::User, "second context")));

    // The empty id clears the context of the active session
    QVERIFY(storage.clearContext());
    QCOMPARE(second->messageCount(), 0);
    QCOMPARE(first->messageCount(), 1);

    QVERIFY(storage.clearContext(first->id()));
    QCOMPARE(first->messageCount(), 0);
    QVERIFY(!storage.clearContext("unknown-session"));
}

void ContextStorageTest::storageSignals() {
    ContextStorage storage;

    QSignalSpy createdSpy(&storage, &MrSpawner::IContextStorage::sessionCreated);
    QSignalSpy removedSpy(&storage, &MrSpawner::IContextStorage::sessionRemoved);
    QSignalSpy activeSpy(&storage, &MrSpawner::IContextStorage::activeSessionChanged);
    QSignalSpy messageSpy(&storage, &MrSpawner::IContextStorage::messageAppended);
    QCOMPARE(createdSpy.count(), 0);

    QSharedPointer<ContextSession> session = storage.createSession("signals");
    QCOMPARE(createdSpy.count(), 1);
    QCOMPARE(createdSpy.at(0).at(0).toString(), session->id());
    QCOMPARE(activeSpy.count(), 1);
    QCOMPARE(activeSpy.at(0).at(0).toString(), session->id());

    QVERIFY(storage.appendMessage(ContextMessage(MessageRole::Assistant, "answer")));
    QCOMPARE(messageSpy.count(), 1);
    QCOMPARE(messageSpy.at(0).at(0).toString(), session->id());
    QCOMPARE(messageSpy.at(0).at(1).value<ContextMessage>().content, QString("answer"));

    QVERIFY(storage.removeSession(session->id()));
    QCOMPARE(removedSpy.count(), 1);
    QCOMPARE(removedSpy.at(0).at(0).toString(), session->id());
    QCOMPARE(activeSpy.count(), 2);
    QCOMPARE(activeSpy.at(1).at(0).toString(), QString());
}

void ContextStorageTest::sessionIdNormalization() {
    // The session ids of the sessions system are arbitrary strings (the
    // -session option of the agent takes any id, e.g. "my session"): the
    // storage maps them to file name safe storage keys (a slug with a
    // short hash of the id), so spaces and special characters never break
    // the session file paths.
    const QString key = ContextStorage::storageKey(QStringLiteral("my session"));
    QVERIFY2(!key.isEmpty(), qPrintable(key));
    QVERIFY2(!key.contains(QLatin1Char(' ')), qPrintable(key));
    QCOMPARE(key, ContextStorage::storageKey(QStringLiteral("my session")));

    // The slug keeps the readable part of the id.
    QVERIFY2(key.startsWith(QStringLiteral("my-session-")), qPrintable(key));

    // Different ids stay different storage keys even when they slug to
    // the same text (the hash of the full id tells them apart).
    QVERIFY(ContextStorage::storageKey(QStringLiteral("my session"))
            != ContextStorage::storageKey(QStringLiteral("my-session")));

    // Path separators, traversal, reserved characters, Unicode and very
    // long ids never break the key: no separator, no traversal, no space
    // and a bounded length (the 48 character slug cap + the dash + the
    // 32 hex character hash of the id).
    const QStringList unsafeIds{QStringLiteral("../../etc/passwd"),
                                QStringLiteral("a/b"),
                                QStringLiteral("a\\b"),
                                QStringLiteral("con:*?\"<>|"),
                                QStringLiteral("###"),
                                QStringLiteral("ünïcödé ñame"),
                                QString(200, QLatin1Char('a')) + QStringLiteral("/x")};
    for (const QString &id : unsafeIds) {
        const QString unsafeKey = ContextStorage::storageKey(id);
        QVERIFY2(!unsafeKey.isEmpty(), qPrintable(id));
        QVERIFY2(!unsafeKey.contains(QLatin1Char('/')) && !unsafeKey.contains(QLatin1Char('\\')),
                 qPrintable(unsafeKey));
        QVERIFY2(!unsafeKey.contains(QStringLiteral("..")), qPrintable(unsafeKey));
        QVERIFY2(!unsafeKey.contains(QLatin1Char(' ')), qPrintable(unsafeKey));
        QVERIFY2(unsafeKey.size() <= 81, qPrintable(unsafeKey));
    }

    // An id of only special characters gets the generated slug prefix.
    QVERIFY2(ContextStorage::storageKey(QStringLiteral("###"))
                     .startsWith(QStringLiteral("session-")),
             qPrintable(ContextStorage::storageKey(QStringLiteral("###"))));

    // The key carries the 128-bit (32 hex character) prefix of the
    // SHA-256 hash of the id (the review of EndrII on PR #77: the 32-bit
    // prefix of unrelated ids could collide and overwrite each other's
    // persisted files).
    const QRegularExpression keyPattern(QStringLiteral("^[a-z0-9_-]+-[0-9a-f]{32}$"));
    for (const QString &id : {QStringLiteral("my session"), QStringLiteral("###"),
                              QStringLiteral("work"), QString(200, QLatin1Char('a'))}) {
        const QString patternKey = ContextStorage::storageKey(id);
        QVERIFY2(keyPattern.match(patternKey).hasMatch(),
                 qPrintable(QStringLiteral("The storage key '%1' does not carry the 32 hex "
                                           "character hash of the id").arg(patternKey)));
    }

    // The id is preserved EXACTLY (the review of EndrII on PR #77): ids
    // that differ by whitespace or by special characters are different
    // sessions with different storage keys - no trimming, no collapsing.
    QVERIFY2(ContextStorage::storageKey(QStringLiteral("work"))
                     != ContextStorage::storageKey(QStringLiteral(" work ")),
             qPrintable(QStringLiteral("The ids 'work' and ' work ' share the storage key %1")
                                .arg(ContextStorage::storageKey(QStringLiteral("work")))));
    QVERIFY(ContextStorage::storageKey(QStringLiteral(" work "))
            == ContextStorage::storageKey(QStringLiteral(" work ")));
    QVERIFY(ContextStorage::storageKey(QStringLiteral("work"))
            == ContextStorage::storageKey(QStringLiteral("work")));
    // A blank id is a valid id of its own (it is kept exactly, only the
    // EMPTY id has no storage key).
    QVERIFY2(!ContextStorage::storageKey(QStringLiteral("   ")).isEmpty(),
             qPrintable(ContextStorage::storageKey(QStringLiteral("   "))));
    QVERIFY(ContextStorage::storageKey(QStringLiteral("   "))
            != ContextStorage::storageKey(QStringLiteral("work")));

    // The empty id has no storage key: the session gets a generated
    // unique id instead.
    QVERIFY(ContextStorage::storageKey(QString()).isEmpty());
}

void ContextStorageTest::ensureSessionById() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString dataDir = tmpDir.filePath(QStringLiteral("sessions"));

    {
        ContextStorage storage(dataDir);

        // The session does not exist yet: it is initialized lazily with
        // exactly that id and becomes the active session.
        QSharedPointer<ContextSession> session = storage.ensureSession(QStringLiteral("my session"));
        QVERIFY(session);
        QCOMPARE(session->id(), QString(QStringLiteral("my session")));
        QCOMPARE(session->messageCount(), 0);
        QVERIFY(storage.activeSession());
        QCOMPARE(storage.activeSession()->id(), QString(QStringLiteral("my session")));

        QVERIFY(storage.appendMessage(ContextMessage(MessageRole::User, QStringLiteral("hello"))));

        // The session exists: the SAME session is returned (its context
        // is restored by the caller, no second session is created).
        QSharedPointer<ContextSession> again = storage.ensureSession(QStringLiteral("my session"));
        QVERIFY(again);
        QCOMPARE(again->id(), QString(QStringLiteral("my session")));
        QCOMPARE(again->messageCount(), 1);
        QCOMPARE(storage.sessions().size(), 1);

        // A different id creates a different session.
        QSharedPointer<ContextSession> other = storage.ensureSession(QStringLiteral("other session"));
        QVERIFY(other);
        QCOMPARE(other->id(), QString(QStringLiteral("other session")));
        QCOMPARE(other->messageCount(), 0);
        QCOMPARE(storage.sessions().size(), 2);

        // An empty id creates a new session with a generated unique id.
        QSharedPointer<ContextSession> generated = storage.ensureSession(QString());
        QVERIFY(generated);
        QVERIFY(!generated->id().isEmpty());
        QVERIFY(generated->id() != QString(QStringLiteral("my session")));

        // The session files are named with the storage keys of the ids:
        // the raw id (with its space) never reaches the file path.
        QVERIFY(QFile::exists(QDir(dataDir)
                                      .filePath(ContextStorage::storageKey(QStringLiteral("my session"))
                                                + QStringLiteral(".json"))));
        QVERIFY(!QFile::exists(QDir(dataDir).filePath(QStringLiteral("my session.json"))));
    }

    // The sessions are restored from the store by their ids.
    ContextStorage reopened(dataDir);
    QSharedPointer<ContextSession> restored = reopened.session(QStringLiteral("my session"));
    QVERIFY(restored);
    QCOMPARE(restored->messageCount(), 1);
    QCOMPARE(restored->message(0).content, QString(QStringLiteral("hello")));

    QSharedPointer<ContextSession> restoredOther = reopened.session(QStringLiteral("other session"));
    QVERIFY(restoredOther);
    QCOMPARE(restoredOther->messageCount(), 0);
}

void ContextStorageTest::sessionStatePersistence() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString dataDir = tmpDir.filePath(QStringLiteral("state"));

    {
        ContextStorage storage(dataDir);
        QSharedPointer<ContextSession> session = storage.ensureSession(QStringLiteral("state session"));

        // The state dump of the session (the model fingerprint of the run
        // that stored the context, issue #71) is persisted with the
        // session.
        QJsonObject state;
        state[QStringLiteral("fingerprint")] = QStringLiteral("the-model-fingerprint");
        session->setState(state);
    }

    ContextStorage reopened(dataDir);
    QSharedPointer<ContextSession> restored = reopened.session(QStringLiteral("state session"));
    QVERIFY(restored);
    QCOMPARE(restored->state().value(QStringLiteral("fingerprint")).toString(),
             QString(QStringLiteral("the-model-fingerprint")));
}

void ContextStorageTest::persistenceRoundTrip() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString dataDir = tmpDir.filePath("context");

    ContextStorage storage(dataDir);
    QVERIFY(storage.isPersistent());
    QCOMPARE(storage.dataDirectory(), dataDir);
    QVERIFY(storage.load());

    QSharedPointer<ContextSession> session = storage.createSession("persisted");
    QJsonObject metadata;
    metadata["tool"] = "write_file";
    QVERIFY(storage.appendMessage(ContextMessage(MessageRole::User, "hello world")));
    QVERIFY(storage.appendMessage(ContextMessage(MessageRole::Tool, "written", metadata)));

    // The session is stored as a JSON file in the data directory (the
    // file is named with the storage key of the session id, issue #71).
    QVERIFY(QFile::exists(QDir(dataDir)
                                  .filePath(ContextStorage::storageKey(session->id())
                                            + QStringLiteral(".json"))));

    // A second storage instance loads the stored sessions
    ContextStorage reopened(dataDir);
    QCOMPARE(reopened.sessions(), storage.sessions());
    QVERIFY(reopened.saveAll());

    QSharedPointer<ContextSession> loaded = reopened.session(session->id());
    QVERIFY(loaded);
    QCOMPARE(loaded->title(), QString("persisted"));
    QCOMPARE(loaded->messageCount(), 2);
    QCOMPARE(loaded->message(0).role, MessageRole::User);
    QCOMPARE(loaded->message(0).content, QString("hello world"));
    QCOMPARE(loaded->message(1).role, MessageRole::Tool);
    QCOMPARE(loaded->message(1).metadata["tool"].toString(), QString("write_file"));
    QVERIFY(loaded->message(0).timestamp.isValid());

    // The session with the newest update time becomes active
    QSharedPointer<ContextSession> older = reopened.createSession("older");
    QThread::msleep(5);
    loaded->appendMessage(ContextMessage(MessageRole::Assistant, "again"));
    QVERIFY(reopened.activateSession(older->id()));
    ContextStorage reread(dataDir);
    QCOMPARE(reread.activeSession()->id(), session->id());
}

void ContextStorageTest::persistenceRemovalAndCorruption() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString dataDir = tmpDir.filePath("context");

    ContextStorage storage(dataDir);
    QSharedPointer<ContextSession> session = storage.createSession("doomed");
    QVERIFY(QFile::exists(QDir(dataDir)
                                  .filePath(ContextStorage::storageKey(session->id())
                                            + QStringLiteral(".json"))));

    QVERIFY(storage.removeSession(session->id()));
    QVERIFY(!QFile::exists(QDir(dataDir)
                                   .filePath(ContextStorage::storageKey(session->id())
                                             + QStringLiteral(".json"))));

    // Corrupted session files are skipped without aborting the load
    QFile corrupt(QDir(dataDir).filePath("corrupted.json"));
    QVERIFY(corrupt.open(QIODevice::WriteOnly));
    corrupt.write("this is not a json session");
    corrupt.close();

    QJsonObject valid;
    valid["id"] = "valid-session";
    valid["title"] = "valid";
    QFile validFile(QDir(dataDir).filePath("valid.json"));
    QVERIFY(validFile.open(QIODevice::WriteOnly));
    validFile.write(QJsonDocument(valid).toJson());
    validFile.close();

    ContextStorage reopened(dataDir);
    QCOMPARE(reopened.sessions(), QStringList{"valid-session"});
    QCOMPARE(reopened.activeSession()->id(), QString("valid-session"));
}

void ContextStorageTest::legacySessionFileMigration() {
    // The review of EndrII on PR #77: the releases before the storage key
    // file name format stored the sessions as <sessionId>.json. The load()
    // migrates a legacy file to the storage key file name and removes it,
    // so a removed migrated session does not reappear after a restart and
    // a session is never loaded twice.
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString dataDir = tmpDir.filePath(QStringLiteral("legacy"));

    // A legacy session file of the old <sessionId>.json format: the id is
    // the file name (the old format did not hash or slug it).
    const QString legacyId = QStringLiteral("my legacy session");
    const QString legacyPath = QDir(dataDir).filePath(legacyId + QStringLiteral(".json"));
    QVERIFY(QDir().mkpath(dataDir));
    {
        QJsonObject legacy;
        legacy[QStringLiteral("id")] = legacyId;
        legacy[QStringLiteral("title")] = QStringLiteral("The legacy session");
        QJsonArray messages;
        QJsonObject message;
        message[QStringLiteral("role")] = static_cast<int>(MessageRole::User);
        message[QStringLiteral("content")] = QStringLiteral("hello from the legacy release");
        message[QStringLiteral("timestamp")] =
                QDateTime::currentDateTime().toString(Qt::ISODateWithMs);
        messages.append(message);
        legacy[QStringLiteral("messages")] = messages;

        QFile legacyFile(legacyPath);
        QVERIFY(legacyFile.open(QIODevice::WriteOnly));
        legacyFile.write(QJsonDocument(legacy).toJson());
        legacyFile.close();
    }

    {
        // The load migrates the legacy file: the session is loaded with its
        // messages ...
        ContextStorage storage(dataDir);
        QSharedPointer<ContextSession> migrated = storage.session(legacyId);
        QVERIFY(migrated);
        QCOMPARE(migrated->messageCount(), 1);
        QCOMPARE(migrated->message(0).content, QString(QStringLiteral("hello from the legacy release")));
        QCOMPARE(storage.sessions(), QStringList{legacyId});

        // ... stored under the storage key file name ...
        const QString keyPath = QDir(dataDir)
                                        .filePath(ContextStorage::storageKey(legacyId)
                                                  + QStringLiteral(".json"));
        QVERIFY2(QFile::exists(keyPath), qPrintable(keyPath));
        // ... and the legacy file is removed (it must not be reloaded).
        QVERIFY2(!QFile::exists(legacyPath), qPrintable(legacyPath));

        // Removing the migrated session removes its file: the session does
        // NOT reappear after a restart (the legacy file is gone).
        QVERIFY(storage.removeSession(legacyId));
    }

    ContextStorage reopened(dataDir);
    QVERIFY2(reopened.sessions().isEmpty(),
             qPrintable(QStringLiteral("The removed migrated session reappeared: %1")
                                .arg(reopened.sessions().join(QStringLiteral(", ")))));

    // A session is never loaded twice: the legacy file of a session whose
    // storage key file already exists is removed (the newer copy wins).
    {
        ContextStorage storage(dataDir);
        const QString dupId = QStringLiteral("dup session");
        QSharedPointer<ContextSession> created = storage.createSession(dupId,
                                                                       QStringLiteral("The duplicate"));
        QVERIFY(created);
        QCOMPARE(created->id(), dupId);
        QVERIFY(storage.appendMessage(ContextMessage(MessageRole::User, QStringLiteral("the new copy"))));

        // The legacy duplicate of the SAME session (the old format file
        // name) with an older context.
        QJsonObject legacy;
        legacy[QStringLiteral("id")] = dupId;
        legacy[QStringLiteral("title")] = QStringLiteral("The legacy duplicate");
        legacy[QStringLiteral("messages")] = QJsonArray();
        legacy[QStringLiteral("updatedAt")] =
                QDateTime::currentDateTime().addDays(-1).toString(Qt::ISODateWithMs);
        QFile dupLegacy(QDir(dataDir).filePath(dupId + QStringLiteral(".json")));
        QVERIFY(dupLegacy.open(QIODevice::WriteOnly));
        dupLegacy.write(QJsonDocument(legacy).toJson());
        dupLegacy.close();

        ContextStorage dupReopened(dataDir);
        // The session is loaded ONCE (the newer storage key copy wins) ...
        QCOMPARE(dupReopened.sessions().count(dupId), 1);
        QSharedPointer<ContextSession> loaded = dupReopened.session(dupId);
        QVERIFY(loaded);
        QCOMPARE(loaded->messageCount(), 1);
        QCOMPARE(loaded->message(0).content, QString(QStringLiteral("the new copy")));
        // ... and the stale legacy duplicate file is removed.
        QVERIFY2(!QFile::exists(QDir(dataDir).filePath(dupId + QStringLiteral(".json"))),
                 qPrintable(dupId));
    }
}
