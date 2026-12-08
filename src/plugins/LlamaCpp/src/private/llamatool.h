//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef LLAMACPP_LLAMATOOL_H
#define LLAMACPP_LLAMATOOL_H

#include "Interfaces/ITool.h"
#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"
#include "private/llamaservice.h"

#include <QObject>

namespace MrSpawner {

/**
 * @brief The LlamaTool class
 *
 * The base class of the tools of the llama.cpp plugin: it keeps the
 * pointer to the shared LlamaService of the plugin (the service owns
 * the configuration and the lifecycle of the llama.cpp server) and
 * provides the structured error helpers of the deterministic error
 * handling of the tool protocol.
 */
class LlamaTool : public ITool {
    Q_OBJECT
public:
    explicit LlamaTool(LlamaService *service, QObject *parent = nullptr)
        : ITool(parent), m_service(service) {
    }

protected:
    /**
     * @brief service the shared lifecycle service of the plugin
     * @return the LlamaService of the plugin, never null
     */
    LlamaService *service() const {
        return m_service;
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
     * @brief missingParameter the structured error result of a missing parameter
     * @param key the name of the missing parameter
     * @return the Error result of the tool protocol
     */
    static ToolResult missingParameter(const QString &key) {
        return errorResult(QStringLiteral("The required parameter '%1' is missing").arg(key));
    }

private:
    LlamaService *m_service; //!< the shared lifecycle service of the plugin
};

}

#endif // LLAMACPP_LLAMATOOL_H
