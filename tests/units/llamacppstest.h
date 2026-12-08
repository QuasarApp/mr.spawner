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
#include <QtTest>

#include "Interfaces/ToolResult.h"

class QTemporaryDir;
class QTcpServer;

namespace QuasarAppUtils {
class ISettings;
}

namespace MrSpawner {
class PluginManager;
class ToolManager;
}

/**
 * @brief The LlamaCppTest class
 *
 * Integration tests of the llama.cpp inference plugin: the test loads
 * the LlamaCpp plugin library with the plugin manager, registers the
 * tools of the plugin with the tool manager and exercises the three
 * operating modes of the plugin (auto, manual and config) against a
 * local fake llama.cpp HTTP service. It verifies the configuration
 * schema and validation, the model recommendation config parsing,
 * the lifecycle tools (install, start, status, stop) and the
 * structured error handling of every mode.
 */
class LlamaCppTest : public Test
{
public:
    LlamaCppTest() = default;

    void test() override;

private:
    void initTestCase();
    void cleanupTestCase();

    void pluginLoadAndToolRegistration();
    void defaultAutoModeStatus();
    void manualModeValidation();
    void manualModeAgainstFakeService();
    void autoModeInstallFailure();
    void configModeRecommendation();
    void configModeErrors();

    MrSpawner::ToolResult runTool(const QString &toolName,
                                  const QJsonObject &parameters = QJsonObject());
    void setLlamaSetting(const QString &key, const QString &value);
    void clearLlamaSettings();

    MrSpawner::PluginManager *m_pluginManager = nullptr;
    MrSpawner::ToolManager *m_toolManager = nullptr;
    QuasarAppUtils::ISettings *m_settings = nullptr;
    QTemporaryDir *m_temp = nullptr;
    QObject *m_fakeService = nullptr; //!< the FakeLlamaService of the manual mode test
    QString m_fakeToken;
};

#endif // LLAMACPPSTEST_H
