//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef AGENTTEST_H
#define AGENTTEST_H

#include "test.h"

#include <QtTest>

/**
 * @brief The AgentTest class
 *
 * Tests of the agent loop (the state-decision API of the IAgent
 * interface, issue #41): the tests drive the Core Agent implementation
 * with a scripted fake model protocol and fake tools and check the
 * state -> decision -> tool call -> observation cycle, the streaming
 * output, the reasoning relay of the model queries (the directly
 * connected protocol path and the protocol manager path of the agents the
 * PluginManager provides), the cancellation, the retries, the tool
 * approval and the error recovery of the loop (a failed tool call, a
 * rejected tool call and a malformed tool call decision), and the
 * AgentLoop plugin that provides the agent functionality as a plugin.
 */
class AgentTest: public Test
{
public:
    AgentTest() = default;
    ~AgentTest() override = default;

    void test() override;

protected:
    void agentLoopCompletes();
    void agentStreamingOutput();
    void agentReasoningOutput();
    void agentProtocolManagerReasoningOutput();
    void agentCancellationDuringToolCall();
    void agentCancelWhenNoLoopRunsIsIgnored();
    void agentCancelledRunDoesNotCancelTheNextRun();
    void agentModelRetries();
    void agentRetryExhausted();
    void agentToolErrorRecovery();
    void agentUnknownToolRecovery();
    void agentToolRequiresApproval();
    void agentToolApprovalRunsTheTool();
    void agentYoloModeRunsTheApprovalToolWithoutApproval();
    void agentObservationSignalReportsTheToolResult();
    void agentMalformedToolCallIsFedBack();
    void agentInvalidDecisionsFailTheTask();
    void agentXmlFunctionCallToolCallIsExecuted();
    void agentMalformedXmlFunctionCallIsFedBack();
    void agentPrematureTextAnswerIsFedBack();
    void agentExplicitDoneCompletesWithoutTools();
    void agentMalformedDoneIsFedBack();
    void agentPrematureAnswersAreFedBackUntilToolCall();
    void agentPrematureAnswersRespectTheIterationLimit();
    void agentToolCallWithTrailingDecisionIsExecuted();
    void agentDoneWithTrailingTextCompletesWithoutTools();
    void agentIterationLimit();
    void agentRunsUntilTheTaskIsDone();
    void agentStateMetatypeIsRegisteredAutomatically();
    void agentRequiresModelConnection();
    void agentProtocolManagerQueries();
    void agentCancelAbortsTheManagerProtocol();
    void agentSystemPromptIsSentOnce();
    void agentPluginProvidesAgent();
    void agentRunsInContextSession();
    void agentRestoresThePriorContextOfTheSession();
    void agentSessionStateInvalidatedOnModelChange();
    void agentFingerprintIsKeptWhenTheStateSaveFails();
    void agentResumesTheNativeBackendSessionOfTheSession();
};

#endif // AGENTTEST_H
