//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "networkprotocolmanagertest.h"

#include "Core/networkprotocolmanager.h"

#include "Interfaces/INetworkProtocol.h"
#include "Interfaces/INetworkProtocolManager.h"
#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"

#include <QSignalSpy>
#include <QSharedPointer>
#include <QString>
#include <QStringList>

#include <stdexcept>

namespace {

/**
 * @brief The RecordingProtocol class
 *
 * An INetworkProtocol implementation that records the model queries it
 * answers, so the tests can verify that the protocol manager forwards a
 * query to the protocol that is selected as its default protocol.
 */
class RecordingProtocol : public MrSpawner::INetworkProtocol {
public:
    explicit RecordingProtocol(const QString &protocolName, QObject *parent = nullptr)
        : MrSpawner::INetworkProtocol(parent)
        , m_name(protocolName) {
    }

    MrSpawner::ProtocolType type() const override {
        return MrSpawner::ProtocolType::Unknown;
    }

    QString name() const override {
        return m_name;
    }

    QString description() const override {
        return QStringLiteral("A recording protocol of the test");
    }

    bool restoreSession(const QString &, const QString &) override {
        // The recording protocol keeps no native session of the backend
        // (the review of EndrII on issue #83): "not restored".
        return false;
    }

    MrSpawner::ToolResult query(const MrSpawner::ToolRequest &request) override {
        ++m_queryCount;
        m_lastPrompt = request.parameters.value(QStringLiteral("prompt")).toString();

        MrSpawner::ToolResult result;
        if (!m_errorAnswer.isEmpty()) {
            result.status = MrSpawner::ToolStatus::Error;
            result.error = m_errorAnswer;
            return result;
        }

        result.output = m_name + QStringLiteral(":") + m_lastPrompt;
        return result;
    }

    int queryCount() const {
        return m_queryCount;
    }

    QString lastPrompt() const {
        return m_lastPrompt;
    }

    void setErrorAnswer(const QString &error) {
        m_errorAnswer = error;
    }

private:
    QString m_name; //!< the name of the protocol
    int m_queryCount{0}; //!< the number of the answered model queries
    QString m_lastPrompt; //!< the prompt of the last model query
    QString m_errorAnswer; //!< the error message the protocol answers with (empty: a success)
};

/**
 * @brief The UnnamedProtocol class
 *
 * An INetworkProtocol implementation without a name: the protocol manager
 * rejects such a protocol, because its registry is keyed with the name of
 * the protocol.
 */
class UnnamedProtocol : public MrSpawner::INetworkProtocol {
public:
    explicit UnnamedProtocol(QObject *parent = nullptr) : MrSpawner::INetworkProtocol(parent) {
    }

    MrSpawner::ProtocolType type() const override {
        return MrSpawner::ProtocolType::Unknown;
    }

    QString name() const override {
        return QString();
    }

    QString description() const override {
        return QStringLiteral("An unnamed protocol of the test");
    }

    bool restoreSession(const QString &, const QString &) override {
        return false;
    }

    MrSpawner::ToolResult query(const MrSpawner::ToolRequest &) override {
        return MrSpawner::ToolResult();
    }
};

/**
 * @brief The ThrowingProtocol class
 *
 * An INetworkProtocol implementation whose query throws an exception, so
 * the tests verify that the protocol manager converts the exception of a
 * protocol into a structured error result instead of propagating it to the
 * agent.
 */
class ThrowingProtocol : public MrSpawner::INetworkProtocol {
public:
    explicit ThrowingProtocol(QObject *parent = nullptr) : MrSpawner::INetworkProtocol(parent) {
    }

    MrSpawner::ProtocolType type() const override {
        return MrSpawner::ProtocolType::Unknown;
    }

    QString name() const override {
        return QStringLiteral("throwing");
    }

    QString description() const override {
        return QStringLiteral("A throwing protocol of the test");
    }

    bool restoreSession(const QString &, const QString &) override {
        return false;
    }

    MrSpawner::ToolResult query(const MrSpawner::ToolRequest &) override {
        throw std::runtime_error("the model provider is unreachable");
    }
};

/**
 * @brief toolRequest a model query request with a prompt parameter
 * @param prompt the prompt of the query
 * @return the tool request of the model query
 */
MrSpawner::ToolRequest toolRequest(const QString &prompt) {
    MrSpawner::ToolRequest request;
    request.parameters.insert(QStringLiteral("prompt"), prompt);
    return request;
}

} // namespace

void NetworkProtocolManagerTest::test() {
    protocolManagerRegistry();
    defaultProtocolSelection();
    protocolManagerQueries();
    protocolManagerErrors();
}

void NetworkProtocolManagerTest::protocolManagerRegistry() {
    MrSpawner::NetworkProtocolManager manager;

    // An empty manager knows no protocol and has no default protocol.
    QVERIFY(manager.protocols().isEmpty());
    QVERIFY(manager.defaultProtocol().isNull());
    QVERIFY(!manager.hasProtocol(QStringLiteral("recording")));

    const QSharedPointer<MrSpawner::INetworkProtocol> first =
            QSharedPointer<RecordingProtocol>::create(QStringLiteral("recording"));
    QVERIFY(manager.registerProtocol(first));
    QVERIFY(manager.hasProtocol(QStringLiteral("recording")));
    QVERIFY(!manager.protocol(QStringLiteral("recording")).isNull());
    QVERIFY(manager.protocol(QStringLiteral("unknown")).isNull());
    QVERIFY(manager.protocols().contains(QStringLiteral("recording")));

    // A null protocol and a protocol without a name can not be registered.
    QVERIFY(!manager.registerProtocol(QSharedPointer<MrSpawner::INetworkProtocol>()));
    QVERIFY(!manager.registerProtocol(QSharedPointer<UnnamedProtocol>::create()));

    // A protocol with a name that is already registered is rejected.
    const QSharedPointer<MrSpawner::INetworkProtocol> duplicate =
            QSharedPointer<RecordingProtocol>::create(QStringLiteral("recording"));
    QVERIFY(!manager.registerProtocol(duplicate));
    QCOMPARE(manager.protocols().size(), 1);

    // The registered protocol is removed with its registry entry.
    QVERIFY(manager.unregisterProtocol(QStringLiteral("recording")));
    QVERIFY(!manager.hasProtocol(QStringLiteral("recording")));
    QVERIFY(manager.protocols().isEmpty());
    QVERIFY(!manager.unregisterProtocol(QStringLiteral("recording")));
    QVERIFY(!manager.unregisterProtocol(QStringLiteral("unknown")));
}

void NetworkProtocolManagerTest::defaultProtocolSelection() {
    MrSpawner::NetworkProtocolManager manager;

    QSignalSpy registeredSpy(&manager, &MrSpawner::INetworkProtocolManager::protocolRegistered);
    QSignalSpy defaultSpy(&manager, &MrSpawner::INetworkProtocolManager::defaultProtocolChanged);

    const QSharedPointer<MrSpawner::INetworkProtocol> first =
            QSharedPointer<RecordingProtocol>::create(QStringLiteral("first"));
    const QSharedPointer<RecordingProtocol> secondProtocol =
            QSharedPointer<RecordingProtocol>::create(QStringLiteral("second"));
    const QSharedPointer<MrSpawner::INetworkProtocol> second = secondProtocol;

    // The first registered protocol becomes the default protocol of the
    // manager: the host application gets a working model connection without
    // selecting a protocol by hand.
    QVERIFY(manager.registerProtocol(first));
    QCOMPARE(defaultSpy.count(), 1);
    QCOMPARE(defaultSpy.takeFirst().at(0).toString(), QStringLiteral("first"));
    QVERIFY(manager.defaultProtocol() == first);

    QVERIFY(manager.registerProtocol(second));
    // The following registrations do not change the default protocol.
    QCOMPARE(defaultSpy.count(), 0);
    QVERIFY(manager.defaultProtocol() == first);
    QCOMPARE(registeredSpy.count(), 2);

    // The default protocol is changed with setDefaultProtocol().
    QVERIFY(manager.setDefaultProtocol(QStringLiteral("second")));
    QCOMPARE(defaultSpy.count(), 1);
    QCOMPARE(defaultSpy.takeFirst().at(0).toString(), QStringLiteral("second"));
    QVERIFY(manager.defaultProtocol() == second);

    // An unknown protocol can not be selected and the current default is
    // kept.
    QVERIFY(!manager.setDefaultProtocol(QStringLiteral("unknown")));
    QVERIFY(manager.defaultProtocol() == second);

    // Selecting the current default protocol again is accepted and does not
    // emit the signal a second time.
    QVERIFY(manager.setDefaultProtocol(QStringLiteral("second")));
    QCOMPARE(defaultSpy.count(), 0);

    // Unregistering the default protocol clears the default: the manager
    // has no default protocol until a new one is selected.
    QVERIFY(manager.unregisterProtocol(QStringLiteral("second")));
    QCOMPARE(defaultSpy.count(), 1);
    QVERIFY(defaultSpy.takeFirst().at(0).toString().isEmpty());
    QVERIFY(manager.defaultProtocol().isNull());
    QVERIFY(manager.hasProtocol(QStringLiteral("first")));

    // The remaining protocol becomes selectable again.
    QVERIFY(manager.setDefaultProtocol(QStringLiteral("first")));
    QVERIFY(manager.defaultProtocol() == first);
}

void NetworkProtocolManagerTest::protocolManagerQueries() {
    MrSpawner::NetworkProtocolManager manager;

    const QSharedPointer<RecordingProtocol> first =
            QSharedPointer<RecordingProtocol>::create(QStringLiteral("first"));
    const QSharedPointer<RecordingProtocol> secondProtocol =
            QSharedPointer<RecordingProtocol>::create(QStringLiteral("second"));
    const QSharedPointer<MrSpawner::INetworkProtocol> second = secondProtocol;

    QVERIFY(manager.registerProtocol(first));
    QVERIFY(manager.registerProtocol(second));

    // The query runs through the default protocol (the first registered
    // protocol) and the answer of the protocol is handed back to the caller.
    const MrSpawner::ToolResult result = manager.query(toolRequest(QStringLiteral("hello")));
    QVERIFY(result.isSuccessful());
    QCOMPARE(result.output, QStringLiteral("first:hello"));
    QCOMPARE(first->queryCount(), 1);
    QCOMPARE(first->lastPrompt(), QStringLiteral("hello"));
    QCOMPARE(secondProtocol->queryCount(), 0);

    // The asynchronous query runs through the default protocol as well.
    const MrSpawner::ToolResult sendResult = manager.send(toolRequest(QStringLiteral("world")));
    QVERIFY(sendResult.isSuccessful());
    QCOMPARE(sendResult.output, QStringLiteral("first:world"));
    QCOMPARE(first->queryCount(), 2);

    // After the default protocol is changed, the queries run through the
    // new default protocol.
    QVERIFY(manager.setDefaultProtocol(QStringLiteral("second")));
    const MrSpawner::ToolResult selectedResult = manager.query(toolRequest(QStringLiteral("again")));
    QVERIFY(selectedResult.isSuccessful());
    QCOMPARE(selectedResult.output, QStringLiteral("second:again"));
    QCOMPARE(secondProtocol->queryCount(), 1);
    QCOMPARE(first->queryCount(), 2);
}

void NetworkProtocolManagerTest::protocolManagerErrors() {
    MrSpawner::NetworkProtocolManager manager;

    // A query without a default protocol is reported as a structured error
    // result: the agent retries the query or fails the task with the reason
    // instead of crashing.
    const MrSpawner::ToolResult emptyResult = manager.query(toolRequest(QStringLiteral("hello")));
    QVERIFY(!emptyResult.isSuccessful());
    QVERIFY(emptyResult.error.contains(QStringLiteral("no default protocol")));

    const MrSpawner::ToolResult emptySendResult = manager.send(toolRequest(QStringLiteral("hello")));
    QVERIFY(!emptySendResult.isSuccessful());
    QVERIFY(emptySendResult.error.contains(QStringLiteral("no default protocol")));

    // The error result of a protocol is handed back unchanged.
    const QSharedPointer<RecordingProtocol> failing =
            QSharedPointer<RecordingProtocol>::create(QStringLiteral("failing"));
    failing->setErrorAnswer(QStringLiteral("the model provider refused the query"));
    QVERIFY(manager.registerProtocol(failing));

    const MrSpawner::ToolResult failingResult = manager.query(toolRequest(QStringLiteral("hello")));
    QVERIFY(!failingResult.isSuccessful());
    QCOMPARE(failingResult.error, QStringLiteral("the model provider refused the query"));

    // The exception of a protocol is converted into a structured error
    // result with the reason of the exception.
    QVERIFY(manager.unregisterProtocol(QStringLiteral("failing")));
    QVERIFY(manager.registerProtocol(QSharedPointer<ThrowingProtocol>::create()));

    const MrSpawner::ToolResult throwingResult = manager.query(toolRequest(QStringLiteral("hello")));
    QVERIFY(!throwingResult.isSuccessful());
    QVERIFY(throwingResult.error.contains(QStringLiteral("throwing")));
    QVERIFY(throwingResult.error.contains(QStringLiteral("the model provider is unreachable")));
}