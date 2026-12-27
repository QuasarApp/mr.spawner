//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPPSTEST_H
#define LLAMACPPSTEST_H

#include "test.h"

#include <QJsonObject>
#include <QSharedPointer>
#include <QtTest>

#include "Interfaces/INetworkProtocol.h"
#include "Interfaces/INetworkProtocolManager.h"
#include "Interfaces/ToolResult.h"

class QTemporaryDir;
class QTcpServer;

namespace QuasarAppUtils {
class ISettings;
}

namespace MrSpawner {
class PluginManager;
}

/**
 * @brief The LlamaCppTest class
 *
 * Integration tests of the llama.cpp inference plugin: the test loads
 * the LlamaCpp plugin library with the plugin manager, registers the
 * llama_cpp network protocol of the plugin (the INetworkProtocol
 * implementation, ProtocolType::LlamaCpp) with an in-test protocol
 * manager and exercises the three operating modes of the plugin (auto,
 * manual and config) against a local fake llama.cpp HTTP service. It
 * verifies the configuration schema and validation (configuration() /
 * configure()), the model selection, the protocol lifecycle
 * (connect/disconnect: install, start, health check, stop, cleanup),
 * the model recommendation config parsing and the structured error
 * handling of every mode.
 */
class LlamaCppTest : public Test
{
public:
    LlamaCppTest() = default;

    void test() override;

private:
    void initTestCase();
    void cleanupTestCase();

    void pluginLoadAndProtocolRegistration();
    void defaultAutoModeProtocol();
    void manualModeValidation();
    void manualModeAgainstFakeService();
    void chatRequestCarriesTheModelOfTheService();
    void rejectedQueryReportsTheReasonOfTheService();
    void streamedReasoningAndGenerationMetrics();
    void streamedReasoningContentFieldShape();
    void nonStreamAnswerCarriesTheMetrics();
    void contextWindowTrackingWithoutContextReport();
    void reasoningLevelMapping();
    void reasoningLevelsDetectedFromTheService();
    void reasoningOffDisablesTheReasoning();
    void reasoningWithoutLevelsFallsBack();
    void singlePropsProbeReadsBothReports();
    void reasoningLevelsDetectedFromTheRouterService();
    void propsProbeCarriesTheModelOfTheQuery();
    void propsProbeSurvivesTheColdStartOfTheRouterModel();
    void sessionStateRestoreAndSave();
    void sessionStateRestoreFailureFallsBackToReplay();
    void sessionStateSaveFailureInvalidatesTheStaleStateFile();
    void sessionStateRequestsCarryTheModelName();
    void sessionStateStoredInTheAgentSessionStore();
    void workStatusTracksTheContextAndTheTokens();
    void workStatusWithoutTheServiceReport();
    void workStatusReadsTheTimingsFallback();
    void workStatusIgnoresThePartialReports();
    void autoModeInstallFailure();
    void autoModeInstallAndExtract();
    void autoModeSymlinkArchiveExtraction();
    void autoModeLatestReleaseResolution();
    void autoModeManagedServerLifecycle();
    void autoModeLifecycleIsLogged();
    void configureSchemaValidation();
    void configModeRecommendation();
    void configModeSeesTheRuntimeOfTheAutoMode();
    void serverLibraryPathFollowsTheBinaryOfTheInstallDir();
    void configModeErrors();
    void configModeWithUrlResolvesTheModelOfTheService();
    void externalServiceConnectionRejectsTheStaleLocalModelSetting();

    MrSpawner::ToolResult runQuery(const QString &prompt = QString());
    void setLlamaSetting(const QString &key, const QString &value);
    void clearLlamaSettings();
    QString fakeServerProgram() const;

    MrSpawner::PluginManager *m_pluginManager = nullptr;
    // The protocol manager of the test is owned by the smart pointer of the
    // project: the plugin manager holds it with the QSharedPointer of its
    // INetworkProtocolManager base interface.
    QSharedPointer<MrSpawner::INetworkProtocolManager> m_protocolManager;
    QuasarAppUtils::ISettings *m_settings = nullptr;
    QTemporaryDir *m_temp = nullptr;
    QObject *m_fakeService = nullptr; //!< the FakeLlamaService of the manual mode test
    QString m_fakeToken;
};

#endif // LLAMACPPSTEST_H