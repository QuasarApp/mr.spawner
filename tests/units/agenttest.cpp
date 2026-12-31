//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "agenttest.h"

#include "Core/agent.h"
#include "Core/contextstorage.h"
#include "Core/pluginmanager.h"
#include "Core/toolmanager.h"
#include "Interfaces/IAgent.h"
#include "Interfaces/IAgentProvider.h"
#include "Interfaces/IPlugin.h"
#include "Interfaces/ITool.h"
#include "Interfaces/ToolRequest.h"

#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QMetaType>
#include <QSharedPointer>
#include <QString>
#include <QTemporaryDir>

#include <functional>

namespace {

/**
 * @brief The FakeProtocol class
 *
 * A scripted INetworkProtocol implementation for the agent tests: every
 * query() answers the next scripted step (a streamed success answer or
 * a failure) and records the abort() calls.
 */
class FakeProtocol : public MrSpawner::INetworkProtocol {
public:
    struct Step {
        bool fail{false};             //!< the query fails with a model error
        QStringList chunks;           //!< the streamed answer chunks
        QString answer;               //!< the complete answer of the step
        QStringList reasoning;        //!< the streamed reasoning chunks of the step
                                      //!< (the chain of thought of the model, issue #59)
    };

    explicit FakeProtocol(QObject *parent = nullptr)
        : MrSpawner::INetworkProtocol(parent) {
    }

    void queueStep(const Step &step) {
        m_steps.append(step);
    }

    MrSpawner::ProtocolType type() const override {
        return MrSpawner::ProtocolType::LlamaCpp;
    }

    QString name() const override {
        return QStringLiteral("fake");
    }

    QString description() const override {
        return QStringLiteral("The fake protocol of the agent tests");
    }

    MrSpawner::ToolResult query(const MrSpawner::ToolRequest &request) override {
        m_lastRequest = request;
        ++m_calls;

        // The onQuery callback runs at the start of the query, to cancel
        // the agent while the model query is in flight (the cancellation
        // test of the protocol manager path).
        if (m_onQuery) {
            m_onQuery();
        }

        MrSpawner::ToolResult result;
        if (m_steps.isEmpty()) {
            result.status = MrSpawner::ToolStatus::Error;
            result.error = QStringLiteral("The fake protocol has no scripted step left");
            return result;
        }

        const Step step = m_steps.takeFirst();
        if (step.fail) {
            result.status = MrSpawner::ToolStatus::Error;
            result.error = QStringLiteral("The fake model call failed");
            return result;
        }

        // The streaming protocols announce the answer chunks through the
        // response signal during the query, and the reasoning chunks of the
        // model (the chain of thought of the model, issue #59) through the
        // reasoning signal during the query.
        for (const QString &chunk : step.reasoning) {
            emit reasoning(chunk);
        }
        for (const QString &chunk : step.chunks) {
            emit response(chunk);
        }

        result.status = MrSpawner::ToolStatus::Success;
        result.output = step.answer;
        return result;
    }

    void emitReasoning(const QString &chunk) {
        // The reasoning chunk of a query that is NOT running: the
        // reasoning relay test uses it to pin that the relay of the
        // agent is removed after the model query.
        emit reasoning(chunk);
    }

    void abort() override {
        ++m_aborts;
    }

    QJsonObject configuration() const override {
        return m_configuration;
    }

    void setConfiguration(const QJsonObject &configuration) {
        m_configuration = configuration;
    }

    void setOnQuery(const std::function<void()> &onQuery) {
        m_onQuery = onQuery;
    }

    /**
     * @brief setSessionStateSaved the session state report of the fake
     *
     * The report the agent reads after every query (the review of EndrII
     * on PR #77): the agent stores the model fingerprint of the run in the
     * session state only while the report is true - a run whose state save
     * failed does not mark the saved state of the session as current. The
     * default reports the current state (the fake protocol does not save a
     * session state).
     */
    void setSessionStateSaved(bool saved) {
        m_sessionStateSaved = saved;
    }

    bool sessionStateSaved() const override {
        return m_sessionStateSaved;
    }

    /**
     * @brief setNativeSessionRestore the native session restore result of
     * the fake protocol
     *
     * The report the fake gives to INetworkProtocol::restoreSession() -
     * the native backend session restore of the backend-agnostic sessions
     * model (the review of EndrII on issue #83): true makes the resume of
     * the context session restore the native session of the backend (the
     * queries of the run carry the new messages of the session only),
     * false reports "not restored" (the cold start: the queries carry the
     * full message history of the session). The default reports "not
     * restored" (the safe fallback of the contract).
     */
    void setNativeSessionRestore(bool restored) {
        m_nativeSessionRestore = restored;
    }

    bool restoreSession(const QString &sessionId,
                        const QString &backendSessionId) override {
        ++m_restoreSessionCalls;
        m_lastRestoreSessionId = sessionId;
        m_lastRestoreBackendSessionId = backendSessionId;
        return m_nativeSessionRestore;
    }

    /**
     * @brief setBackendSessionId the backend session handle of the fake
     *
     * The handle the fake reports through INetworkProtocol::backendSessionId()
     * (the native session of the backend of the review of EndrII on
     * issue #83): the agent stores it in the session state of the commit
     * step of the run and hands it back to restoreSession() at the resume
     * of the next run of the session. An empty handle (the default) keeps
     * the backend without a native session.
     */
    void setBackendSessionId(const QString &backendSessionId) {
        m_backendSessionId = backendSessionId;
    }

    QString backendSessionId() const override {
        return m_backendSessionId;
    }

    int restoreSessionCalls() const {
        return m_restoreSessionCalls;
    }

    QString lastRestoreSessionId() const {
        return m_lastRestoreSessionId;
    }

    QString lastRestoreBackendSessionId() const {
        return m_lastRestoreBackendSessionId;
    }

    MrSpawner::ToolRequest lastRequest() const {
        return m_lastRequest;
    }

    int calls() const {
        return m_calls;
    }

    int aborts() const {
        return m_aborts;
    }

private:
    QList<Step> m_steps;
    std::function<void()> m_onQuery;
    MrSpawner::ToolRequest m_lastRequest;
    int m_calls{0};
    int m_aborts{0};
    QJsonObject m_configuration; //!< the JSON configuration of the fake (the model fingerprint of the agent, issue #71)
    bool m_sessionStateSaved{true}; //!< the session state report of the fake (the fingerprint gate of the agent, PR #77 review)
    bool m_nativeSessionRestore{false}; //!< the native session restore report of the fake (the review of EndrII on issue #83)
    QString m_backendSessionId; //!< the backend session handle of the fake (empty: the backend keeps no native session)
    int m_restoreSessionCalls{0}; //!< the number of the restoreSession() calls of the fake (the resume pins of the agent)
    QString m_lastRestoreSessionId; //!< the session id of the last restoreSession() call of the fake
    QString m_lastRestoreBackendSessionId; //!< the backend session handle of the last restoreSession() call of the fake
};

/**
 * @brief The MessageHandlerGuard class
 *
 * A scoped qInstallMessageHandler() window of the tests (the audit log
 * collector pattern of the work_dir boundary tests): it collects the
 * warning messages of the run and restores the previous handler in its
 * destructor. The restore must not depend on the end of the test
 * function: a failing QVERIFY2 returns early, and a handler that points
 * at a destroyed local object crashes the next message of the run.
 */
class MessageHandlerGuard {
public:
    MessageHandlerGuard() {
        s_activeGuard = this;
        m_previousHandler = qInstallMessageHandler(&MessageHandlerGuard::collect);
    }

    ~MessageHandlerGuard() {
        qInstallMessageHandler(m_previousHandler);
        s_activeGuard = nullptr;
    }

    MessageHandlerGuard(const MessageHandlerGuard &) = delete;
    MessageHandlerGuard &operator=(const MessageHandlerGuard &) = delete;

    QStringList messages() const {
        return m_messages;
    }

    bool contains(const QString &text) const {
        for (const QString &message : m_messages) {
            if (message.contains(text)) {
                return true;
            }
        }
        return false;
    }

private:
    static void collect(QtMsgType type, const QMessageLogContext &, const QString &message) {
        if (s_activeGuard != nullptr && type == QtWarningMsg) {
            s_activeGuard->m_messages.append(message);
        }
    }

    static inline MessageHandlerGuard *s_activeGuard = nullptr;
    QtMessageHandler m_previousHandler = nullptr;
    QStringList m_messages;
};

/**
 * @brief The FakeProtocolManager class
 *
 * A minimal INetworkProtocolManager implementation for the agent tests:
 * it registers the fake protocols and queries the default protocol.
 */
class FakeProtocolManager : public MrSpawner::INetworkProtocolManager {
public:
    explicit FakeProtocolManager(QObject *parent = nullptr)
        : MrSpawner::INetworkProtocolManager(parent) {
    }

    bool registerProtocol(const QSharedPointer<MrSpawner::INetworkProtocol> &protocol) override {
        if (protocol.isNull() || m_protocols.contains(protocol->name())) {
            return false;
        }
        m_protocols.insert(protocol->name(), protocol);
        if (m_default.isNull()) {
            m_default = protocol;
        }
        return true;
    }

    bool unregisterProtocol(const QString &protocolName) override {
        return m_protocols.remove(protocolName) > 0;
    }

    bool hasProtocol(const QString &protocolName) const override {
        return m_protocols.contains(protocolName);
    }

    QSharedPointer<MrSpawner::INetworkProtocol> protocol(const QString &protocolName) const override {
        return m_protocols.value(protocolName);
    }

    QStringList protocols() const override {
        return m_protocols.keys();
    }

    QSharedPointer<MrSpawner::INetworkProtocol> defaultProtocol() const override {
        return m_default;
    }

    bool setDefaultProtocol(const QString &protocolName) override {
        const auto protocol = m_protocols.value(protocolName);
        if (protocol.isNull()) {
            return false;
        }
        m_default = protocol;
        return true;
    }

    MrSpawner::ToolResult query(const MrSpawner::ToolRequest &request) override {
        if (m_default.isNull()) {
            MrSpawner::ToolResult result;
            result.status = MrSpawner::ToolStatus::Error;
            result.error = QStringLiteral("The fake protocol manager has no default protocol");
            return result;
        }
        return m_default->query(request);
    }

    MrSpawner::ToolResult send(const MrSpawner::ToolRequest &request) override {
        return query(request);
    }

private:
    QHash<QString, QSharedPointer<MrSpawner::INetworkProtocol>> m_protocols;
    QSharedPointer<MrSpawner::INetworkProtocol> m_default;
};

/**
 * @brief The FakeTool class
 *
 * A scripted ITool implementation for the agent tests: every execute()
 * returns the next scripted result (or echoes the input parameter) and
 * records the executions and the abort() calls. The onExecute callback
 * runs at the start of execute(), to cancel the agent from inside the
 * tool call in the cancellation tests.
 */
class FakeTool : public MrSpawner::ITool {
public:
    explicit FakeTool(const QString &toolName = QStringLiteral("echo"), QObject *parent = nullptr)
        : MrSpawner::ITool(parent), m_name(toolName) {
    }

    QString name() const override {
        return m_name;
    }

    QString description() const override {
        return QStringLiteral("The echo tool of the agent tests");
    }

    QString parametersDescription() const override {
        return QStringLiteral("{\"type\":\"object\"}");
    }

    bool requiresApproval() const override {
        return m_requiresApproval;
    }

    void setRequiresApproval(bool requiresApproval) {
        m_requiresApproval = requiresApproval;
    }

    MrSpawner::ToolResult execute(const MrSpawner::ToolRequest &request) override {
        ++m_executions;
        m_lastInput = request.parameters.value(QStringLiteral("input")).toString();

        if (m_onExecute) {
            m_onExecute();
        }

        MrSpawner::ToolResult result;
        if (!m_results.isEmpty()) {
            result = m_results.takeFirst();
            return result;
        }

        result.status = MrSpawner::ToolStatus::Success;
        result.output = QStringLiteral("echo:") + m_lastInput;
        return result;
    }

    void queueResult(const MrSpawner::ToolResult &result) {
        m_results.append(result);
    }

    void setOnExecute(const std::function<void()> &onExecute) {
        m_onExecute = onExecute;
    }

    void abort() override {
        ++m_aborts;
    }

    int executions() const {
        return m_executions;
    }

    int aborts() const {
        return m_aborts;
    }

    QString lastInput() const {
        return m_lastInput;
    }

private:
    QString m_name;
    QList<MrSpawner::ToolResult> m_results;
    std::function<void()> m_onExecute;
    bool m_requiresApproval{false};
    int m_executions{0};
    int m_aborts{0};
    QString m_lastInput;
};

MrSpawner::ToolResult errorResult(const QString &error) {
    MrSpawner::ToolResult result;
    result.status = MrSpawner::ToolStatus::Error;
    result.error = error;
    return result;
}

MrSpawner::ToolResult successResult(const QString &output) {
    MrSpawner::ToolResult result;
    result.status = MrSpawner::ToolStatus::Success;
    result.output = output;
    return result;
}

QString toolCallDecision(const QString &toolName, const QString &input) {
    return QStringLiteral("{\"tool\": \"%1\", \"parameters\": {\"input\": \"%2\"}}")
            .arg(toolName, input);
}

QString doneDecision(const QString &answer) {
    // The explicit completion object of issue #104: the only way a
    // text answer completes the task before any tool call of the run.
    return QStringLiteral("{\"done\": true, \"answer\": \"%1\"}").arg(answer);
}

}

void AgentTest::test() {
    agentLoopCompletes();
    agentStreamingOutput();
    agentReasoningOutput();
    agentProtocolManagerReasoningOutput();
    agentCancellationDuringToolCall();
    agentCancelWhenNoLoopRunsIsIgnored();
    agentCancelledRunDoesNotCancelTheNextRun();
    agentModelRetries();
    agentRetryExhausted();
    agentToolErrorRecovery();
    agentUnknownToolRecovery();
    agentToolRequiresApproval();
    agentToolApprovalRunsTheTool();
    agentYoloModeRunsTheApprovalToolWithoutApproval();
    agentObservationSignalReportsTheToolResult();
    agentMalformedToolCallIsFedBack();
    agentInvalidDecisionsFailTheTask();
    agentXmlFunctionCallToolCallIsExecuted();
    agentMalformedXmlFunctionCallIsFedBack();
    agentPrematureTextAnswerIsFedBack();
    agentExplicitDoneCompletesWithoutTools();
    agentMalformedDoneIsFedBack();
    agentPrematureAnswersAreFedBackUntilToolCall();
    agentPrematureAnswersRespectTheIterationLimit();
    agentToolCallWithTrailingDecisionIsExecuted();
    agentDoneWithTrailingTextCompletesWithoutTools();
    agentIterationLimit();
    agentRunsUntilTheTaskIsDone();
    agentStateMetatypeIsRegisteredAutomatically();
    agentRequiresModelConnection();
    agentProtocolManagerQueries();
    agentCancelAbortsTheManagerProtocol();
    agentSystemPromptIsSentOnce();
    agentPluginProvidesAgent();
    agentRunsInContextSession();
    agentRestoresThePriorContextOfTheSession();
    agentSessionStateInvalidatedOnModelChange();
    agentFingerprintIsKeptWhenTheStateSaveFails();
    agentResumesTheNativeBackendSessionOfTheSession();
}

void AgentTest::agentLoopCompletes() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("echo"), QStringLiteral("hi"))});
    protocol.queueStep({false, {}, QStringLiteral("All done!")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    QSignalSpy stateSpy(&agent, &MrSpawner::IAgent::stateChanged);
    QSignalSpy decisionSpy(&agent, &MrSpawner::IAgent::decisionMade);
    QSignalSpy finishedSpy(&agent, &MrSpawner::IAgent::finished);

    QCOMPARE(agent.state(), MrSpawner::AgentState::Idle);
    QVERIFY(agent.start(QStringLiteral("do the task")));
    QCOMPARE(agent.task(), QString("do the task"));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);

    // The loop ran the tool call and answered with the final result.
    QCOMPARE(protocol.calls(), 2);
    QCOMPARE(tool->executions(), 1);
    QCOMPARE(tool->lastInput(), QString("hi"));

    QCOMPARE(decisionSpy.count(), 2);
    QCOMPARE(finishedSpy.count(), 1);
    const MrSpawner::ToolResult result = finishedSpy.takeFirst().at(0).value<MrSpawner::ToolResult>();
    QVERIFY(result.isSuccessful());
    QCOMPARE(result.output, QString("All done!"));

    // The state sequence of the cycle: thinking, acting, observing,
    // thinking, completed.
    QVERIFY(stateSpy.count() >= 4);
    QCOMPARE(stateSpy.at(0).at(0).value<MrSpawner::AgentState>(), MrSpawner::AgentState::Thinking);
    QCOMPARE(stateSpy.at(1).at(0).value<MrSpawner::AgentState>(), MrSpawner::AgentState::Acting);
    QCOMPARE(stateSpy.at(2).at(0).value<MrSpawner::AgentState>(), MrSpawner::AgentState::Observing);
    QCOMPARE(stateSpy.last().at(0).value<MrSpawner::AgentState>(), MrSpawner::AgentState::Completed);

    // The message history of the run: the task, the decision, the tool
    // observation and the final answer.
    QCOMPARE(agent.messageCount(), 4);
    QCOMPARE(agent.messages().at(0).role, MrSpawner::MessageRole::User);
    QCOMPARE(agent.messages().at(1).role, MrSpawner::MessageRole::Assistant);
    QCOMPARE(agent.messages().at(2).role, MrSpawner::MessageRole::Tool);
    QCOMPARE(agent.messages().at(2).content, QString("echo:hi"));
    QCOMPARE(agent.messages().at(2).metadata.value(QStringLiteral("tool")).toString(),
             QString("echo"));
    QCOMPARE(agent.messages().at(3).role, MrSpawner::MessageRole::Assistant);
    QCOMPARE(agent.messages().at(3).content, QString("All done!"));
}

void AgentTest::agentStreamingOutput() {
    FakeProtocol protocol;
    protocol.queueStep({false, {QStringLiteral("Hello "), QStringLiteral("world!")},
                        doneDecision(QStringLiteral("Hello world!"))});

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);

    QSignalSpy responseSpy(&agent, &MrSpawner::IAgent::response);
    QVERIFY(agent.start(QStringLiteral("say hello")));

    // The streamed chunks of the model answer are relayed to the
    // response signal of the agent.
    QCOMPARE(responseSpy.count(), 2);
    QCOMPARE(responseSpy.at(0).at(0).toString(), QString("Hello "));
    QCOMPARE(responseSpy.at(1).at(0).toString(), QString("world!"));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
}

void AgentTest::agentReasoningOutput() {
    FakeProtocol protocol;
    protocol.queueStep({false, {QStringLiteral("Hello "), QStringLiteral("world!")},
                        doneDecision(QStringLiteral("Hello world!")),
                        {QStringLiteral("Let "), QStringLiteral("think")}});

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);

    QSignalSpy reasoningSpy(&agent, &MrSpawner::IAgent::reasoning);
    QVERIFY(agent.start(QStringLiteral("say hello")));

    // The reasoning chunks of the model protocol are relayed to the
    // reasoning signal of the agent (the live reasoning display of the
    // issue #59): the host of the agent displays them as a separate section
    // of the run, before the final answer of the model.
    QCOMPARE(reasoningSpy.count(), 2);
    QCOMPARE(reasoningSpy.at(0).at(0).toString(), QString("Let "));
    QCOMPARE(reasoningSpy.at(1).at(0).toString(), QString("think"));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
}

void AgentTest::agentProtocolManagerReasoningOutput() {
    FakeProtocol protocol;
    protocol.queueStep({false, {QStringLiteral("Hello "), QStringLiteral("world!")},
                        doneDecision(QStringLiteral("Hello world!")),
                        {QStringLiteral("Let "), QStringLiteral("think")}});

    FakeProtocolManager protocolManager;
    // The protocol object is stack allocated in the test: the manager
    // keeps a non-owning reference of it.
    QVERIFY(protocolManager.registerProtocol(
            QSharedPointer<MrSpawner::INetworkProtocol>(&protocol,
                                                        [](MrSpawner::INetworkProtocol *) {})));

    MrSpawner::Agent agent;
    // The agent runs its model queries through the protocol manager (the
    // path of the agents the PluginManager provides, they are connected
    // with the protocol manager of the plugin manager), not through a
    // directly connected protocol.
    agent.setProtocolManager(&protocolManager);

    QSignalSpy reasoningSpy(&agent, &MrSpawner::IAgent::reasoning);
    QVERIFY(agent.start(QStringLiteral("say hello")));

    // The reasoning chunks of the DEFAULT protocol of the manager are
    // relayed to the reasoning signal of the agent while the query runs
    // (the live reasoning display of the issue #59): the relay of the
    // agent covers the protocol manager path too, not only the directly
    // connected protocol.
    QCOMPARE(reasoningSpy.count(), 2);
    QCOMPARE(reasoningSpy.at(0).at(0).toString(), QString("Let "));
    QCOMPARE(reasoningSpy.at(1).at(0).toString(), QString("think"));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);

    // The relay belongs to the query in flight and is removed after it:
    // a reasoning chunk the protocol emits outside a model query does not
    // reach the host of the agent.
    protocol.emitReasoning(QStringLiteral("outside of a query"));
    QCOMPARE(reasoningSpy.count(), 2);
}

void AgentTest::agentCancellationDuringToolCall() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    tool->setOnExecute([&agent]() {
        agent.cancel();
    });
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("echo"), QStringLiteral("hi"))});
    protocol.queueStep({false, {}, QStringLiteral("never reached")});
    agent.setProtocol(&protocol);

    QSignalSpy finishedSpy(&agent, &MrSpawner::IAgent::finished);
    QVERIFY(agent.start(QStringLiteral("cancel me")));

    // The tool call cancelled the loop: the loop stopped before the
    // second decision step with the Cancelled state.
    QCOMPARE(agent.state(), MrSpawner::AgentState::Cancelled);
    QCOMPARE(protocol.calls(), 1);
    QCOMPARE(tool->executions(), 1);
    QVERIFY(tool->aborts() >= 1);
    QVERIFY(protocol.aborts() >= 1);

    QCOMPARE(finishedSpy.count(), 1);
    const MrSpawner::ToolResult result = finishedSpy.takeFirst().at(0).value<MrSpawner::ToolResult>();
    QCOMPARE(static_cast<int>(result.status), static_cast<int>(MrSpawner::ToolStatus::Aborted));
}

void AgentTest::agentCancelWhenNoLoopRunsIsIgnored() {
    FakeProtocol protocol;
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("first run"))});
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("second run"))});

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);

    // The cancel request belongs to the running loop only: a cancel that
    // arrives before the first start() is ignored, the loop runs the task.
    agent.cancel();
    // The ignored cancel does not abort anything: there is no in-flight
    // model query or tool call to abort.
    QCOMPARE(protocol.aborts(), 0);

    QVERIFY(agent.start(QStringLiteral("cancel before start")));

    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(protocol.calls(), 1);
    QCOMPARE(agent.messages().last().content, QString("first run"));

    // A cancel that arrives after a finished run is ignored as well: it
    // does not cancel the next run and it does not abort anything.
    agent.cancel();
    QCOMPARE(protocol.aborts(), 0);

    QVERIFY(agent.start(QStringLiteral("cancel after the run")));

    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(protocol.calls(), 2);
    QCOMPARE(agent.messages().last().content, QString("second run"));
}

void AgentTest::agentCancelledRunDoesNotCancelTheNextRun() {
    MrSpawner::ToolManager toolManager;
    MrSpawner::Agent agent;

    auto tool = QSharedPointer<FakeTool>::create();
    // The tool call cancels the running loop from inside the tool.
    tool->setOnExecute([&agent]() {
        agent.cancel();
    });
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("echo"), QStringLiteral("hi"))});
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("second run"))});
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    // The first run is cancelled during the tool call.
    QVERIFY(agent.start(QStringLiteral("cancel me")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Cancelled);
    QCOMPARE(tool->executions(), 1);

    // The cancel request of the cancelled run does not leak into the next
    // run: the second run works on its task and completes it.
    QVERIFY(agent.start(QStringLiteral("run again")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(protocol.calls(), 2);
    QCOMPARE(agent.messages().last().content, QString("second run"));
}

void AgentTest::agentModelRetries() {
    FakeProtocol protocol;
    protocol.queueStep({true, {}, QString()});
    protocol.queueStep({true, {}, QString()});
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("ok"))});

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);

    QVERIFY(agent.start(QStringLiteral("retry me")));

    // The two failed model calls were retried and the third attempt
    // completed the task.
    QCOMPARE(protocol.calls(), 3);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
}

void AgentTest::agentRetryExhausted() {
    FakeProtocol protocol;
    for (int i = 0; i < 5; ++i) {
        protocol.queueStep({true, {}, QString()});
    }

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);
    agent.setMaxRetries(2);

    QSignalSpy finishedSpy(&agent, &MrSpawner::IAgent::finished);
    QVERIFY(agent.start(QStringLiteral("fail me")));

    // The model call failed in every attempt (1 + maxRetries attempts):
    // the task failed with the model error.
    QCOMPARE(protocol.calls(), 3);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Failed);
    QCOMPARE(finishedSpy.count(), 1);
    const MrSpawner::ToolResult result = finishedSpy.takeFirst().at(0).value<MrSpawner::ToolResult>();
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("failed")));
}

void AgentTest::agentToolErrorRecovery() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    tool->queueResult(errorResult(QStringLiteral("the tool exploded")));
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("echo"), QStringLiteral("hi"))});
    protocol.queueStep({false, {}, QStringLiteral("recovered")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    QVERIFY(agent.start(QStringLiteral("recover me")));

    // The failed tool call is reported to the model as the observation
    // (the error message), so the model self-corrected in the next
    // decision step and completed the task.
    QCOMPARE(tool->executions(), 1);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messageCount(), 4);
    QVERIFY(agent.messages().at(2).content.contains(QStringLiteral("the tool exploded")));
    QCOMPARE(agent.messages().at(3).content, QString("recovered"));
}

void AgentTest::agentUnknownToolRecovery() {
    FakeProtocol protocol;
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("nope"), QStringLiteral("hi"))});
    protocol.queueStep({false, {}, QStringLiteral("done")});

    MrSpawner::ToolManager toolManager;
    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    QVERIFY(agent.start(QStringLiteral("unknown tool")));

    // The tool manager reports the unknown tool as a structured error
    // observation and the model completes the task in the next step.
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messageCount(), 4);
    QVERIFY(agent.messages().at(2).content.contains(QStringLiteral("Unknown tool")));
}

void AgentTest::agentToolRequiresApproval() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create(QStringLiteral("run_command"));
    // The tool needs the approval of the user before it runs (the
    // destructive tools of the project and the tools of the servers that
    // report ITool::requiresApproval() work this way).
    tool->setRequiresApproval(true);
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("run_command"),
                                                    QStringLiteral("rm -rf /"))});
    protocol.queueStep({false, {}, QStringLiteral("done")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);
    // The yolo mode of the agent is disabled: the agent asks for the
    // approval of the tool with the approvalRequested signal and, without
    // the approval, the tool call is rejected (the approval path of the
    // tool call; the yolo mode of the default runs the tool without
    // asking - see agentYoloModeRunsTheApprovalToolWithoutApproval).
    agent.setYoloMode(false);

    QSignalSpy approvalSpy(&agent, &MrSpawner::IAgent::approvalRequested);
    QSignalSpy observationSpy(&agent, &MrSpawner::IAgent::observationMade);

    QVERIFY(agent.start(QStringLiteral("destructive task")));

    // The tool call of the tool that needs the approval is rejected: the
    // tool does not run without the approval of the user, the rejection
    // is reported to the model as the observation and the model
    // completes the task in the next decision step.
    QCOMPARE(approvalSpy.count(), 1);
    QCOMPARE(approvalSpy.at(0).at(0).toString(), QString("run_command"));
    QCOMPARE(tool->executions(), 0);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messageCount(), 4);
    QVERIFY(agent.messages().at(2).content.contains(QStringLiteral("requires the approval")));
    QVERIFY(agent.messages().at(2).content.contains(QStringLiteral("not executed")));
    QCOMPARE(agent.messages().at(3).content, QString("done"));

    // The rejection of the tool call is reported with the observationMade
    // signal as well: the name of the tool and the rejected result of the
    // call (the rejection message).
    QCOMPARE(observationSpy.count(), 1);
    QCOMPARE(observationSpy.at(0).at(0).toString(), QString("run_command"));
    const auto rejectedResult = observationSpy.at(0).at(1).value<MrSpawner::ToolResult>();
    QCOMPARE(rejectedResult.status, MrSpawner::ToolStatus::Rejected);
    QVERIFY(rejectedResult.error.contains(QStringLiteral("requires the approval")));
}

void AgentTest::agentToolApprovalRunsTheTool() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create(QStringLiteral("run_command"));
    tool->setRequiresApproval(true);
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("run_command"),
                                                    QStringLiteral("ls -la"))});
    protocol.queueStep({false, {}, QStringLiteral("done")});
    // The steps of the second run: the approved tool runs again without a
    // new approval request.
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("run_command"),
                                                    QStringLiteral("ls -la"))});
    protocol.queueStep({false, {}, QStringLiteral("done again")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);
    // The yolo mode of the agent is disabled: the agent asks for the
    // approval of the tool with the approvalRequested signal and the
    // connected slot grants it (the approval path of the tool call).
    agent.setYoloMode(false);

    // The approval of the user is granted through the approvalRequested
    // signal: the connected slot approves the tool synchronously, so the
    // tool call runs with the approval.
    QObject::connect(&agent, &MrSpawner::IAgent::approvalRequested, &agent,
                     [&agent](const QString &toolName) {
                         agent.setToolApproved(toolName, true);
                     });

    QVERIFY(agent.start(QStringLiteral("approved task")));

    QCOMPARE(tool->executions(), 1);
    QCOMPARE(tool->lastInput(), QString("ls -la"));
    QVERIFY(agent.isToolApproved(QStringLiteral("run_command")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messages().at(2).content, QString("echo:ls -la"));

    // The approval belongs to the agent and not to a single run: the
    // granted approval stays until it is revoked.
    QVERIFY(agent.start(QStringLiteral("approved task again")));
    QCOMPARE(tool->executions(), 2);

    agent.setToolApproved(QStringLiteral("run_command"), false);
    QVERIFY(!agent.isToolApproved(QStringLiteral("run_command")));
}

void AgentTest::agentYoloModeRunsTheApprovalToolWithoutApproval() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create(QStringLiteral("run_command"));
    tool->setRequiresApproval(true);
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("run_command"),
                                                    QStringLiteral("rm -rf /"))});
    protocol.queueStep({false, {}, QStringLiteral("done")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    // The yolo mode of the agent is enabled by default (the review of
    // EndrII on PR #58: "the yolo mode must be enabled by default"): the
    // agent works on the task without waiting for an approval that may
    // never come, so the tool that requires the approval runs without
    // asking the user.
    QVERIFY(agent.isYoloMode());

    QSignalSpy approvalSpy(&agent, &MrSpawner::IAgent::approvalRequested);

    QVERIFY(agent.start(QStringLiteral("destructive task")));

    // The tool ran without an approval request: the approval state of the
    // tool stays ungranted and the tool result is the observation of the
    // next decision step.
    QCOMPARE(approvalSpy.count(), 0);
    QCOMPARE(tool->executions(), 1);
    QCOMPARE(tool->lastInput(), QString("rm -rf /"));
    QVERIFY(!agent.isToolApproved(QStringLiteral("run_command")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messageCount(), 4);
    QCOMPARE(agent.messages().at(2).content, QString("echo:rm -rf /"));
    QCOMPARE(agent.messages().at(3).content, QString("done"));

    // The yolo mode can be disabled: with it the agent asks for the
    // approval of the tool again (the approvalRequested signal) and,
    // without an approval, the tool call is rejected.
    agent.setYoloMode(false);
    QVERIFY(!agent.isYoloMode());

    FakeProtocol secondProtocol;
    secondProtocol.queueStep({false, {}, toolCallDecision(QStringLiteral("run_command"),
                                                          QStringLiteral("ls"))});
    secondProtocol.queueStep({false, {}, QStringLiteral("done again")});
    agent.setProtocol(&secondProtocol);

    QVERIFY(agent.start(QStringLiteral("destructive task again")));

    QCOMPARE(approvalSpy.count(), 1);
    QCOMPARE(approvalSpy.at(0).at(0).toString(), QString("run_command"));
    QCOMPARE(tool->executions(), 1);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messageCount(), 4);
    QVERIFY(agent.messages().at(2).content.contains(QStringLiteral("requires the approval")));
    QCOMPARE(agent.messages().at(3).content, QString("done again"));
}

void AgentTest::agentObservationSignalReportsTheToolResult() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("echo"), QStringLiteral("hi"))});
    protocol.queueStep({false, {}, QStringLiteral("done")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    QSignalSpy observationSpy(&agent, &MrSpawner::IAgent::observationMade);

    QVERIFY(agent.start(QStringLiteral("observation task")));

    // The result of the tool call is reported with the observationMade
    // signal before the observation step: the name of the tool and the
    // successful result of it (the host of the agent logs the work of the
    // tools with it - the output, the failure or the rejection of every
    // tool call as it happens).
    QCOMPARE(observationSpy.count(), 1);
    QCOMPARE(observationSpy.at(0).at(0).toString(), QString("echo"));
    const auto result = observationSpy.at(0).at(1).value<MrSpawner::ToolResult>();
    QVERIFY(result.isSuccessful());
    QCOMPARE(result.output, QString("echo:hi"));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
}

void AgentTest::agentMalformedToolCallIsFedBack() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    // The first answer of the model is a malformed tool call JSON: it is
    // not a valid tool call and it is not the final answer of the task
    // either, the error of the decision is the observation of the next
    // decision step.
    protocol.queueStep({false, {}, QStringLiteral("{\"tool\": \"echo\", \"parameters\": }")});
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("echo"), QStringLiteral("hi"))});
    protocol.queueStep({false, {}, QStringLiteral("recovered")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    QVERIFY(agent.start(QStringLiteral("recover the decision")));

    // The malformed tool call did not end the task with the Completed
    // state: the model corrected the decision and completed the task.
    QCOMPARE(protocol.calls(), 3);
    QCOMPARE(tool->executions(), 1);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messageCount(), 6);
    QCOMPARE(agent.messages().at(1).role, MrSpawner::MessageRole::Assistant);
    QCOMPARE(agent.messages().at(2).role, MrSpawner::MessageRole::Tool);
    QVERIFY(agent.messages().at(2).content.contains(QStringLiteral("not a valid tool call")));
    QCOMPARE(agent.messages().at(5).content, QString("recovered"));
}

void AgentTest::agentInvalidDecisionsFailTheTask() {
    FakeProtocol protocol;
    // The model answers with a malformed tool call in every step: the
    // task does not move forward.
    for (int i = 0; i < 5; ++i) {
        protocol.queueStep({false, {}, QStringLiteral("{\"tool\": }")});
    }

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);

    QSignalSpy finishedSpy(&agent, &MrSpawner::IAgent::finished);
    QVERIFY(agent.start(QStringLiteral("invalid decisions")));

    // The loop stops with the Failed state after the invalid decisions in
    // a row (the invalid decision limit of the agent loop): it does not
    // run the unlimited iteration limit with a model that never answers a
    // valid decision.
    QCOMPARE(agent.state(), MrSpawner::AgentState::Failed);
    QCOMPARE(protocol.calls(), 3);
    QCOMPARE(finishedSpy.count(), 1);
    const MrSpawner::ToolResult result = finishedSpy.takeFirst().at(0).value<MrSpawner::ToolResult>();
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("invalid tool call")));
}

void AgentTest::agentXmlFunctionCallToolCallIsExecuted() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    // The issue #88 scenario: the model answers the decision step with
    // the XML function call format of its training (the <function=name>
    // block with the <parameter=key>value</parameter> entries) instead
    // of the JSON tool call of the instructions - the agent executes
    // the tool call instead of ending the session with the tool call
    // text as the answer of the agent. The parameter value carries the
    // multi-line shape of the model answers (the surrounding
    // whitespace of the value is trimmed).
    protocol.queueStep({false, {},
                        QStringLiteral("<function=echo>\n"
                                       "<parameter=input>\n"
                                       "hi\n"
                                       "</parameter>\n"
                                       "</function>")});
    protocol.queueStep({false, {}, QStringLiteral("All done!")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    QVERIFY(agent.start(QStringLiteral("run the tool")));

    // The XML tool call ran as a tool call of the loop: the tool
    // executed with the parsed (trimmed) parameter and the task
    // completed with the final answer of the model after the
    // observation of the tool result.
    QCOMPARE(protocol.calls(), 2);
    QCOMPARE(tool->executions(), 1);
    QCOMPARE(tool->lastInput(), QString("hi"));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);

    // The context carries the raw XML decision as the assistant message
    // and the tool result as the observation of the next step.
    QCOMPARE(agent.messageCount(), 4);
    QVERIFY(agent.messages().at(1).content.contains(QStringLiteral("<function=echo>")));
    QCOMPARE(agent.messages().at(2).role, MrSpawner::MessageRole::Tool);
    QVERIFY(agent.messages().at(2).content.contains(QStringLiteral("echo:hi")));
    QCOMPARE(agent.messages().at(3).content, QString("All done!"));
}

void AgentTest::agentMalformedXmlFunctionCallIsFedBack() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    // The model answers with a MALFORMED XML function call (the function
    // block is not closed): the answer is not a valid tool call and it
    // is not the final answer of the task either - the error of the
    // decision is the observation of the next decision step, so the
    // session does not end with a tool call text as the answer (the
    // protection of the issue #88 for the shapes the parser can not
    // read).
    protocol.queueStep({false, {}, QStringLiteral("<function=echo><parameter=input>hi")});
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("echo"), QStringLiteral("hi"))});
    protocol.queueStep({false, {}, QStringLiteral("recovered")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    QVERIFY(agent.start(QStringLiteral("recover the xml decision")));

    // The malformed XML tool call did not end the task with the
    // Completed state: the model corrected the decision and completed
    // the task with the JSON tool call of the instructions.
    QCOMPARE(protocol.calls(), 3);
    QCOMPARE(tool->executions(), 1);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messageCount(), 6);
    QCOMPARE(agent.messages().at(1).role, MrSpawner::MessageRole::Assistant);
    QCOMPARE(agent.messages().at(2).role, MrSpawner::MessageRole::Tool);
    QVERIFY(agent.messages().at(2).content.contains(QStringLiteral("not a valid tool call")));
    QCOMPARE(agent.messages().at(5).content, QString("recovered"));
}

void AgentTest::agentPrematureTextAnswerIsFedBack() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    // The issue #104 scenario: the model announces the work it plans
    // to do in plain text ("I will test all the tools now") instead of
    // calling a tool. The announcement is not the final answer of the
    // task: it is fed back as the observation, the model calls the
    // tool, and the task completes with the result after the tool.
    protocol.queueStep({false, {}, QStringLiteral("I will test all the tools now.")});
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("echo"), QStringLiteral("hi"))});
    protocol.queueStep({false, {}, QStringLiteral("All done!")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    QVERIFY(agent.start(QStringLiteral("test all the tools")));

    // The announcement did not end the task: the tool ran and the task
    // completed with the answer after the observation of the tool.
    QCOMPARE(protocol.calls(), 3);
    QCOMPARE(tool->executions(), 1);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);

    // The context carries the announcement as the assistant message,
    // the premature observation and the tool result.
    QCOMPARE(agent.messageCount(), 6);
    QCOMPARE(agent.messages().at(1).role, MrSpawner::MessageRole::Assistant);
    QCOMPARE(agent.messages().at(2).role, MrSpawner::MessageRole::Tool);
    QVERIFY(agent.messages().at(2).content.contains(QStringLiteral("not the final answer")));
    QCOMPARE(agent.messages().at(3).role, MrSpawner::MessageRole::Assistant);
    QCOMPARE(agent.messages().at(4).role, MrSpawner::MessageRole::Tool);
    QVERIFY(agent.messages().at(4).content.contains(QStringLiteral("echo:hi")));
    QCOMPARE(agent.messages().at(5).content, QString("All done!"));
}

void AgentTest::agentExplicitDoneCompletesWithoutTools() {
    FakeProtocol protocol;
    // A task that needs no tools completes with the explicit
    // completion object of issue #104, without any tool call.
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("The answer is 42."))});

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);

    QVERIFY(agent.start(QStringLiteral("what is the answer?")));
    QCOMPARE(protocol.calls(), 1);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messageCount(), 2);
    QCOMPARE(agent.messages().at(1).content, QString("The answer is 42."));
}

void AgentTest::agentMalformedDoneIsFedBack() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    // A completion object without the answer is a malformed decision:
    // it is fed back, not accepted as the final answer.
    protocol.queueStep({false, {}, QStringLiteral("{\"done\": true}")});
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("echo"), QStringLiteral("hi"))});
    protocol.queueStep({false, {}, QStringLiteral("recovered")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    QVERIFY(agent.start(QStringLiteral("recover the done decision")));

    QCOMPARE(protocol.calls(), 3);
    QCOMPARE(tool->executions(), 1);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messageCount(), 6);
    QCOMPARE(agent.messages().at(2).role, MrSpawner::MessageRole::Tool);
    QVERIFY(agent.messages().at(2).content.contains(QStringLiteral("not a valid tool call")));
    QCOMPARE(agent.messages().at(5).content, QString("recovered"));
}

void AgentTest::agentPrematureAnswersAreFedBackUntilToolCall() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    // The reviewer scenario: a model can announce the work several times
    // before it makes the first tool call. Every announcement is an
    // observation, not a reason to end the run; the loop must give the
    // model another decision step until it actually calls a tool.
    for (int i = 0; i < 4; ++i) {
        protocol.queueStep({false, {},
                            QStringLiteral("I will do the work now (%1).").arg(i)});
    }
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("echo"), QStringLiteral("hi"))});
    protocol.queueStep({false, {}, QStringLiteral("All done!")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);
    agent.setMaxIterations(10);

    QVERIFY(agent.start(QStringLiteral("test all the tools")));

    QCOMPARE(protocol.calls(), 6);
    QCOMPARE(tool->executions(), 1);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messageCount(), 12);
    for (int i = 0; i < 4; ++i) {
        QCOMPARE(agent.messages().at(1 + i * 2).role, MrSpawner::MessageRole::Assistant);
        QCOMPARE(agent.messages().at(2 + i * 2).role, MrSpawner::MessageRole::Tool);
        QVERIFY(agent.messages().at(2 + i * 2).content.contains(
                QStringLiteral("not the final answer")));
    }
    QVERIFY(agent.messages().at(2).content.contains(QStringLiteral("\"tool\"")));
    QVERIFY(agent.messages().at(2).content.contains(
            QStringLiteral("{\"done\": true, \"answer\":")));
    QCOMPARE(agent.messages().at(9).role, MrSpawner::MessageRole::Assistant);
    QCOMPARE(agent.messages().at(10).role, MrSpawner::MessageRole::Tool);
    QVERIFY(agent.messages().at(10).content.contains(QStringLiteral("echo:hi")));
    QCOMPARE(agent.messages().at(11).content, QStringLiteral("All done!"));
}

void AgentTest::agentPrematureAnswersRespectTheIterationLimit() {
    FakeProtocol protocol;
    for (int i = 0; i < 5; ++i) {
        protocol.queueStep({false, {}, QStringLiteral("I will do the work now.")});
    }

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);
    agent.setMaxIterations(4);

    QSignalSpy finishedSpy(&agent, &MrSpawner::IAgent::finished);
    QVERIFY(agent.start(QStringLiteral("premature answers")));

    // There is no separate premature-answer failure: a caller-supplied
    // iteration limit is the bound of a run that never produces a decision
    // the agent can act on.
    QCOMPARE(agent.state(), MrSpawner::AgentState::Failed);
    QCOMPARE(protocol.calls(), 4);
    QCOMPARE(finishedSpy.count(), 1);
    const MrSpawner::ToolResult result = finishedSpy.takeFirst().at(0).value<MrSpawner::ToolResult>();
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("iteration limit")));
    QVERIFY(!result.error.contains(QStringLiteral("text announcement")));
}

void AgentTest::agentToolCallWithTrailingDecisionIsExecuted() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    // The smoke test failure of issue #104: the model answered one step
    // with the tool call JSON followed by the completion JSON. The first
    // balanced JSON object of the answer is the decision of the step: the
    // tool call is executed, and the next plain text answer (after the
    // tool call of the run) completes the task.
    protocol.queueStep({false, {},
                         toolCallDecision(QStringLiteral("echo"), QStringLiteral("hi"))
                                 + QLatin1Char('\n')
                                 + doneDecision(QStringLiteral("4"))});
    protocol.queueStep({false, {}, QStringLiteral("All done!")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    QVERIFY(agent.start(QStringLiteral("answer with a trailing decision")));
    QCOMPARE(protocol.calls(), 2);
    QCOMPARE(tool->executions(), 1);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messageCount(), 4);
    QCOMPARE(agent.messages().at(2).role, MrSpawner::MessageRole::Tool);
    QVERIFY(agent.messages().at(2).content.contains(QStringLiteral("echo:hi")));
    QCOMPARE(agent.messages().at(3).content, QString("All done!"));
}

void AgentTest::agentDoneWithTrailingTextCompletesWithoutTools() {
    FakeProtocol protocol;
    // The completion object with trailing text after it still completes
    // the task without tools: the first balanced JSON object of the
    // answer is the completion of the step.
    protocol.queueStep({false, {},
                         doneDecision(QStringLiteral("42"))
                                 + QStringLiteral(" (the answer)")});

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);

    QVERIFY(agent.start(QStringLiteral("what is the answer?")));
    QCOMPARE(protocol.calls(), 1);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.messageCount(), 2);
    QCOMPARE(agent.messages().at(1).content, QString("42"));
}

void AgentTest::agentIterationLimit() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    const QString decision = toolCallDecision(QStringLiteral("echo"), QStringLiteral("loop"));
    for (int i = 0; i < 20; ++i) {
        protocol.queueStep({false, {}, decision});
    }

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);
    agent.setMaxIterations(3);

    QSignalSpy finishedSpy(&agent, &MrSpawner::IAgent::finished);
    QVERIFY(agent.start(QStringLiteral("loop forever")));

    // The model never completes the task: the loop stops with the
    // Failed state at the iteration limit.
    QCOMPARE(agent.state(), MrSpawner::AgentState::Failed);
    QCOMPARE(tool->executions(), 3);
    QCOMPARE(protocol.calls(), 3);
    QCOMPARE(finishedSpy.count(), 1);
    const MrSpawner::ToolResult result = finishedSpy.takeFirst().at(0).value<MrSpawner::ToolResult>();
    QVERIFY(!result.isSuccessful());
    QVERIFY(result.error.contains(QStringLiteral("iteration limit")));
}

void AgentTest::agentRunsUntilTheTaskIsDone() {
    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager.registerTool(tool));

    FakeProtocol protocol;
    // The model needs more decision steps than the old default limit of
    // the agent loop (10): the agent works on the task until the task is
    // done, because the default iteration limit is unlimited.
    const QString decision = toolCallDecision(QStringLiteral("echo"), QStringLiteral("step"));
    for (int i = 0; i < 25; ++i) {
        protocol.queueStep({false, {}, decision});
    }
    protocol.queueStep({false, {}, QStringLiteral("All done!")});

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    // The default iteration limit of the agent loop is unlimited
    // (Agent::DefaultMaxIterations = std::numeric_limits<int>::max()).
    QCOMPARE(agent.maxIterations(), MrSpawner::Agent::DefaultMaxIterations);

    QVERIFY(agent.start(QStringLiteral("long task")));

    // The loop ran every decision step until the model answered with the
    // final result: no iteration limit stopped it.
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(protocol.calls(), 26);
    QCOMPARE(tool->executions(), 25);
    QCOMPARE(agent.messageCount(), 1 + 25 * 2 + 1);
}

void AgentTest::agentStateMetatypeIsRegisteredAutomatically() {
    FakeProtocol protocol;
    protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("echo"), QStringLiteral("hi"))});
    protocol.queueStep({false, {}, QStringLiteral("All done!")});

    MrSpawner::ToolManager toolManager;
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager.registerTool(tool));

    MrSpawner::Agent agent;
    agent.setToolManager(&toolManager);
    agent.setProtocol(&protocol);

    // The AgentState metatype of the stateChanged signal is registered by
    // Qt automatically (the Q_OBJECT macro of the IAgent interface and the
    // Q_DECLARE_METATYPE declaration of the enum), so a queued connection
    // can marshal the state arguments without any manual qRegisterMetaType
    // call: the states are queued during the synchronous loop and the
    // event loop delivers them to the receiver.
    QList<MrSpawner::AgentState> queuedStates;
    QObject::connect(&agent, &MrSpawner::IAgent::stateChanged, &agent,
                     [&queuedStates](MrSpawner::AgentState state) {
                         queuedStates.append(state);
                     },
                     Qt::QueuedConnection);

    QVERIFY(agent.start(QStringLiteral("queued states")));

    // The loop is synchronous: the queued state events are not delivered
    // before the event loop runs.
    QVERIFY(queuedStates.isEmpty());

    QTest::qWait(50);

    QVERIFY(!queuedStates.isEmpty());
    QCOMPARE(queuedStates.first(), MrSpawner::AgentState::Thinking);
    QCOMPARE(queuedStates.last(), MrSpawner::AgentState::Completed);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(tool->executions(), 1);
}

void AgentTest::agentRequiresModelConnection() {
    MrSpawner::Agent agent;

    // Without a model connection the agent can not make decisions.
    QVERIFY(!agent.start(QStringLiteral("no protocol")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Idle);

    agent.setProtocol(nullptr);
    QVERIFY(!agent.start(QStringLiteral("still no protocol")));
}

void AgentTest::agentProtocolManagerQueries() {
    FakeProtocol protocol;
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("via manager"))});

    FakeProtocolManager protocolManager;
    // The protocol object is stack allocated in the test: the manager
    // keeps a non-owning reference of it.
    QVERIFY(protocolManager.registerProtocol(
            QSharedPointer<MrSpawner::INetworkProtocol>(&protocol,
                                                        [](MrSpawner::INetworkProtocol *) {})));

    MrSpawner::Agent agent;
    agent.setProtocolManager(&protocolManager);

    QVERIFY(agent.start(QStringLiteral("through the manager")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QCOMPARE(protocol.calls(), 1);
}

void AgentTest::agentCancelAbortsTheManagerProtocol() {
    FakeProtocol protocol;
    MrSpawner::Agent agent;

    // The model query cancels the agent while the query is in flight.
    protocol.setOnQuery([&agent]() {
        agent.cancel();
    });
    protocol.queueStep({false, {}, QStringLiteral("cancelled answer")});

    FakeProtocolManager protocolManager;
    QVERIFY(protocolManager.registerProtocol(
            QSharedPointer<MrSpawner::INetworkProtocol>(&protocol,
                                                        [](MrSpawner::INetworkProtocol *) {})));

    agent.setProtocolManager(&protocolManager);

    QVERIFY(agent.start(QStringLiteral("cancel the query")));

    // The cancel() aborts the protocol that runs the query (the default
    // protocol of the protocol manager) and the loop ends with the
    // Cancelled state.
    QCOMPARE(protocol.aborts(), 1);
    QCOMPARE(protocol.calls(), 1);
    QCOMPARE(agent.state(), MrSpawner::AgentState::Cancelled);
}

void AgentTest::agentSystemPromptIsSentOnce() {
    FakeProtocol protocol;
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("done"))});

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);
    agent.setSystemPrompt(QStringLiteral("THE AGENT INSTRUCTIONS"));

    QVERIFY(agent.start(QStringLiteral("check the query")));

    const MrSpawner::ToolRequest request = protocol.lastRequest();
    const QString prompt = request.parameters.value(QStringLiteral("prompt")).toString();

    // The system prompt reaches the model once: inside the prompt that
    // the INetworkProtocol implementations read, and not a second time as
    // a duplicate "system" parameter of the query.
    QVERIFY(prompt.contains(QStringLiteral("THE AGENT INSTRUCTIONS")));
    QCOMPARE(prompt.indexOf(QStringLiteral("THE AGENT INSTRUCTIONS")),
             prompt.lastIndexOf(QStringLiteral("THE AGENT INSTRUCTIONS")));
    QVERIFY(!request.parameters.contains(QStringLiteral("system")));
}

void AgentTest::agentPluginProvidesAgent() {
    // The agent systems of the plugin manager are held with the smart
    // pointers of their base interfaces (the Qt parent system is not used
    // together with the smart pointers of the project), so the managers are
    // created without a parent and owned by the smart pointers.
    const QSharedPointer<MrSpawner::ToolManager> toolManager =
            QSharedPointer<MrSpawner::ToolManager>::create();
    auto tool = QSharedPointer<FakeTool>::create();
    QVERIFY(toolManager->registerTool(tool));

    const QSharedPointer<FakeProtocolManager> protocolManager =
            QSharedPointer<FakeProtocolManager>::create();

    MrSpawner::PluginManager pluginManager;
    pluginManager.setToolManager(toolManager);
    pluginManager.setNetworkProtocolManager(protocolManager);

    // The AgentLoop plugin provides the agent functionality as a plugin.
    QVERIFY2(pluginManager.loadPlugin(QString::fromLatin1(AGENTLOOP_PLUGIN_PATH)),
             qPrintable(pluginManager.pluginError(QStringLiteral("mrspawner-agentloop"))));
    QVERIFY(pluginManager.hasPlugin(QStringLiteral("agent_loop")));

    const auto plugin = pluginManager.plugin(QStringLiteral("agent_loop"));
    QVERIFY(!plugin.isNull());
    QCOMPARE(plugin->name(), QString("agent_loop"));

    // The plugin manager provides the agent of the plugin and connects
    // the tool manager and the network protocol manager with it.
    QVERIFY(pluginManager.agents().size() == 1);
    const QSharedPointer<MrSpawner::IAgent> agent = pluginManager.agent();
    QVERIFY(!agent.isNull());
    QCOMPARE(agent->toolManager(), static_cast<MrSpawner::IToolManager *>(toolManager.data()));
    QCOMPARE(agent->protocolManager(),
             static_cast<MrSpawner::INetworkProtocolManager *>(protocolManager.data()));

    // The agent loop of the plugin runs with a fake model connection: the
    // provided agent has a model connection out of the box (the protocol
    // manager of the plugin manager is connected with it), so start()
    // does not fail with the "no model connection" error.
    {
        FakeProtocol protocol;
        protocol.queueStep({false, {}, toolCallDecision(QStringLiteral("echo"),
                                                        QStringLiteral("plugin")),
                            {QStringLiteral("Let "), QStringLiteral("think")}});
        protocol.queueStep({false, {}, QStringLiteral("plugin done")});
        QVERIFY(protocolManager->registerProtocol(
                QSharedPointer<MrSpawner::INetworkProtocol>(&protocol,
                                                            [](MrSpawner::INetworkProtocol *) {})));

        // The provided agent runs its queries through the protocol manager
        // of the plugin manager (the setProtocolManager() path), so the
        // reasoning chunks of the model are relayed to its reasoning signal
        // on that path too (the live reasoning display of the issue #59).
        QSignalSpy reasoningSpy(agent.data(), &MrSpawner::IAgent::reasoning);

        QVERIFY(agent->start(QStringLiteral("run through the plugin")));
        QCOMPARE(agent->state(), MrSpawner::AgentState::Completed);
        QCOMPARE(reasoningSpy.count(), 2);
        QCOMPARE(reasoningSpy.at(0).at(0).toString(), QString("Let "));
        QCOMPARE(reasoningSpy.at(1).at(0).toString(), QString("think"));
        QCOMPARE(tool->executions(), 1);
        QCOMPARE(protocol.calls(), 2);
    }

    // Unloading the plugin releases the provided agent.
    QVERIFY(pluginManager.unloadPlugin(QStringLiteral("agent_loop")));
    QVERIFY(pluginManager.agent().isNull());
    QVERIFY(pluginManager.agents().isEmpty());
}

void AgentTest::agentRunsInContextSession() {
    // The context session system of the agent (issue #71): with a
    // connected context storage the agent works in the context session of
    // the setSessionId() id - the session is created lazily when it does
    // not exist yet and the messages of the run are stored in it.
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString dataDir = tmpDir.filePath(QStringLiteral("sessions"));

    MrSpawner::ContextStorage storage(dataDir);

    FakeProtocol protocol;
    QJsonObject configuration;
    configuration.insert(QStringLiteral("model"), QStringLiteral("the-model.gguf"));
    protocol.setConfiguration(configuration);

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);
    agent.setContextStorage(&storage);
    agent.setSessionId(QStringLiteral("my session"));
    QCOMPARE(agent.sessionId(), QString(QStringLiteral("my session")));
    QCOMPARE(agent.contextStorage(), static_cast<MrSpawner::IContextStorage *>(&storage));

    protocol.queueStep({false, {}, doneDecision(QStringLiteral("4"))});
    QVERIFY(agent.start(QStringLiteral("What is 2 + 2?")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);

    // The session was created lazily with exactly that id and became the
    // active session of the storage.
    QSharedPointer<MrSpawner::ContextSession> session = storage.session(QStringLiteral("my session"));
    QVERIFY(session);
    QCOMPARE(session->title(), QString(QStringLiteral("Session 1")));
    QVERIFY(storage.activeSession());
    QCOMPARE(storage.activeSession()->id(), QString(QStringLiteral("my session")));

    // The messages of the run (the task and the answer of the model) are
    // stored in the session context.
    QCOMPARE(session->messageCount(), 2);
    QCOMPARE(session->message(0).role, MrSpawner::MessageRole::User);
    QCOMPARE(session->message(0).content, QString(QStringLiteral("What is 2 + 2?")));
    QCOMPARE(session->message(1).role, MrSpawner::MessageRole::Assistant);
    QCOMPARE(session->message(1).content, QString(QStringLiteral("4")));

    // The run context of the agent is the session context.
    QCOMPARE(agent.messageCount(), 2);
    QCOMPARE(agent.messages().first().content, QString(QStringLiteral("What is 2 + 2?")));

    // The session file is stored under the safe storage key of the id (a
    // space never reaches the file path).
    QVERIFY(QFile::exists(QDir(dataDir)
                                  .filePath(MrSpawner::ContextStorage::storageKey(QStringLiteral("my session"))
                                            + QStringLiteral(".json"))));

    // The state dump of the run carries the model fingerprint of the run.
    QVERIFY(!session->state().value(QStringLiteral("fingerprint")).toString().isEmpty());

    // A second agent of the same session id works in the SAME session.
    MrSpawner::Agent secondAgent;
    secondAgent.setProtocol(&protocol);
    secondAgent.setContextStorage(&storage);
    secondAgent.setSessionId(QStringLiteral("my session"));
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("done"))});
    QVERIFY(secondAgent.start(QStringLiteral("Continue.")));
    QCOMPARE(storage.sessions().size(), 1);
    QCOMPARE(session->messageCount(), 4);
}

void AgentTest::agentRestoresThePriorContextOfTheSession() {
    // The state restoration of the sessions system (issue #71): the prior
    // context of the session is restored before the task runs, so the
    // second run of the session continues the conversation (the model
    // query carries the restored message history).
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString dataDir = tmpDir.filePath(QStringLiteral("sessions"));

    MrSpawner::ContextStorage storage(dataDir);

    FakeProtocol protocol;
    QJsonObject configuration;
    configuration.insert(QStringLiteral("model"), QStringLiteral("the-model.gguf"));
    protocol.setConfiguration(configuration);

    // The first run of the session: the session is created lazily.
    MrSpawner::Agent firstAgent;
    firstAgent.setProtocol(&protocol);
    firstAgent.setContextStorage(&storage);
    firstAgent.setSessionId(QStringLiteral("my session"));
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("My name is Qwen."))});
    QVERIFY(firstAgent.start(QStringLiteral("My name is Qwen. Remember it.")));
    QCOMPARE(firstAgent.state(), MrSpawner::AgentState::Completed);

    // The second run of the session: the stored session is restored.
    MrSpawner::Agent secondAgent;
    secondAgent.setProtocol(&protocol);
    secondAgent.setContextStorage(&storage);
    secondAgent.setSessionId(QStringLiteral("my session"));
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("Qwen."))});
    QVERIFY(secondAgent.start(QStringLiteral("What is my name?")));
    QCOMPARE(secondAgent.state(), MrSpawner::AgentState::Completed);

    // The model query of the second run carries the restored history of
    // the session (the first task and its answer) plus the new task.
    const QString prompt =
            protocol.lastRequest().parameters.value(QStringLiteral("prompt")).toString();
    QVERIFY2(prompt.contains(QStringLiteral("My name is Qwen. Remember it.")),
             qPrintable(QStringLiteral("The prompt of the second run does not carry the restored "
                                       "history of the session: %1")
                                .arg(prompt.left(300))));
    QVERIFY(prompt.contains(QStringLiteral("My name is Qwen.")));
    QVERIFY(prompt.contains(QStringLiteral("What is my name?")));

    // The session context accumulated the messages of both runs.
    QSharedPointer<MrSpawner::ContextSession> session = storage.session(QStringLiteral("my session"));
    QVERIFY(session);
    QCOMPARE(session->messageCount(), 4);
    QCOMPARE(session->message(2).role, MrSpawner::MessageRole::User);
    QCOMPARE(session->message(2).content, QString(QStringLiteral("What is my name?")));

    // The query of the session carries the session id and the name of the
    // state file of the compatible saved state of the session (the state
    // restore request of the model protocol, issue #71).
    QCOMPARE(protocol.lastRequest().parameters.value(QStringLiteral("sessionId")).toString(),
             QString(QStringLiteral("my session")));
    const QString stateFile =
            protocol.lastRequest().parameters.value(QStringLiteral("sessionStateFile")).toString();
    QVERIFY2(stateFile.startsWith(MrSpawner::ContextStorage::storageKey(QStringLiteral("my session"))),
             qPrintable(stateFile));
    QVERIFY2(stateFile.endsWith(QStringLiteral(".bin")), qPrintable(stateFile));

    // The query carries the session context store of the agent as well
    // (the data directory of the context storage - the review of EndrII
    // on issue #83): the inference state of the session is kept in the
    // OWN store of the agent, not in the directory of the model service.
    QCOMPARE(protocol.lastRequest().parameters.value(QStringLiteral("sessionStateDir")).toString(),
             dataDir);

    // The session is resumed with the restoreSession() call of the model
    // protocol as well (the backend-agnostic sessions model of the review
    // of EndrII on issue #83: the fake protocol reports "not restored",
    // the cold start path of the contract).
    QCOMPARE(protocol.restoreSessionCalls(), 2);
    QCOMPARE(protocol.lastRestoreSessionId(), QString(QStringLiteral("my session")));

    // A different session id does not restore the context of the other
    // session: the run works in a fresh context.
    MrSpawner::Agent otherAgent;
    otherAgent.setProtocol(&protocol);
    otherAgent.setContextStorage(&storage);
    otherAgent.setSessionId(QStringLiteral("other session"));
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("done"))});
    QVERIFY(otherAgent.start(QStringLiteral("Hello")));
    const QString otherPrompt =
            protocol.lastRequest().parameters.value(QStringLiteral("prompt")).toString();
    QVERIFY2(!otherPrompt.contains(QStringLiteral("Remember it.")),
             qPrintable(QStringLiteral("The run of the other session restored the context of the "
                                       "first session: %1")
                                .arg(otherPrompt.left(300))));
    QCOMPARE(storage.sessions().size(), 2);
}

void AgentTest::agentSessionStateInvalidatedOnModelChange() {
    // The cache invalidation of the sessions system (issue #71): when the
    // model or the context parameters changed since the last run of the
    // session, the saved session state is invalidated - the agent warns
    // in the log and replays the message history of the session instead
    // of restoring the saved state (no state restore is requested from
    // the model protocol).
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString dataDir = tmpDir.filePath(QStringLiteral("sessions"));

    MrSpawner::ContextStorage storage(dataDir);

    FakeProtocol protocol;
    QJsonObject configurationA;
    configurationA.insert(QStringLiteral("model"), QStringLiteral("model-a.gguf"));
    protocol.setConfiguration(configurationA);

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);
    agent.setContextStorage(&storage);
    agent.setSessionId(QStringLiteral("my session"));

    protocol.queueStep({false, {}, doneDecision(QStringLiteral("4"))});
    QVERIFY(agent.start(QStringLiteral("What is 2 + 2?")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);

    // The model (the quantization of it, the context parameters, ...)
    // changed since the last run of the session.
    QJsonObject configurationB;
    configurationB.insert(QStringLiteral("model"), QStringLiteral("model-b.gguf"));
    protocol.setConfiguration(configurationB);

    // The invalidation is reported in the log (the scoped message handler
    // window of the test) ...
    MessageHandlerGuard guard;
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("42"))});
    QVERIFY(agent.start(QStringLiteral("And now?")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);

    QVERIFY2(guard.contains(QStringLiteral("saved session state is invalidated")),
             qPrintable(QStringLiteral("The invalidation of the saved session state was not "
                                       "reported in the log: %1")
                                .arg(guard.messages().join(QStringLiteral(" | ")))));

    // ... the task still runs with the replayed message history of the
    // session (the first task is part of the prompt of the second run) ...
    const QString prompt =
            protocol.lastRequest().parameters.value(QStringLiteral("prompt")).toString();
    QVERIFY(prompt.contains(QStringLiteral("What is 2 + 2?")));
    QVERIFY(prompt.contains(QStringLiteral("And now?")));

    // ... and the native session of the backend is NOT resumed for the
    // invalidated run: the resume of the run did not ask the protocol for
    // the native session restore (the native session of the previous
    // model is not up to date for the model of this run - the first run
    // of the session is the only restore call so far).
    QCOMPARE(protocol.restoreSessionCalls(), 1);

    // ... and no state restore is requested for the invalidated run: the
    // state file name of the query is absent (the state file of the new
    // model does not exist and the saved state of the old model is not
    // compatible with it).
    QVERIFY2(!protocol.lastRequest().parameters.contains(QStringLiteral("sessionStateFile")),
             qPrintable(QStringLiteral("The invalidated run requested the state restore of the "
                                       "session: %1")
                                .arg(protocol.lastRequest()
                                             .parameters.value(QStringLiteral("sessionStateFile"))
                                             .toString())));

    // The session state carries the fingerprint of the new model now: the
    // next run of the session with the new model resumes the native
    // session of the backend again.
    QSharedPointer<MrSpawner::ContextSession> session = storage.session(QStringLiteral("my session"));
    QVERIFY(session);
    QVERIFY2(session->state().value(QStringLiteral("fingerprint")).toString()
                     .contains(QStringLiteral("model-b.gguf")),
             qPrintable(session->state().value(QStringLiteral("fingerprint")).toString()));

    // The run with the (now compatible) model of the session asks the
    // protocol for the native session restore again (the resume of the
    // compatible run).
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("done"))});
    QVERIFY(agent.start(QStringLiteral("Again?")));
    QCOMPARE(protocol.restoreSessionCalls(), 2);
}

void AgentTest::agentFingerprintIsKeptWhenTheStateSaveFails() {
    // The review of EndrII on PR #77: the model fingerprint of the run is
    // stored in the session state ONLY while the model protocol reports
    // that the saved session state of the run is current
    // (INetworkProtocol::sessionStateSaved). A run whose session state
    // save failed must NOT mark the saved state of the session as current:
    // the fingerprint of that run is not stored, so the next run of the
    // session does not restore the stale state file of the failed save.
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString dataDir = tmpDir.filePath(QStringLiteral("sessions"));

    MrSpawner::ContextStorage storage(dataDir);

    FakeProtocol protocol;
    QJsonObject configurationA;
    configurationA.insert(QStringLiteral("model"), QStringLiteral("model-a.gguf"));
    protocol.setConfiguration(configurationA);

    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);
    agent.setContextStorage(&storage);
    agent.setSessionId(QStringLiteral("save session"));

    // The first run stores the fingerprint of model A (the default report
    // of the fake protocol is the current state).
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("4"))});
    QVERIFY(agent.start(QStringLiteral("What is 2 + 2?")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);

    QSharedPointer<MrSpawner::ContextSession> session = storage.session(QStringLiteral("save session"));
    QVERIFY(session);
    QVERIFY2(session->state().value(QStringLiteral("fingerprint")).toString()
                     .contains(QStringLiteral("model-a.gguf")),
             qPrintable(QStringLiteral("The first run did not store the fingerprint of model A: %1")
                                .arg(session->state().value(QStringLiteral("fingerprint")).toString())));

    // The model changed AND the state save of the run fails: the protocol
    // reports the saved session state as NOT current, so the fingerprint
    // of the failed run is NOT stored (the session state keeps model A).
    protocol.setSessionStateSaved(false);
    QJsonObject configurationB;
    configurationB.insert(QStringLiteral("model"), QStringLiteral("model-b.gguf"));
    protocol.setConfiguration(configurationB);

    protocol.queueStep({false, {}, doneDecision(QStringLiteral("42"))});
    QVERIFY(agent.start(QStringLiteral("And now?")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);

    QVERIFY2(!session->state().value(QStringLiteral("fingerprint")).toString()
                      .contains(QStringLiteral("model-b.gguf")),
             qPrintable(QStringLiteral("The fingerprint of the run with the failed state save was "
                                       "stored in the session state: %1")
                                .arg(session->state().value(QStringLiteral("fingerprint")).toString())));
    QVERIFY2(session->state().value(QStringLiteral("fingerprint")).toString()
                     .contains(QStringLiteral("model-a.gguf")),
             qPrintable(QStringLiteral("The failed state save replaced the stored fingerprint of the "
                                       "session: %1")
                                .arg(session->state().value(QStringLiteral("fingerprint")).toString())));

    // A run whose state save succeeds stores the fingerprint of the new
    // model again (the report of the protocol gates the fingerprint).
    protocol.setSessionStateSaved(true);
    protocol.queueStep({false, {}, doneDecision(QStringLiteral("done"))});
    QVERIFY(agent.start(QStringLiteral("Again?")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);
    QVERIFY2(session->state().value(QStringLiteral("fingerprint")).toString()
                     .contains(QStringLiteral("model-b.gguf")),
             qPrintable(QStringLiteral("The run with the successful state save did not store the "
                                       "fingerprint of model B: %1")
                                .arg(session->state().value(QStringLiteral("fingerprint")).toString())));
}

void AgentTest::agentResumesTheNativeBackendSessionOfTheSession() {
    // The backend-agnostic sessions model (the review of EndrII on issue
    // #83): the message history of the session in the context storage is
    // the single source of truth of the session and the native session of
    // the model backend is an OPTIMIZATION of it. The resume of the
    // session asks the protocol to restore the native session of the
    // backend (INetworkProtocol::restoreSession(), with the stored
    // "backend_session_id" handle of the session state); while the backend
    // restores it, the queries of the run carry the new messages of the
    // session only, and the commit step stores the backend session handle
    // of the run in the session state (the next run of the session
    // resumes the native session of the backend with it).
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString dataDir = tmpDir.filePath(QStringLiteral("sessions"));

    MrSpawner::ContextStorage storage(dataDir);

    FakeProtocol protocol;
    QJsonObject configuration;
    configuration.insert(QStringLiteral("model"), QStringLiteral("model-a.gguf"));
    protocol.setConfiguration(configuration);
    protocol.setNativeSessionRestore(true);
    protocol.setBackendSessionId(QStringLiteral("native-42"));

    // The first run of the session: the resume asks the protocol for the
    // native session restore with the EMPTY stored handle (the session
    // has no backend session yet); the backend restores its native
    // session, so the query carries the task as the new message of the
    // session - the context is not replayed to the backend - and the query
    // carries the agent instructions (the system prompt) with the task too
    // (the review of EndrII on issue #83: the native session reuse does
    // not treat the continuation as a delta only - the model keeps the
    // agent instructions and the tool schema even on the restored native
    // session).
    MrSpawner::Agent agent;
    agent.setProtocol(&protocol);
    agent.setContextStorage(&storage);
    agent.setSessionId(QStringLiteral("my session"));

    protocol.queueStep({false, {}, doneDecision(QStringLiteral("4"))});
    QVERIFY(agent.start(QStringLiteral("What is 2 + 2?")));
    QCOMPARE(agent.state(), MrSpawner::AgentState::Completed);

    QCOMPARE(protocol.restoreSessionCalls(), 1);
    QCOMPARE(protocol.lastRestoreSessionId(), QString(QStringLiteral("my session")));
    QCOMPARE(protocol.lastRestoreBackendSessionId(), QString());

    const QString firstPrompt =
            protocol.lastRequest().parameters.value(QStringLiteral("prompt")).toString();
    QVERIFY2(firstPrompt.contains(QStringLiteral("user: What is 2 + 2?")),
             qPrintable(QStringLiteral("The query of the native session run does not carry the "
                                       "task as the new message of the session: %1")
                                .arg(firstPrompt.left(300))));
    QVERIFY2(firstPrompt.contains(QStringLiteral("You are Mr.Spawner")),
             qPrintable(QStringLiteral("The query of the native session run does not carry the "
                                       "agent instructions (the system prompt): %1")
                                .arg(firstPrompt.left(300))));

    // The commit step of the run stored the backend session handle of the
    // backend in the session state (the next run of the session resumes
    // the native session of the backend with it).
    QSharedPointer<MrSpawner::ContextSession> session = storage.session(QStringLiteral("my session"));
    QVERIFY(session);
    QCOMPARE(session->state().value(QStringLiteral("backend_session_id")).toString(),
             QString(QStringLiteral("native-42")));
    QVERIFY2(session->state().value(QStringLiteral("fingerprint")).toString()
                     .contains(QStringLiteral("model-a.gguf")),
             qPrintable(QStringLiteral("The run did not store the model fingerprint of the "
                                       "session: %1")
                                .arg(session->state().value(QStringLiteral("fingerprint")).toString())));

    // The second run of the session (a new agent, the same storage): the
    // resume hands the STORED backend session handle to the protocol, the
    // backend restores its native session and the query carries the agent
    // instructions (the system prompt + the tool definitions) with the new
    // task - the restored message history of the session is NOT replayed
    // to the backend (the backend holds the conversation), but the
    // instructions and the tool schema of the run are re-sent with the
    // continuation (the review of EndrII on issue #83: the native session
    // reuse does not treat the continuation as a delta only).
    MrSpawner::Agent secondAgent;
    secondAgent.setProtocol(&protocol);
    secondAgent.setContextStorage(&storage);
    secondAgent.setSessionId(QStringLiteral("my session"));

    protocol.queueStep({false, {}, doneDecision(QStringLiteral("Qwen."))});
    QVERIFY(secondAgent.start(QStringLiteral("What is my name?")));
    QCOMPARE(secondAgent.state(), MrSpawner::AgentState::Completed);

    QCOMPARE(protocol.restoreSessionCalls(), 2);
    QCOMPARE(protocol.lastRestoreBackendSessionId(), QString(QStringLiteral("native-42")));

    const QString secondPrompt =
            protocol.lastRequest().parameters.value(QStringLiteral("prompt")).toString();
    QVERIFY2(secondPrompt.contains(QStringLiteral("user: What is my name?")),
             qPrintable(QStringLiteral("The query of the resumed run does not carry the new "
                                       "task: %1")
                                .arg(secondPrompt.left(300))));
    QVERIFY2(!secondPrompt.contains(QStringLiteral("What is 2 + 2?")),
             qPrintable(QStringLiteral("The resumed run replayed the restored message history of "
                                       "the session to the backend: %1")
                                .arg(secondPrompt.left(300))));
    QVERIFY2(secondPrompt.contains(QStringLiteral("You are Mr.Spawner")),
             qPrintable(QStringLiteral("The query of the resumed native session does not carry the "
                                       "agent instructions (the system prompt): %1")
                                .arg(secondPrompt.left(300))));
    QVERIFY2(secondPrompt.contains(QStringLiteral("## Instructions")),
             qPrintable(QStringLiteral("The query of the resumed native session does not carry the "
                                       "tool call instructions of the agent: %1")
                                .arg(secondPrompt.left(300))));

    // The message history of the session keeps accumulating in the context
    // storage (the single source of truth of the session, committed after
    // every run independent of the native session of the backend).
    QVERIFY(session);
    QCOMPARE(session->messageCount(), 4);

    // The cold start / fallback path of the contract: a backend that
    // reports "not restored" continues the session with the FULL message
    // history - the query carries the context of the session with the
    // task, and the stale backend session handle is removed from the
    // session state (the backend of the run reports no handle).
    FakeProtocol coldProtocol;
    coldProtocol.setConfiguration(configuration);
    coldProtocol.setNativeSessionRestore(false);

    MrSpawner::Agent coldAgent;
    coldAgent.setProtocol(&coldProtocol);
    coldAgent.setContextStorage(&storage);
    coldAgent.setSessionId(QStringLiteral("my session"));

    coldProtocol.queueStep({false, {}, doneDecision(QStringLiteral("done"))});
    QVERIFY(coldAgent.start(QStringLiteral("Again?")));
    QCOMPARE(coldProtocol.restoreSessionCalls(), 1);
    QCOMPARE(coldProtocol.lastRestoreBackendSessionId(), QString(QStringLiteral("native-42")));

    const QString coldPrompt =
            coldProtocol.lastRequest().parameters.value(QStringLiteral("prompt")).toString();
    QVERIFY2(coldPrompt.contains(QStringLiteral("What is 2 + 2?")),
             qPrintable(QStringLiteral("The cold start query of the session does not carry the "
                                       "message history of the session: %1")
                                .arg(coldPrompt.left(300))));
    QVERIFY(coldPrompt.contains(QStringLiteral("Again?")));

    QVERIFY(session);
    QVERIFY2(!session->state().contains(QStringLiteral("backend_session_id")),
             qPrintable(QStringLiteral("The cold start run kept the stale backend session handle "
                                       "of the session: %1")
                                .arg(session->state().value(QStringLiteral("backend_session_id")).toString())));
}
